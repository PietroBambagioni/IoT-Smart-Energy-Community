package com.comunita.control;

import com.comunita.db.Db;
import com.comunita.model.Allocation;
import com.comunita.model.NodeState;
import com.comunita.model.SourceCommand;

import java.util.List;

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

            List<NodeState> nodes = db.latestStates(staleSeconds);
            if (nodes.isEmpty()) {
                return;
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

    private static String led(String source) {
        return switch (source) {
            case "community" -> "GREEN";
            case "battery" -> "YELLOW";
            default -> "RED";
        };
    }
}
