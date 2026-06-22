package com.comunita.cli;

import com.comunita.coap.CommandClient;
import com.comunita.coap.NodeAddressRegistry;
import com.comunita.control.ControlLogic;
import com.comunita.control.Policy;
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
 */
@Command(name = "comunita", subcommands = {Cli.SetPolicy.class, Cli.SetPrice.class, Cli.Status.class, Cli.Neighbors.class})
public final class Cli {

    final ControlLogic logic;
    final MqttIngest mqtt;
    final Db db;
    final int staleSeconds;
    final NodeAddressRegistry addresses;
    final CommandClient coap;

    public Cli(ControlLogic logic, MqttIngest mqtt, Db db, int staleSeconds,
               NodeAddressRegistry addresses, CommandClient coap) {
        this.logic = logic;
        this.mqtt = mqtt;
        this.db = db;
        this.staleSeconds = staleSeconds;
        this.addresses = addresses;
        this.coap = coap;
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
                    System.out.println("CLI: chiusura richiesta.");
                    System.exit(0);
                }
                if (line.equals("help") || line.equals("?")) {
                    printHelp();
                    continue;
                }
                // picocli fa parsing + conversione + errori uniformi per ogni riga.
                new CommandLine(this).execute(line.split("\\s+"));
            }
        } catch (IOException e) {
            System.err.println("CLI: errore lettura stdin: " + e.getMessage());
        }
    }

    private static void printHelp() {
        System.out.println("CLI comandi: set-policy <fairness|soc|reciprocity> | "
                + "set-price <v> | status | neighbors <id> | help | quit");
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
                System.out.println("policy -> " + p);
            } catch (IllegalArgumentException e) {
                System.out.println("policy non valida: '" + policy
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
                System.out.println("publish price fallito: " + e.getMessage());
            }
        }
    }

    /* ------------------------------------------------------------------ */
    @Command(name = "status", description = "Stato corrente: policy + ultimi stati nodo (read-only).")
    static final class Status implements Runnable {
        @ParentCommand
        Cli parent;

        @Override
        public void run() {
            System.out.println("policy: " + parent.logic.policy());
            try {
                List<NodeState> nodes = parent.db.latestStates(parent.staleSeconds);
                if (nodes.isEmpty()) {
                    System.out.println("nessun nodo attivo (telemetria fresca assente)");
                    return;
                }
                for (NodeState n : nodes) {
                    System.out.printf(Locale.US, "  nodo %d: net=%.3f kWh  soc=%.2f%n",
                            n.node(), n.net(), n.soc());
                }
            } catch (Exception e) {
                System.out.println("status: DB non disponibile (" + e.getMessage() + ")");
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
                System.out.println("nodo " + node
                        + " non registrato (nessun indirizzo CoAP noto)");
                return;
            }
            // CoAP GET diretto al nodo: il nodo riporta indirizzo, stato NDP e ruolo
            // (defrt) di ogni vicino; l'id assegnato dalla cloud lo annotiamo qui
            // (il nodo conosce gli indirizzi, non gli id) via reverse-lookup per IID.
            String table = parent.coap.getNeighbors(ip);
            if (table == null) {
                System.out.println("neighbors: nessuna risposta dal nodo " + node);
                return;
            }
            System.out.printf("neighbors node %d (%s):%n", node, ip);
            int count = 0;
            for (String line : table.split("\n")) {
                line = line.trim();
                if (line.isEmpty()) {
                    continue;
                }
                String addr = line.split("\\s+")[0];
                Integer nid = parent.addresses.idForAddress(addr);
                System.out.printf("  [%d] %s  id=%s%n", count++, line,
                        nid == null ? "?" : nid);
            }
            System.out.println("  count=" + count);
        }
    }
}
