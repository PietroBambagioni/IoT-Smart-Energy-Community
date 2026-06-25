package com.comunita.cli;

import com.comunita.coap.CommandClient;
import com.comunita.coap.NodeAddressRegistry;
import com.comunita.control.ControlLogic;
import com.comunita.control.Policy;
import com.comunita.control.RunState;
import com.comunita.db.Db;
import com.comunita.model.NodeState;
import com.comunita.mqtt.MqttIngest;

import picocli.CommandLine;
import picocli.CommandLine.Command;
import picocli.CommandLine.ParentCommand;
import picocli.CommandLine.Parameters;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.Locale;

/**
 * CLI di runtime (Fase 3.5 / §10 — "input utente"). Soddisfa il requisito del
 * bando: un operatore governa il sistema mentre gira.
 *
 * Tre comandi (picocli), letti riga per riga da stdin nel processo della Cloud
 * App, così condividono gli oggetti VIVI (la stessa istanza di ControlLogic,
 * MqttIngest, Db usata dal ControlLoop) → l'effetto è immediato:
 *   - set-policy &lt;fairness|soc|reciprocity&gt;  cambia l'ordinamento del matching;
 *   - set-price &lt;v&gt;                          pubblica community/price (innesca
 *                                              anche il burst dello scenario 1, Fase 4);
 *   - status                                  stampa policy + ultimi stati nodo (read-only).
 *
 * Ogni riga è parsata da una nuova CommandLine(this): picocli gestisce parsing,
 * conversione tipi e messaggi d'errore in modo uniforme.
 *
 * Tutto l'output utente della CLI (risposte dei comandi, help, errori di parsing)
 * va su <b>stderr</b>, non su stdout: così quando la Cloud App gira con stdout
 * rediretto su file (i log rumorosi di telemetria/cicli) e stderr lasciato sul
 * terminale, l'operatore digita i comandi e ne vede la risposta NELLO STESSO
 * terminale, senza che la riga venga sommersa dai log.
 */
@Command(name = "comunita", subcommands = {Cli.SetPolicy.class, Cli.SetPrice.class, Cli.SetSlot.class,
        Cli.SetScenario.class, Cli.SetAdaptive.class, Cli.Status.class, Cli.Neighbors.class})
public final class Cli {

    final ControlLogic logic;
    final MqttIngest mqtt;
    final Db db;
    final int staleSeconds;
    final NodeAddressRegistry addresses;
    final CommandClient coap;
    final RunState run;

    public Cli(ControlLogic logic, MqttIngest mqtt, Db db, int staleSeconds,
               NodeAddressRegistry addresses, CommandClient coap, RunState run) {
        this.logic = logic;
        this.mqtt = mqtt;
        this.db = db;
        this.staleSeconds = staleSeconds;
        this.addresses = addresses;
        this.coap = coap;
        this.run = run;
    }

    /** Loop interattivo: legge stdin e dispatcha ogni riga ai sottocomandi. */
    public void loop() {
        printHelp();
        try (BufferedReader br = new BufferedReader(
                new InputStreamReader(System.in, StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                line = line.trim();
                if (line.isEmpty()) {
                    continue;
                }
                if (line.equals("quit") || line.equals("exit")) {
                    System.err.println("CLI: chiusura richiesta.");
                    System.exit(0);
                }
                if (line.equals("help") || line.equals("?")) {
                    printHelp();
                    continue;
                }
                // picocli fa parsing + conversione + errori uniformi per ogni riga.
                // out/err entrambi su stderr: anche help e messaggi d'errore di
                // picocli restano sul terminale della CLI (stdout = log su file).
                PrintWriter w = new PrintWriter(System.err, true);
                new CommandLine(this).setOut(w).setErr(w).execute(line.split("\\s+"));
            }
        } catch (IOException e) {
            System.err.println("CLI: errore lettura stdin: " + e.getMessage());
        }
    }

    private static void printHelp() {
        System.err.println("CLI comandi: set-policy <fairness|soc|reciprocity> | "
                + "set-price <v> | set-slot <ms> | set-scenario <baseline|congestion|failure> | "
                + "set-adaptive <rate|coap|all> <on|off> | status | neighbors <id> | help | quit");
    }

    /* ------------------------------------------------------------------ */
    @Command(name = "set-policy", description = "Cambia la policy di priorità del matching (live).")
    static final class SetPolicy implements Runnable {
        @ParentCommand
        Cli parent;
        @Parameters(index = "0", paramLabel = "<fairness|soc|reciprocity>")
        String policy;

        @Override
        public void run() {
            try {
                Policy p = Policy.valueOf(policy.toUpperCase(Locale.ROOT));
                parent.logic.setPolicy(p);
                System.err.println("policy -> " + p);
            } catch (IllegalArgumentException e) {
                System.err.println("policy non valida: '" + policy
                        + "' (usa fairness | soc | reciprocity)");
            }
        }
    }

    /* ------------------------------------------------------------------ */
    @Command(name = "set-price", description = "Pubblica community/price (innesca lo scenario 1).")
    static final class SetPrice implements Runnable {
        @ParentCommand
        Cli parent;
        @Parameters(index = "0", paramLabel = "<prezzo €/kWh>")
        double price;

        @Override
        public void run() {
            try {
                parent.mqtt.publishPrice(price);
            } catch (Exception e) {
                System.err.println("publish price fallito: " + e.getMessage());
            }
        }
    }

    /* ------------------------------------------------------------------ */
    @Command(name = "set-slot",
             description = "Cambia lo slot di telemetria dei nodi in ms (Fase 4: congestione). Default 2000.")
    static final class SetSlot implements Runnable {
        @ParentCommand
        Cli parent;
        @Parameters(index = "0", paramLabel = "<slot ms>")
        int slotMs;

        @Override
        public void run() {
            if (slotMs <= 0) {
                System.err.println("slot non valido: " + slotMs + " (ms, > 0; es. 2000=normale, 500=congestione)");
                return;
            }
            try {
                parent.mqtt.publishSlot(slotMs);
                parent.run.setCommandedSlotMs(slotMs);   // l'adattivo #1 sa cosa ripristinare
                System.err.println("slot -> " + slotMs + " ms (broadcast community/slot)");
            } catch (Exception e) {
                System.err.println("publish slot fallito: " + e.getMessage());
            }
        }
    }

    /* ------------------------------------------------------------------ */
    @Command(name = "set-scenario",
             description = "Etichetta i campioni metrics (Fase 4): baseline | congestion | failure.")
    static final class SetScenario implements Runnable {
        @ParentCommand
        Cli parent;
        @Parameters(index = "0", paramLabel = "<baseline|congestion|failure>")
        String scenario;

        @Override
        public void run() {
            try {
                RunState.Scenario s = RunState.Scenario.valueOf(scenario.toUpperCase(Locale.ROOT));
                parent.run.setScenario(s);
                System.err.println("scenario -> " + s);
            } catch (IllegalArgumentException e) {
                System.err.println("scenario non valido: '" + scenario
                        + "' (usa baseline | congestion | failure)");
            }
        }
    }

    /* ------------------------------------------------------------------ */
    @Command(name = "set-adaptive",
             description = "Attiva/disattiva un meccanismo adattivo (Fase 4, confronto con/senza): "
                     + "<rate|coap|all> <on|off>.")
    static final class SetAdaptive implements Runnable {
        @ParentCommand
        Cli parent;
        @Parameters(index = "0", paramLabel = "<rate|coap|all>")
        String which;
        @Parameters(index = "1", paramLabel = "<on|off>")
        String value;

        @Override
        public void run() {
            String v = value.toLowerCase(Locale.ROOT);
            boolean on;
            if (v.equals("on") || v.equals("true")) {
                on = true;
            } else if (v.equals("off") || v.equals("false")) {
                on = false;
            } else {
                System.err.println("valore non valido: '" + value + "' (usa on | off)");
                return;
            }
            String w = which.toLowerCase(Locale.ROOT);
            switch (w) {
                case "rate" -> parent.run.setAdaptiveRate(on);
                case "coap" -> parent.run.setAdaptiveCoap(on);
                case "all" -> {
                    parent.run.setAdaptiveRate(on);
                    parent.run.setAdaptiveCoap(on);
                }
                default -> {
                    System.err.println("meccanismo non valido: '" + which + "' (usa rate | coap | all)");
                    return;
                }
            }
            System.err.printf("adaptive -> rate=%b coap=%b%n",
                    parent.run.adaptiveRate(), parent.run.adaptiveCoap());
        }
    }

    /* ------------------------------------------------------------------ */
    @Command(name = "status", description = "Stato corrente: policy + ultimi stati nodo (read-only).")
    static final class Status implements Runnable {
        @ParentCommand
        Cli parent;

        @Override
        public void run() {
            System.err.printf("policy: %s | scenario: %s | adaptive(rate=%b,coap=%b) | slot=%dms%n",
                    parent.logic.policy(), parent.run.scenario(),
                    parent.run.adaptiveRate(), parent.run.adaptiveCoap(),
                    parent.run.commandedSlotMs());
            try {
                List<NodeState> nodes = parent.db.latestStates(parent.staleSeconds);
                if (nodes.isEmpty()) {
                    System.err.println("nessun nodo attivo (telemetria fresca assente)");
                    return;
                }
                for (NodeState n : nodes) {
                    System.err.printf(Locale.US, "  nodo %d: net=%.3f kWh  soc=%.2f%n",
                            n.node(), n.net(), n.soc());
                }
            } catch (Exception e) {
                System.err.println("status: DB non disponibile (" + e.getMessage() + ")");
            }
        }
    }

    /* ------------------------------------------------------------------ */
    @Command(name = "neighbors",
             description = "Stampa la neighbor table di un nodo (CoAP GET /neighbors).")
    static final class Neighbors implements Runnable {
        @ParentCommand
        Cli parent;
        @Parameters(index = "0", paramLabel = "<id>")
        int node;

        @Override
        public void run() {
            String ip = parent.addresses.get(node);
            if (ip == null) {
                System.err.println("nodo " + node
                        + " non registrato (nessun indirizzo CoAP noto)");
                return;
            }
            // CoAP GET diretto al nodo: il nodo riporta indirizzo, stato NDP e ruolo
            // (defrt) di ogni vicino; l'id assegnato dalla cloud lo annotiamo qui
            // (il nodo conosce gli indirizzi, non gli id) via reverse-lookup per IID.
            String table = parent.coap.getNeighbors(ip);
            if (table == null) {
                System.err.println("neighbors: nessuna risposta dal nodo " + node);
                return;
            }
            System.err.printf("neighbors node %d (%s):%n", node, ip);
            int count = 0;
            for (String line : table.split("\n")) {
                line = line.trim();
                if (line.isEmpty()) {
                    continue;
                }
                String addr = line.split("\\s+")[0];
                Integer nid = parent.addresses.idForAddress(addr);
                System.err.printf("  [%d] %s  id=%s%n", count++, line,
                        nid == null ? "?" : nid);
            }
            System.err.println("  count=" + count);
        }
    }
}
