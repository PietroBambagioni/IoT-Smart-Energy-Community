package com.comunita.control;

import com.comunita.coap.CommandClient;
import com.comunita.coap.NodeAddressRegistry;
import com.comunita.model.Allocation;
import com.comunita.model.SourceCommand;
import com.comunita.mqtt.MqttIngest;

import java.util.List;

/**
 * Invio comandi agli attuatori (Fase 3.3 + flusso cloud-directed di Fase 3).
 *
 *  - `community/<to>/status` (MQTT): istruisce il richiedente su CHI contattare
 *    — id + **indirizzo IPv6 reale** del donatore (da {@link NodeAddressRegistry},
 *    appreso dalla registrazione CoAP) — e quanto → il nodo esegue GET /surplus +
 *    POST /allocate verso quell'indirizzo (resta client CoAP);
 *  - `PUT /source` (CoAP CON): imposta la sorgente di ogni nodo → LED.
 *
 * È solo orchestrazione di I/O: la decisione (allocazioni e sorgenti) è calcolata
 * a monte da ControlLogic (metodi puri). Il loop periodico che chiama dispatch è
 * la Fase 3.7.
 */
public final class Dispatcher {

    private final MqttIngest mqtt;
    private final CommandClient coap;
    private final NodeAddressRegistry addresses;

    public Dispatcher(MqttIngest mqtt, CommandClient coap, NodeAddressRegistry addresses) {
        this.mqtt = mqtt;
        this.coap = coap;
        this.addresses = addresses;
    }

    public void dispatch(List<Allocation> allocations, List<SourceCommand> sources) {
        // 1) Istruzioni di scambio al richiedente: id + indirizzo reale del donatore.
        for (Allocation a : allocations) {
            try {
                String donorAddr = addresses.get(a.from());
                if (donorAddr == null) {
                    System.err.printf("status node=%d: indirizzo del donatore %d sconosciuto "
                            + "(registrazione CoAP non ricevuta) -> il nodo userà il fallback%n",
                            a.to(), a.from());
                }
                mqtt.publishStatus(a.to(), a.from(), donorAddr, a.amount());
            } catch (Exception e) {
                System.err.printf("status node=%d fallito: %s%n", a.to(), e.getMessage());
            }
        }
        // 2) Attuazione sorgente/LED su ogni nodo comandato, al suo indirizzo IPv6
        //    reale (appreso dalla registrazione CoAP). Se ignoto: skip + log.
        for (SourceCommand s : sources) {
            String addr = addresses.get(s.node());
            if (addr == null) {
                System.err.printf("PUT /source node=%d: indirizzo sconosciuto "
                        + "(registrazione CoAP non ricevuta) -> skip%n", s.node());
                continue;
            }
            coap.putSource(addr, s.source());
        }
    }
}
