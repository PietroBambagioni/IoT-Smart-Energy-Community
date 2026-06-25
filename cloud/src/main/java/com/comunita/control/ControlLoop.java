package com.comunita.control;

import com.comunita.db.Db;
import com.comunita.model.Allocation;
import com.comunita.model.NodeState;
import com.comunita.model.SourceCommand;

import java.util.List;

/**
 * Ciclo closed-loop della control logic (Fase 3.7): chiude l'anello
 * misura → decisione → attuazione → persistenza, eseguito periodicamente.
 *
 * Un giro:
 *   1. legge l'ultimo stato dei nodi attivi da MySQL (Db.latestStates, scarta gli stale);
 *   2. calcola matching (ControlLogic.match) e sorgenti (decideSources) — logica pura;
 *   3. invia i comandi (Dispatcher: community/<id>/status + PUT /source → LED);
 *   4. persiste lo stato attuatore (Db.upsertActuator).
 *
 * run() non propaga eccezioni: un errore in un giro non deve fermare lo scheduler.
 */
public final class ControlLoop implements Runnable {

    private final Db db;
    private final ControlLogic logic;
    private final Dispatcher dispatcher;
    private final int staleSeconds;

    public ControlLoop(Db db, ControlLogic logic, Dispatcher dispatcher, int staleSeconds) {
        this.db = db;
        this.logic = logic;
        this.dispatcher = dispatcher;
        this.staleSeconds = staleSeconds;
    }

    @Override
    public void run() {
        try {
            // Esclude i nodi stale dal matching (rilevamento/risposta ai guasti):
            // un nodo morto/silente non viene più comandato né conteggiato.
            List<NodeState> nodes = db.latestStates(staleSeconds);
            if (nodes.isEmpty()) {
                return; // nessuna telemetria fresca: niente da decidere
            }
            List<Allocation> allocations = logic.match(nodes);
            List<SourceCommand> sources = logic.decideSources(nodes, allocations);

            dispatcher.dispatch(allocations, sources);

            for (SourceCommand s : sources) {
                db.upsertActuator(s.node(), s.source(), led(s.source()), "PUT /source");
            }
            System.out.printf("ciclo: nodi=%d alloc=%d cmd=%d policy=%s%n",
                    nodes.size(), allocations.size(), sources.size(), logic.policy());
        } catch (Exception e) {
            System.err.println("ciclo control logic fallito: " + e.getMessage());
        }
    }

    /** Colore LED corrispondente alla sorgente (come res-source.c sul nodo). */
    private static String led(String source) {
        return switch (source) {
            case "community" -> "GREEN";
            case "battery" -> "YELLOW";
            default -> "RED"; // grid
        };
    }
}
