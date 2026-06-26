package com.comunita.metrics;

import com.comunita.control.RunState;
import com.comunita.db.Db;
import com.comunita.mqtt.MqttIngest;

import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * Raccolta/persistenza metriche stress test + attuazione dei due meccanismi
 * adattivi (Fase 4 — valutazione sperimentale richiesta dal bando).
 *
 * Funziona a finestre: ogni `windowSeconds` (chiamata di {@link #flush()} dallo
 * scheduler) aggrega i messaggi arrivati e scrive UNA riga in `metrics`,
 * etichettata con scenario + adaptive (da {@link RunState}) → in Grafana due
 * serie con/senza adattamento.
 *
 * Metriche: PDR (dai `seq`, i salti = persi), msg_rate (#msg/s al cloud),
 * latency_ms (RTT dei CoAP CON, dal CommandClient), self_cons/grid_import (proxy),
 * neg_tx/neg_ok (messaggi di negoziazione CoAP e allocazioni riuscite, dai
 * contatori cumulativi `ntx`/`nok` in telemetria → delta di finestra).
 *
 * Rilevamento guasti: nodo silente da > failTimeoutSeconds → FAILED (log), al
 * ritorno RECOVERED. Inconsistenza: {@link #record} ritorna false su duplicati /
 * fuori ordine → l'ingest li scarta.
 *
 * Adattivi (attuati in flush quando rileva saturazione = pdr < satPdr o nodi
 * FAILED): #1 (adaptiveRate) riporta lo slot al default via community/slot;
 * #2 (adaptiveFilter) attiva il filtering a bordo (send-on-delta + payload
 * compatto) via community/filter. Entrambi pubblicano solo sul cambio di stato.
 */
public final class MetricsCollector {

    private static final class NodeAcc {
        int prevSeq = -1;       // ultimo seq accettato (persiste tra finestre)
        long recvWin;           // messaggi accettati nella finestra
        long lostWin;           // messaggi stimati persi nella finestra (gap nei seq)
        double selfConsWin;     // somma min(gen,cons) nella finestra
        double gridImportWin;   // somma max(cons-gen,0) nella finestra
        long prevNtx = -1;      // ultimo contatore ntx visto (cumulativo)
        long prevNok = -1;      // ultimo contatore nok visto (cumulativo)
        long negTxWin;          // richieste CoAP di negoziazione nella finestra
        long negOkWin;          // allocazioni riuscite nella finestra
        long bytesWin;          // byte totali dei payload accettati nella finestra
        long lastSeenMs;        // ultimo arrivo (per il rilevamento guasti)
        boolean failed;         // già marcato FAILED (per loggare una sola volta)
    }

    private final Db db;
    private final RunState run;
    private final MqttIngest mqtt;
    private final int windowSeconds;
    private final long failTimeoutMs;
    private final double satPdr;
    private final int satWindows;   // finestre consecutive sature prima di adattarsi

    private final Map<Integer, NodeAcc> nodes = new ConcurrentHashMap<>();
    private double latSumMs;    // accumulo latenze (sotto lock su this)
    private long latCount;
    private boolean lastFilterOn; // ultimo stato filter pubblicato (adattivo #2)
    private int satStreak;      // finestre sature consecutive (per la soglia sat_windows)

    public MetricsCollector(Db db, RunState run, MqttIngest mqtt, int windowSeconds,
                            int failTimeoutSeconds, double satPdr, int satWindows) {
        this.db = db;
        this.run = run;
        this.mqtt = mqtt;
        this.windowSeconds = windowSeconds;
        this.failTimeoutMs = failTimeoutSeconds * 1000L;
        this.satPdr = satPdr;
        this.satWindows = satWindows;
    }

    /**
     * Registra un messaggio di telemetria. Ritorna false se il dato è inconsistente
     * (duplicato o fuori ordine, non un reboot) → l'ingest lo scarta.
     */
    public boolean record(int node, int seq, double gen, double cons, long ntx, long nok,
                          int bytes) {
        NodeAcc n = nodes.computeIfAbsent(node, k -> new NodeAcc());
        synchronized (n) {
            n.lastSeenMs = System.currentTimeMillis();
            if (n.failed) {
                System.out.printf("FAILURE: nodo %d RECOVERED (telemetria di nuovo presente)%n", node);
                n.failed = false;
            }
            if (n.prevSeq >= 0 && seq <= n.prevSeq) {
                // seq non crescente: reboot del nodo (seq riparte da ~0) oppure
                // duplicato / fuori ordine (dato inconsistente, da scartare).
                if (seq <= 1) {
                    n.prevSeq = seq;       // reboot legittimo: riallinea, niente perdita
                    n.prevNtx = ntx;
                    n.prevNok = nok;
                    n.recvWin++;
                    n.bytesWin += bytes;
                    return true;
                }
                return false;              // duplicato / fuori ordine → inconsistente
            }
            if (n.prevSeq >= 0 && seq > n.prevSeq + 1) {
                n.lostWin += (seq - n.prevSeq - 1);   // gap = messaggi persi
            }
            n.prevSeq = seq;
            n.recvWin++;
            n.bytesWin += bytes;   // byte del payload (per la media byte/msg, adattivo #2)
            n.selfConsWin += Math.min(gen, cons);
            n.gridImportWin += Math.max(cons - gen, 0.0);
            // Contatori negoziazione: delta dei cumulativi (con guardia reboot).
            if (n.prevNtx >= 0 && ntx >= n.prevNtx) {
                n.negTxWin += (ntx - n.prevNtx);
            }
            if (n.prevNok >= 0 && nok >= n.prevNok) {
                n.negOkWin += (nok - n.prevNok);
            }
            n.prevNtx = ntx;
            n.prevNok = nok;
            return true;
        }
    }

    /** Campione di latenza (ms) di un CoAP CON (RTT lato cloud). */
    public synchronized void recordLatency(double ms) {
        latSumMs += ms;
        latCount++;
    }

    /**
     * Chiude la finestra: rileva i guasti, aggrega le metriche, attua i due
     * adattivi su saturazione, scrive una riga in `metrics` e azzera i contatori.
     * Non propaga eccezioni (non deve fermare lo scheduler).
     */
    public void flush() {
        try {
            long now = System.currentTimeMillis();
            long totalRecv = 0, totalLost = 0, totalNegTx = 0, totalNegOk = 0, totalBytes = 0;
            double selfCons = 0, gridImport = 0;
            int active = 0, failedCount = 0;

            for (Map.Entry<Integer, NodeAcc> e : nodes.entrySet()) {
                NodeAcc n = e.getValue();
                synchronized (n) {
                    if (!n.failed && now - n.lastSeenMs > failTimeoutMs) {
                        n.failed = true;
                        System.out.printf("FAILURE: nodo %d non risponde da >%ds -> FAILED%n",
                                e.getKey(), failTimeoutMs / 1000);
                    }
                    if (n.failed) {
                        failedCount++;
                    } else {
                        active++;
                    }
                    totalRecv += n.recvWin;
                    totalLost += n.lostWin;
                    totalNegTx += n.negTxWin;
                    totalNegOk += n.negOkWin;
                    totalBytes += n.bytesWin;
                    selfCons += n.selfConsWin;
                    gridImport += n.gridImportWin;
                    n.recvWin = 0;
                    n.lostWin = 0;
                    n.negTxWin = 0;
                    n.negOkWin = 0;
                    n.bytesWin = 0;
                    n.selfConsWin = 0;
                    n.gridImportWin = 0;
                }
            }

            // PDR = ricevuti / ATTESI sul rate comandato. Diverso dal "ricevuti/inviati"
            // basato sui seq: quello resta ~1 perché TCP non perde ciò che spedisce e il
            // nodo si auto-strozza (telemetria rimandata) invece di perdere in volo. Qui
            // gli "attesi" = nodi_attivi × finestra/slot, così sia il throttling sia il
            // downtime contano come perdita → il PDR scende davvero sotto congestione.
            // Floor a 500 ms = cadenza minima reale del nodo (tick macchina a stati):
            // sotto, conteggeremmo perdita fittizia. NaN (=> NULL/gap) se nessun attivo.
            int slotMs = Math.max(run.commandedSlotMs(), 500);
            double expected = active * (windowSeconds * 1000.0 / slotMs);
            double pdr = expected > 0 ? Math.min(1.0, totalRecv / expected) : Double.NaN;
            double msgRate = (double) totalRecv / windowSeconds;
            // Byte medi per telemetria ricevuta: cala col payload compatto (adattivo #2).
            double avgBytes = totalRecv > 0 ? (double) totalBytes / totalRecv : Double.NaN;
            double latency;
            synchronized (this) {
                latency = latCount > 0 ? latSumMs / latCount : 0.0;
                latSumMs = 0;
                latCount = 0;
            }

            // Saturazione istantanea, ma l'adattamento scatta solo se SOSTENUTA per
            // sat_windows finestre consecutive: così la congestione resta visibile su
            // Grafana (sat_windows punti di degrado) prima del rientro.
            boolean saturated = pdr < satPdr || failedCount > 0;
            satStreak = saturated ? satStreak + 1 : 0;
            boolean sustained = satStreak >= satWindows;
            applyAdaptation(sustained, pdr);

            // adaptive (colonna singola): vera se è attivo almeno un meccanismo.
            boolean adaptive = run.adaptiveRate() || run.adaptiveFilter();
            String scenario = run.scenario().name().toLowerCase(Locale.ROOT);
            db.insertMetric(scenario, adaptive, run.adaptiveRate(), run.adaptiveFilter(),
                    latency, pdr, msgRate, selfCons, gridImport,
                    (int) totalNegTx, (int) totalNegOk, avgBytes);
            System.out.printf(Locale.US,
                    "metrics: scenario=%s adaptive(rate=%b,filter=%b) pdr=%.3f msg_rate=%.2f/s "
                    + "latency=%.1fms bytes=%.0f neg_tx=%d neg_ok=%d (recv=%d lost=%d attivi=%d failed=%d)%n",
                    scenario, run.adaptiveRate(), run.adaptiveFilter(), pdr, msgRate, latency, avgBytes,
                    totalNegTx, totalNegOk, totalRecv, totalLost, active, failedCount);
        } catch (Exception ex) {
            System.err.println("metrics flush fallito: " + ex.getMessage());
        }
    }

    /** Attua i due meccanismi adattivi (pubblica solo sul cambio di stato). */
    private void applyAdaptation(boolean sustained, double pdr) {
        try {
            // #1 — auto-revert del data rate: se la saturazione è sostenuta e lo slot è
            // sotto il default, riportalo al default (i nodi rallentano → si allenta).
            if (run.adaptiveRate() && sustained
                    && run.commandedSlotMs() != RunState.DEFAULT_SLOT_MS) {
                mqtt.publishSlot(RunState.DEFAULT_SLOT_MS);
                run.setCommandedSlotMs(RunState.DEFAULT_SLOT_MS);
                System.out.printf(Locale.US,
                        "ADAPTIVE #1 (rate): saturazione sostenuta (pdr=%.3f) -> slot ripristinato a %d ms%n",
                        pdr, RunState.DEFAULT_SLOT_MS);
            }
            // #2 — filtering a bordo: sotto saturazione sostenuta i nodi filtrano la
            // telemetria (send-on-delta + payload compatto); altrimenti telemetria piena.
            boolean desiredFilter = run.adaptiveFilter() && sustained;
            if (desiredFilter != lastFilterOn) {
                mqtt.publishFilter(desiredFilter);
                lastFilterOn = desiredFilter;
                System.out.printf("ADAPTIVE #2 (filter): telemetria a bordo -> %s%n",
                        desiredFilter ? "FILTRATA" : "PIENA");
            }
        } catch (Exception ex) {
            System.err.println("adattamento fallito: " + ex.getMessage());
        }
    }
}
