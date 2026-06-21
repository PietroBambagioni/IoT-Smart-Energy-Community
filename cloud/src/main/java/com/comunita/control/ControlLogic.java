package com.comunita.control;

import com.comunita.model.Allocation;
import com.comunita.model.NodeState;
import com.comunita.model.SourceCommand;

import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * Control logic closed-loop: matching surplus↔deficit (Fase 3.1).
 *
 * Cuore della cloud: data la vista globale dei nodi attivi (NodeState), calcola
 * gli abbinamenti donatore→richiedente con un greedy (decisione di architettura
 * §10 di spiegazione.md):
 *   - donatori   (net < -EPS) ordinati per surplus decrescente;
 *   - richiedenti (net > +EPS) ordinati per deficit decrescente;
 *   - per ogni richiedente si attinge dai donatori finché il deficit è coperto
 *     (min(surplus_residuo, deficit_residuo)), supportando PIÙ donatori.
 *
 * Niente ottimizzazione: con 3–4 nodi il greedy è sufficiente e difendibile. Il
 * deficit residuo non coperto resta a carico della rete (backstop, gestito a
 * valle in Fase 3.3 con PUT /source="grid"); qui non genera allocazioni.
 *
 * Metodo puro (nessun I/O): l'output dipende solo dall'input → testabile su dati
 * sintetici (Fase 3.1, done-when). La lettura da MySQL e l'invio comandi sono
 * task separati (3.3/3.4).
 */
public class ControlLogic {

    /** Soglia di classe in kWh (== epsilon del piano, == EPS_WH=50 sul nodo). */
    public static final double EPS_KWH = 0.05;

    /** Policy di priorità corrente (Fase 3.2), commutabile via CLI (3.5). */
    private Policy policy = Policy.FAIRNESS;

    public void setPolicy(Policy policy) {
        this.policy = policy;
    }

    public Policy policy() {
        return policy;
    }

    /** Stato mutabile interno di un donatore mentre si esauriscono i suoi kWh. */
    private static final class Donor {
        final int node;
        double surplus; // kWh residui da cedere

        Donor(int node, double surplus) {
            this.node = node;
            this.surplus = surplus;
        }
    }

    /**
     * Calcola gli abbinamenti per il ciclo corrente.
     *
     * @param nodes nodi attivi (stale/override già filtrati a monte)
     * @return allocazioni donatore→richiedente, importi in kWh a 3 decimali
     */
    public List<Allocation> match(List<NodeState> nodes) {
        List<Donor> donors = new ArrayList<>();
        List<NodeState> requesters = new ArrayList<>();

        for (NodeState n : nodes) {
            if (n.net() < -EPS_KWH) {
                donors.add(new Donor(n.node(), -n.net())); // surplus = -net
            } else if (n.net() > EPS_KWH) {
                requesters.add(n);                          // deficit = net
            }
            // |net| <= EPS → neutro: non partecipa
        }

        // Donatori sempre per surplus desc; richiedenti secondo la policy (3.2).
        donors.sort(Comparator.comparingDouble((Donor d) -> d.surplus).reversed());
        requesters.sort(requesterOrder());

        List<Allocation> allocations = new ArrayList<>();
        for (NodeState r : requesters) {
            double remaining = r.net(); // deficit residuo del richiedente
            for (Donor d : donors) {
                if (remaining <= EPS_KWH) {
                    break;              // richiedente coperto
                }
                if (d.surplus <= 0.0) {
                    continue;           // donatore esaurito
                }
                double q = round3(Math.min(d.surplus, remaining));
                if (q <= 0.0) {
                    continue;           // sotto la risoluzione di 1 Wh
                }
                allocations.add(new Allocation(d.node, r.node(), q));
                d.surplus -= q;
                remaining -= q;
            }
        }
        return allocations;
    }

    /** Ordine dei richiedenti secondo la policy (3.2): FAIRNESS = deficit DESC,
     * SOC = soc crescente (batteria più scarica prima). */
    private Comparator<NodeState> requesterOrder() {
        if (policy == Policy.SOC) {
            return Comparator.comparingDouble(NodeState::soc);
        }
        // FAIRNESS / RECIPROCITY: priorità a chi ha il deficit maggiore.
        return Comparator.comparingDouble(NodeState::net).reversed();
    }

    /**
     * Decide la sorgente di ogni richiedente in base agli abbinamenti (Fase 3.3):
     * servito dalla comunità (compare come `to`) → "community"; deficit scoperto →
     * "grid" (backstop rete). Donatori e neutri non si comandano (LED invariato).
     * Metodo puro → testabile.
     */
    public List<SourceCommand> decideSources(List<NodeState> nodes,
                                             List<Allocation> allocations) {
        Set<Integer> served = new HashSet<>();
        for (Allocation a : allocations) {
            served.add(a.to());
        }
        List<SourceCommand> cmds = new ArrayList<>();
        for (NodeState n : nodes) {
            if (n.net() > EPS_KWH) { // richiedente
                cmds.add(new SourceCommand(n.node(),
                        served.contains(n.node()) ? "community" : "grid"));
            }
        }
        return cmds;
    }

    /** Arrotonda a 3 decimali (milli-kWh), come la convenzione fmt_kwh del nodo. */
    private static double round3(double kwh) {
        return Math.round(kwh * 1000.0) / 1000.0;
    }
}
