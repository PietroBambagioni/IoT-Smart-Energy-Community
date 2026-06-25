package com.comunita.control;

/**
 * Stato runtime dell'esperimento (Fase 4 — stress test), condiviso tra CLI,
 * ControlLoop e MetricsCollector. Etichetta i campioni in `metrics` e governa
 * l'attivazione dell'adattamento.
 *
 *  - scenario: con quale scenario stiamo girando (baseline / congestion / failure)
 *    → finisce nella colonna metrics.scenario per le query a serie multiple;
 *  - adaptiveRate: meccanismo adattivo #1 — la cloud, su saturazione rilevata,
 *    riporta lo slot di telemetria al default (auto-revert del data rate);
 *  - adaptiveCoap: meccanismo adattivo #2 — sotto saturazione la cloud dice ai
 *    nodi di negoziare in CoAP NON (non-confirmable) invece di CON;
 *  - commandedSlotMs: l'ultimo slot comandato (da set-slot o dall'auto-revert),
 *    così il meccanismo #1 sa se c'è qualcosa da ripristinare.
 *
 * I due flag sono indipendenti → ogni meccanismo si valuta "con/senza" da solo
 * (bando). Campi volatile: letti/scritti da thread diversi (CLI, scheduler).
 */
public final class RunState {

    public static final int DEFAULT_SLOT_MS = 2000;

    public enum Scenario { BASELINE, CONGESTION, FAILURE }

    private volatile Scenario scenario = Scenario.BASELINE;
    private volatile boolean adaptiveRate = true;
    private volatile boolean adaptiveCoap = true;
    private volatile int commandedSlotMs = DEFAULT_SLOT_MS;

    public Scenario scenario() {
        return scenario;
    }

    public boolean adaptiveRate() {
        return adaptiveRate;
    }

    public boolean adaptiveCoap() {
        return adaptiveCoap;
    }

    public int commandedSlotMs() {
        return commandedSlotMs;
    }

    public void setScenario(Scenario s) {
        this.scenario = s;
    }

    public void setAdaptiveRate(boolean a) {
        this.adaptiveRate = a;
    }

    public void setAdaptiveCoap(boolean a) {
        this.adaptiveCoap = a;
    }

    public void setCommandedSlotMs(int ms) {
        this.commandedSlotMs = ms;
    }
}
