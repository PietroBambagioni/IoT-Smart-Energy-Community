package com.comunita.model;

import com.fasterxml.jackson.annotation.JsonIgnoreProperties;

/**
 * Telemetria del nodo (contratto §4.1 del piano).
 *
 * Mappa il payload JSON pubblicato dal prosumer su community/<id>/telemetry:
 *   {"node":1,"ts":<sim>,"gen":..,"cons":..,"net":..,"soc":..,"cls":"..","seq":..}
 *
 * Jackson popola i campi pubblici per nome (chiavi corte e stabili §4.3, così il
 * passaggio a CBOR non richiede di riscrivere il parser). I campi extra si ignorano.
 */
@JsonIgnoreProperties(ignoreUnknown = true)
public class Telemetry {
    public int node;     // id logico del nodo
    public long ts;      // sim-time (clock_seconds del mote); non persistito, vedi Db
    public float gen;    // generazione PV (kWh)
    public float cons;   // consumo (kWh)
    public float net;    // cons - gen (kWh); va in measurements.net_load
    public float soc;    // stato di carica batteria [0..1]
    public String cls;   // classe ML: surplus / neutro / deficit
    public int seq;      // contatore monotòno per nodo → base del PDR
    public int ovr;      // islanding manuale (bottone): 1 = isolato su PV+batteria, 0 = connesso
    public long ntx;     // Fase 4: contatore cumulativo richieste CoAP di negoziazione
    public long nok;     // Fase 4: contatore cumulativo allocazioni andate a buon fine
}
