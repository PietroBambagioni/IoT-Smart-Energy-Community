package com.comunita.model;

import com.fasterxml.jackson.annotation.JsonIgnoreProperties;

@JsonIgnoreProperties(ignoreUnknown = true)
public class Telemetry {
    public int node;
    public long ts;
    public float gen;
    public float cons;
    public float net;
    public float soc;
    public String cls;
    public int seq;
    public int ovr;
    public long ntx;
    public long nok;
}
