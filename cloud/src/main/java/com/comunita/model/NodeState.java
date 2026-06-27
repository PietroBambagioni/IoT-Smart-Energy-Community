package com.comunita.model;

public record NodeState(int node, double net, double soc) {

    public NodeState(int node, double net) {
        this(node, net, 0.5);
    }
}
