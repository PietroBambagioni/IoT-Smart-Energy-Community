package com.comunita.coap;

import com.comunita.db.Db;
import com.comunita.model.Device;
import com.fasterxml.jackson.databind.ObjectMapper;
import org.eclipse.californium.core.CoapResource;
import org.eclipse.californium.core.coap.CoAP.ResponseCode;
import org.eclipse.californium.core.server.resources.CoapExchange;

import java.net.InetAddress;

/**
 * Risorsa CoAP /registry sulla cloud (Californium CoapServer, §4.2 / Fase 2.6 +
 * id dinamico di Fase 3).
 *
 * È il **canale di assegnazione dell'id**: il nodo fa POST /registry (CON) senza
 * conoscere ancora il proprio id; la cloud lo **assegna** in modo idempotente
 * sull'IID del source address (EUI-64, stabile per chip → portabile su nRF52840),
 * fa l'upsert in `devices`, impara l'indirizzo reale (NodeAddressRegistry) e
 * **ritorna l'id** nel body della risposta 2.01 (text/plain decimale). Il nodo lo
 * adotta e da lì costruisce topic/serie dati. Vedi docs/design_id_dinamico.md.
 *
 * Il `node` eventualmente presente nel payload di richiesta è ignorato ai fini
 * dell'assegnazione (la cloud è la fonte di verità). La registrazione MQTT è il
 * secondo canale (entrambi i protocolli, requisito bando) e fa upsert idempotente.
 */
public final class RegistryResource extends CoapResource {

    private final Db db;
    private final NodeAddressRegistry addresses;
    private final IdAllocator allocator;
    private final ObjectMapper json = new ObjectMapper();

    public RegistryResource(Db db, NodeAddressRegistry addresses, IdAllocator allocator) {
        super("registry");
        this.db = db;
        this.addresses = addresses;
        this.allocator = allocator;
        getAttributes().setTitle("Device registry + id assignment (CoAP §4.1)");
    }

    @Override
    public void handlePOST(CoapExchange exchange) {
        try {
            Device d = json.readValue(exchange.getRequestPayload(), Device.class);
            // Assegna l'id sull'IID del source address (idempotente per chip).
            String src = exchange.getSourceAddress().getHostAddress();
            int id = allocator.assign(iidKey(exchange.getSourceAddress()));
            d.node = id;
            db.upsertDevice(d);
            // Impara l'indirizzo IPv6 REALE del nodo → mappa id→indirizzo, usata per
            // dire al richiedente l'indirizzo del donatore e per il PUT /source (LED).
            addresses.put(id, src);
            System.out.printf("registry CoAP <- type=%s addr=%s -> id=%d%n", d.type, src, id);
            // Ritorna l'id assegnato: il nodo lo adotta e configura topic/serie dati.
            exchange.respond(ResponseCode.CREATED, Integer.toString(id));
        } catch (Exception e) {
            System.err.println("RegistryResource: payload scartato: " + e.getMessage());
            exchange.respond(ResponseCode.BAD_REQUEST);
        }
    }

    /** Chiave stabile per chip: IID = ultimi 8 byte (64 bit) dell'indirizzo IPv6. */
    private static String iidKey(InetAddress a) {
        byte[] b = a.getAddress();
        if (b.length == 16) {
            StringBuilder sb = new StringBuilder(16);
            for (int i = 8; i < 16; i++) {
                sb.append(String.format("%02x", b[i]));
            }
            return sb.toString();
        }
        return a.getHostAddress();   // fallback (non-IPv6, non atteso)
    }
}
