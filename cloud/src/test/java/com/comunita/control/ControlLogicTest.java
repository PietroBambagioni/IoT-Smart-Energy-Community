package com.comunita.control;

import com.comunita.model.Allocation;
import com.comunita.model.NodeState;
import com.comunita.model.SourceCommand;
import org.junit.jupiter.api.Test;

import java.util.List;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

class ControlLogicTest {

    private final ControlLogic logic = new ControlLogic();

    private static final double TOL = 1e-6;

    @Test
    void soloDonatori() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, -0.30),
                new NodeState(2, -0.50)));
        assertTrue(out.isEmpty(), "senza richiedenti non si alloca nulla");
    }

    @Test
    void soloRichiedenti() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.30),
                new NodeState(2, 0.40)));
        assertTrue(out.isEmpty(), "senza donatori il deficit resta scoperto");
    }

    @Test
    void bilanciatoUnoAUno() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.20),
                new NodeState(2, -0.20)));
        assertEquals(1, out.size());
        Allocation a = out.get(0);
        assertEquals(2, a.from());
        assertEquals(1, a.to());
        assertEquals(0.20, a.amount(), TOL);
    }

    @Test
    void multiDonatore() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.30),
                new NodeState(2, -0.15),
                new NodeState(3, -0.20)));
        assertEquals(2, out.size());

        assertEquals(3, out.get(0).from());
        assertEquals(0.20, out.get(0).amount(), TOL);
        assertEquals(2, out.get(1).from());
        assertEquals(0.10, out.get(1).amount(), TOL);

        double totale = out.stream().mapToDouble(Allocation::amount).sum();
        assertEquals(0.30, totale, TOL);
    }

    @Test
    void surplusInsufficiente() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.50),
                new NodeState(2, -0.20)));
        assertEquals(1, out.size());
        assertEquals(0.20, out.get(0).amount(), TOL);
    }

    @Test
    void deficitMultipliPriorita() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.40),
                new NodeState(2, 0.10),
                new NodeState(3, -0.40)));

        assertEquals(1, out.size());
        assertEquals(3, out.get(0).from());
        assertEquals(1, out.get(0).to());
        assertEquals(0.40, out.get(0).amount(), TOL);
    }

    @Test
    void neutroIgnorato() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.20),
                new NodeState(2, 0.03),
                new NodeState(3, -0.20)));
        assertEquals(1, out.size());
        assertEquals(3, out.get(0).from());
        assertEquals(1, out.get(0).to());
        assertEquals(0.20, out.get(0).amount(), TOL);
    }

    @Test
    void policyCambiaAllocazione() {

        List<NodeState> nodes = List.of(
                new NodeState(1, 0.30, 0.80),
                new NodeState(2, 0.20, 0.10),
                new NodeState(3, -0.20, 0.50));

        logic.setPolicy(Policy.FAIRNESS);
        List<Allocation> fair = logic.match(nodes);
        assertEquals(1, fair.size());
        assertEquals(1, fair.get(0).to());

        logic.setPolicy(Policy.SOC);
        List<Allocation> soc = logic.match(nodes);
        assertEquals(1, soc.size());
        assertEquals(2, soc.get(0).to());
    }

    @Test
    void decideSourcesCommunityEGrid() {
        List<NodeState> nodes = List.of(
                new NodeState(1, 0.20),
                new NodeState(2, 0.30),
                new NodeState(3, -0.20),
                new NodeState(4, 0.02));
        List<Allocation> allocs = List.of(new Allocation(3, 1, 0.20));

        List<SourceCommand> cmds = logic.decideSources(nodes, allocs);
        assertEquals(2, cmds.size());
        assertEquals("community", sourceOf(cmds, 1));
        assertEquals("grid", sourceOf(cmds, 2));
    }

    private static String sourceOf(List<SourceCommand> cmds, int node) {
        return cmds.stream().filter(c -> c.node() == node).findFirst()
                .orElseThrow().source();
    }
}
