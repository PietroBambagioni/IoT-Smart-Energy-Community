package com.comunita.control;

public final class RunState {

    public static final int DEFAULT_SLOT_MS = 2000;

    public enum Scenario { BASELINE, CONGESTION, FAILURE }

    private volatile Scenario scenario = Scenario.BASELINE;

    private volatile boolean adaptiveRate = false;
    private volatile boolean adaptiveFilter = false;
    private volatile int commandedSlotMs = DEFAULT_SLOT_MS;

    public Scenario scenario() {
        return scenario;
    }

    public boolean adaptiveRate() {
        return adaptiveRate;
    }

    public boolean adaptiveFilter() {
        return adaptiveFilter;
    }

    public int commandedSlotMs() {
        return commandedSlotMs;
    }

    public void setAdaptiveRate(boolean a) {
        this.adaptiveRate = a;
    }

    public void setAdaptiveFilter(boolean a) {
        this.adaptiveFilter = a;
    }

    public void setCommandedSlotMs(int ms) {
        this.commandedSlotMs = ms;
    }
}
