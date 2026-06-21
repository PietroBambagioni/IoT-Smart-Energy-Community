package com.comunita.model;

/**
 * Sorgente decisa per un nodo dalla control logic (Fase 3.3).
 *
 * Dice "il nodo `node` deve usare la sorgente `source`" (grid|community|battery)
 * → in Fase 3.3 diventa un `PUT /source` (CON) verso il nodo, che accende il LED
 * corrispondente. Si comanda solo i richiedenti: servito dalla comunità →
 * `community` (LED verde), deficit scoperto → `grid` (LED rosso, backstop rete).
 */
public record SourceCommand(int node, String source) {
}
