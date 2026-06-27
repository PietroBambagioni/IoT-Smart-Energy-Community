package com.comunita.control;

import com.comunita.model.Allocation;
import com.comunita.model.NodeState;
import com.comunita.model.SourceCommand;

import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

public class ControlLogic {

    public static final double EPS_KWH = 0.05;

    private Policy policy = Policy.FAIRNESS;

    public void setPolicy(Policy policy) {
        this.policy = policy;
    }

    public Policy policy() {
        return policy;
    }

    private static final class Donor {
        final int node;
        double surplus;

        Donor(int node, double surplus) {
            this.node = node;
            this.surplus = surplus;
        }
    }

    public List<Allocation> match(List<NodeState> nodes) {
        List<Donor> donors = new ArrayList<>();
        List<NodeState> requesters = new ArrayList<>();

        for (NodeState n : nodes) {
            if (n.net() < -EPS_KWH) {
                donors.add(new Donor(n.node(), -n.net()));
            } else if (n.net() > EPS_KWH) {
                requesters.add(n);
            }

        }

        donors.sort(Comparator.comparingDouble((Donor d) -> d.surplus).reversed());
        requesters.sort(requesterOrder());

        List<Allocation> allocations = new ArrayList<>();
        for (NodeState r : requesters) {
            double remaining = r.net();
            for (Donor d : donors) {
                if (remaining <= EPS_KWH) {
                    break;
                }
                if (d.surplus <= 0.0) {
                    continue;
                }
                double q = round3(Math.min(d.surplus, remaining));
                if (q <= 0.0) {
                    continue;
                }
                allocations.add(new Allocation(d.node, r.node(), q));
                d.surplus -= q;
                remaining -= q;
            }
        }
        return allocations;
    }

    private Comparator<NodeState> requesterOrder() {
        if (policy == Policy.SOC) {
            return Comparator.comparingDouble(NodeState::soc);
        }

        return Comparator.comparingDouble(NodeState::net).reversed();
    }

    public List<SourceCommand> decideSources(List<NodeState> nodes,
                                             List<Allocation> allocations) {
        Set<Integer> served = new HashSet<>();
        for (Allocation a : allocations) {
            served.add(a.to());
        }
        List<SourceCommand> cmds = new ArrayList<>();
        for (NodeState n : nodes) {
            if (n.net() > EPS_KWH) {
                cmds.add(new SourceCommand(n.node(),
                        served.contains(n.node()) ? "community" : "grid"));
            }
        }
        return cmds;
    }

    private static double round3(double kwh) {
        return Math.round(kwh * 1000.0) / 1000.0;
    }
}
