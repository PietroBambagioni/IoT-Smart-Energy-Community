package com.comunita.control;

import com.comunita.coap.CommandClient;
import com.comunita.model.Allocation;
import com.comunita.model.SourceCommand;
import com.comunita.mqtt.MqttIngest;

import java.util.List;

/**
 * Invio comandi agli attuatori (Fase 3.3): lega l'esito del matching ai due
 * canali decisi in §10.
 *
 *  - `community/<to>/status` (MQTT): istruisce il richiedente su chi contattare e
 *    quanto → il nodo esegue GET /surplus + POST /allocate verso il donatore;
 *  - `PUT /source` (CoAP CON): imposta la sorgente di ogni nodo → LED.
 *
 * È solo orchestrazione di I/O: la decisione (allocazioni e sorgenti) è calcolata
 * a monte da ControlLogic (metodi puri). Il loop periodico che chiama dispatch è
 * la Fase 3.7.
 */
public final class Dispatcher {

    private final MqttIngest mqtt;
    private final CommandClient coap;

    public Dispatcher(MqttIngest mqtt, CommandClient coap) {
        this.mqtt = mqtt;
        this.coap = coap;
    }

    public void dispatch(List<Allocation> allocations, List<SourceCommand> sources) {
        // 1) Istruzioni di scambio al richiedente (una per abbinamento donatore→richiedente).
        for (Allocation a : allocations) {
            try {
                mqtt.publishStatus(a.to(), a.from(), a.amount());
            } catch (Exception e) {
                System.err.printf("status node=%d fallito: %s%n", a.to(), e.getMessage());
            }
        }
        // 2) Attuazione sorgente/LED su ogni nodo comandato.
        for (SourceCommand s : sources) {
            coap.putSource(s.node(), s.source());
        }
    }
}
