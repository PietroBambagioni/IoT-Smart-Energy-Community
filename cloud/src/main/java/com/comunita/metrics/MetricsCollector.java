package com.comunita.metrics;

import com.comunita.control.RunState;
import com.comunita.db.Db;
import com.comunita.mqtt.MqttIngest;

import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

public final class MetricsCollector {

    private static final int SEQ_RESET_GAP = 60;

    private static final class NodeAcc {
        int prevSeq = -1;
        long recvWin;
        long lostWin;
        double selfConsWin;
        double gridImportWin;
        long prevNtx = -1;
        long prevNok = -1;
        long negTxWin;
        long negOkWin;
        long bytesWin;
        long lastSeenMs;
        boolean failed;
    }

    private final Db db;
    private final RunState run;
    private final MqttIngest mqtt;
    private final int windowSeconds;
    private final long failTimeoutMs;
    private final double satPdr;
    private final int satWindows;

    private final Map<Integer, NodeAcc> nodes = new ConcurrentHashMap<>();
    private double latSumMs;
    private long latCount;
    private boolean lastFilterOn;
    private int satStreak;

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

                if (seq <= 1 || (n.prevSeq - seq) > SEQ_RESET_GAP) {
                    n.prevSeq = seq;
                    n.prevNtx = ntx;
                    n.prevNok = nok;
                    n.recvWin++;
                    n.bytesWin += bytes;
                    return true;
                }
                return false;
            }
            if (n.prevSeq >= 0 && seq > n.prevSeq + 1) {
                n.lostWin += (seq - n.prevSeq - 1);
            }
            n.prevSeq = seq;
            n.recvWin++;
            n.bytesWin += bytes;
            n.selfConsWin += Math.min(gen, cons);
            n.gridImportWin += Math.max(cons - gen, 0.0);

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

    public synchronized void recordLatency(double ms) {
        latSumMs += ms;
        latCount++;
    }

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

            long totalSent = totalRecv + totalLost;
            double pdr = totalSent > 0 ? (double) totalRecv / totalSent : Double.NaN;
            double msgRate = (double) totalRecv / windowSeconds;

            double avgBytes = totalRecv > 0 ? (double) totalBytes / totalRecv : Double.NaN;
            double latency;
            synchronized (this) {
                latency = latCount > 0 ? latSumMs / latCount : 0.0;
                latSumMs = 0;
                latCount = 0;
            }

            boolean saturated = pdr < satPdr || failedCount > 0;
            satStreak = saturated ? satStreak + 1 : 0;
            boolean sustained = satStreak >= satWindows;
            applyAdaptation(sustained, pdr);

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

    private void applyAdaptation(boolean sustained, double pdr) {
        try {

            if (run.adaptiveRate() && sustained
                    && run.commandedSlotMs() != RunState.DEFAULT_SLOT_MS) {
                mqtt.publishSlot(RunState.DEFAULT_SLOT_MS);
                run.setCommandedSlotMs(RunState.DEFAULT_SLOT_MS);
                System.out.printf(Locale.US,
                        "ADAPTIVE #1 (rate): saturazione sostenuta (pdr=%.3f) -> slot ripristinato a %d ms%n",
                        pdr, RunState.DEFAULT_SLOT_MS);
            }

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
