package com.comunita.model;

import com.fasterxml.jackson.annotation.JsonIgnoreProperties;

import java.util.List;

/**
 * Registrazione dinamica del nodo (contratto §4.1 del piano).
 *
 * Mappa il payload JSON pubblicato/inviato dal prosumer al boot, identico sui due
 * canali (MQTT su community/registry, Fase 2.4; CoAP POST /registry, Fase 2.5):
 *   {"node":1,"type":"prosumer","cap_kwp":1.68,
 *    "res":["/surplus","/soc","/allocate","/source"],"proto":["mqtt","coap"]}
 *
 * Lo schema `devices` (§4.4) ha colonne singole protocol/resource: la fusione
 * delle liste res/proto avviene in Db.upsertDevice. I campi extra si ignorano.
 */
@JsonIgnoreProperties(ignoreUnknown = true)
public class Device {
    public int node;            // id logico del nodo → devices.id
    public String type;         // prosumer / sensor / actuator
    public float cap_kwp;       // potenza di picco PV dichiarata
    public List<String> res;    // risorse CoAP esposte
    public List<String> proto;  // protocolli supportati: mqtt / coap
}
