package com.comunita.control;

import com.comunita.coap.CommandClient;
import com.comunita.coap.NodeAddressRegistry;
import com.comunita.model.Allocation;
import com.comunita.model.SourceCommand;
import com.comunita.mqtt.MqttIngest;

import java.util.List;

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
