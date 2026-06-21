package com.comunita.control;

import com.comunita.model.Allocation;
import com.comunita.model.NodeState;
import com.comunita.model.SourceCommand;
import org.junit.jupiter.api.Test;

import java.util.List;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertTrue;

/**
 * Test del matching greedy (Fase 3.1, done-when: "allocazione corretta su dati
 * sintetici"). Casi del CLAUDE.md: solo donatori, solo richiedenti, bilanciato
 * (multi-donatore), nodo stale (escluso a monte). net in kWh: >0 deficit, <0 surplus.
 */
class ControlLogicTest {

    private final ControlLogic logic = new ControlLogic();

    private static final double TOL = 1e-6;

    /** Solo donatori (nessun deficit) → nessuna allocazione. */
    @Test
    void soloDonatori() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, -0.30),
                new NodeState(2, -0.50)));
        assertTrue(out.isEmpty(), "senza richiedenti non si alloca nulla");
    }

    /** Solo richiedenti (nessun surplus) → nessuna allocazione (resta sulla rete). */
    @Test
    void soloRichiedenti() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.30),
                new NodeState(2, 0.40)));
        assertTrue(out.isEmpty(), "senza donatori il deficit resta scoperto");
    }

    /** Un donatore copre esattamente un richiedente → singola allocazione. */
    @Test
    void bilanciatoUnoAUno() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.20),    // deficit 0.20
                new NodeState(2, -0.20))); // surplus 0.20
        assertEquals(1, out.size());
        Allocation a = out.get(0);
        assertEquals(2, a.from());
        assertEquals(1, a.to());
        assertEquals(0.20, a.amount(), TOL);
    }

    /** Deficit coperto da PIÙ donatori (0.20+0.10 su 0.30), in ordine di surplus desc. */
    @Test
    void multiDonatore() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.30),     // deficit 0.30 kWh
                new NodeState(2, -0.15),    // surplus 0.15 kWh
                new NodeState(3, -0.20)));   // surplus 0.20 kWh
        assertEquals(2, out.size());
        // Il donatore con più surplus (nodo 3, 0.20) viene servito per primo.
        assertEquals(3, out.get(0).from());
        assertEquals(0.20, out.get(0).amount(), TOL);
        assertEquals(2, out.get(1).from());
        assertEquals(0.10, out.get(1).amount(), TOL); // residuo 0.10 dai 0.15
        // Il deficit è coperto interamente (0.20 + 0.10 = 0.30).
        double totale = out.stream().mapToDouble(Allocation::amount).sum();
        assertEquals(0.30, totale, TOL);
    }

    /** Surplus insufficiente: si alloca solo ciò che c'è, il resto resta scoperto. */
    @Test
    void surplusInsufficiente() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.50),     // deficit 0.50
                new NodeState(2, -0.20)));  // surplus 0.20
        assertEquals(1, out.size());
        assertEquals(0.20, out.get(0).amount(), TOL); // solo 0.20, 0.30 va sulla rete
    }

    /** Un richiedente servito da un donatore, mentre un secondo deficit resta scoperto. */
    @Test
    void deficitMultipliPriorita() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.40),     // deficit maggiore → servito per primo
                new NodeState(2, 0.10),     // deficit minore
                new NodeState(3, -0.40)));  // surplus 0.40 (copre solo il primo)
        // Il richiedente con deficit maggiore (nodo 1) prende tutto il surplus.
        assertEquals(1, out.size());
        assertEquals(3, out.get(0).from());
        assertEquals(1, out.get(0).to());
        assertEquals(0.40, out.get(0).amount(), TOL);
    }

    /** Nodi neutri (|net| <= EPS) ignorati: non donano né chiedono. */
    @Test
    void neutroIgnorato() {
        List<Allocation> out = logic.match(List.of(
                new NodeState(1, 0.20),     // deficit
                new NodeState(2, 0.03),     // neutro (sotto EPS=0.05)
                new NodeState(3, -0.20)));  // surplus
        assertEquals(1, out.size());
        assertEquals(3, out.get(0).from()); // solo il nodo 3 (surplus) dona; il neutro è ignorato
        assertEquals(1, out.get(0).to());
        assertEquals(0.20, out.get(0).amount(), TOL);
    }

    // --- Fase 3.2: la policy cambia l'allocazione a parità di input ---------

    /** Surplus scarso, due richiedenti: FAIRNESS serve il deficit maggiore;
     * SOC serve la batteria più scarica → l'allocazione cambia (done-when 3.2). */
    @Test
    void policyCambiaAllocazione() {
        // R1: deficit 0.30, batteria carica (0.80); R2: deficit 0.20, batteria scarica (0.10).
        List<NodeState> nodes = List.of(
                new NodeState(1, 0.30, 0.80),
                new NodeState(2, 0.20, 0.10),
                new NodeState(3, -0.20, 0.50)); // un solo donatore: surplus 0.20

        logic.setPolicy(Policy.FAIRNESS);
        List<Allocation> fair = logic.match(nodes);
        assertEquals(1, fair.size());
        assertEquals(1, fair.get(0).to()); // deficit maggiore (nodo 1) servito per primo

        logic.setPolicy(Policy.SOC);
        List<Allocation> soc = logic.match(nodes);
        assertEquals(1, soc.size());
        assertEquals(2, soc.get(0).to()); // batteria più scarica (nodo 2) servita per prima
    }

    // --- Fase 3.3: decisione della sorgente per nodo -----------------------

    /** Richiedente servito → "community"; richiedente scoperto → "grid";
     * donatori e neutri non compaiono (LED invariato). */
    @Test
    void decideSourcesCommunityEGrid() {
        List<NodeState> nodes = List.of(
                new NodeState(1, 0.20),     // richiedente, sarà servito
                new NodeState(2, 0.30),     // richiedente, resterà scoperto
                new NodeState(3, -0.20),    // donatore
                new NodeState(4, 0.02));    // neutro (sotto EPS)
        List<Allocation> allocs = List.of(new Allocation(3, 1, 0.20));

        List<SourceCommand> cmds = logic.decideSources(nodes, allocs);
        assertEquals(2, cmds.size()); // solo i due richiedenti
        assertEquals("community", sourceOf(cmds, 1));
        assertEquals("grid", sourceOf(cmds, 2));
    }

    private static String sourceOf(List<SourceCommand> cmds, int node) {
        return cmds.stream().filter(c -> c.node() == node).findFirst()
                .orElseThrow().source();
    }
}
