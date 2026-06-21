package com.comunita.coap;

import com.comunita.db.Db;
import com.comunita.model.Device;
import com.fasterxml.jackson.databind.ObjectMapper;
import org.eclipse.californium.core.CoapResource;
import org.eclipse.californium.core.coap.CoAP.ResponseCode;
import org.eclipse.californium.core.server.resources.CoapExchange;

/**
 * Risorsa CoAP /registry sulla cloud (Californium CoapServer, §4.2 / Fase 2.6).
 *
 * Mirror CoAP della registrazione dinamica: il nodo fa da client con POST /registry
 * (CON, 2.5) inviando lo stesso payload §4.1 della pubblicazione MQTT. Qui lo si
 * deserializza in Device e si fa l'upsert idempotente in `devices` — la stessa
 * riga arriva anche via MQTT, ma l'upsert su id (PK) non duplica.
 */
public final class RegistryResource extends CoapResource {

    private final Db db;
    private final NodeAddressRegistry addresses;
    private final ObjectMapper json = new ObjectMapper();

    public RegistryResource(Db db, NodeAddressRegistry addresses) {
        super("registry");
        this.db = db;
        this.addresses = addresses;
        getAttributes().setTitle("Device registry (mirror CoAP §4.1)");
    }

    @Override
    public void handlePOST(CoapExchange exchange) {
        try {
            Device d = json.readValue(exchange.getRequestPayload(), Device.class);
            db.upsertDevice(d);
            // Fase 3: impara l'indirizzo IPv6 REALE del nodo dal source address del
            // POST (portabile: niente convenzione Cooja) → mappa id→indirizzo, usata
            // per dire al richiedente l'indirizzo del donatore (community/<id>/status).
            String src = exchange.getSourceAddress().getHostAddress();
            addresses.put(d.node, src);
            System.out.printf("registry CoAP <- node=%d type=%s addr=%s%n", d.node, d.type, src);
            exchange.respond(ResponseCode.CREATED);
        } catch (Exception e) {
            System.err.println("RegistryResource: payload scartato: " + e.getMessage());
            exchange.respond(ResponseCode.BAD_REQUEST);
        }
    }
}
