package com.comunita.model;

/**
 * Stato energetico di un nodo, input della control logic (Fase 3.1).
 *
 * È la vista "istantanea" che la cloud ha di un nodo a un dato ciclo, derivata
 * dall'ultima telemetria (§4.1):
 *   - net-load in kWh (net = cons - gen → net > 0 deficit, net < 0 surplus);
 *   - soc in [0..1], usato dalla policy SOC (Fase 3.2) per dare priorità a chi ha
 *     la batteria più scarica.
 *
 * I nodi "stale" (telemetria troppo vecchia) o in override (islanding) vengono
 * filtrati a monte: la control logic riceve solo i nodi attivi da abbinare.
 */
public record NodeState(int node, double net, double soc) {

    /** Comodo per i casi in cui il SoC è irrilevante (policy non-SOC, test 3.1). */
    public NodeState(int node, double net) {
        this(node, net, 0.5);
    }
}
