package com.comunita.coap;

import org.eclipse.californium.core.CoapClient;
import org.eclipse.californium.core.CoapResponse;
import org.eclipse.californium.core.coap.MediaTypeRegistry;
import org.eclipse.californium.elements.exception.ConnectorException;

import java.io.IOException;

/**
 * Client CoAP della cloud verso gli attuatori dei nodi (Fase 3.3).
 *
 * Per ora espone PUT /source (CON): imposta la sorgente attiva di un nodo →
 * il nodo accende il LED corrispondente (grid=rosso / community=verde /
 * battery=giallo, res-source.c). È la metà "client verso gli attuatori" della
 * cloud (l'altra è la metà server su /registry, Fase 2.6).
 *
 * Indirizzo del nodo: l'**indirizzo IPv6 reale** appreso dalla registrazione CoAP
 * (NodeAddressRegistry, source address del POST /registry) — passato dal Dispatcher.
 * Portabile sui dongle nRF52840 (niente convenzione Cooja `fd00::20N`, che valeva
 * solo in simulazione). Il nodo, per la negoziazione P2P, usa la propria neighbor
 * table reale (peer_global_from_nbr): i due lati sono indipendenti.
 */
public final class CommandClient {

    /** PUT /source su un nodo al suo indirizzo IPv6 reale. true se successo. */
    public boolean putSource(String ipv6, String source) {
        String uri = "coap://[" + ipv6 + "]/source";
        CoapClient client = new CoapClient(uri);
        try {
            CoapResponse r = client.put("source=" + source,
                    MediaTypeRegistry.TEXT_PLAIN);
            boolean ok = r != null && r.isSuccess();
            System.out.printf("CoAP PUT %s source=%s -> %s%n", uri, source,
                    r == null ? "timeout" : r.getCode());
            return ok;
        } catch (ConnectorException | IOException e) {
            System.err.printf("CoAP PUT %s fallita: %s%n", uri, e.getMessage());
            return false;
        } finally {
            client.shutdown();
        }
    }

    /** GET /neighbors su un nodo: ritorna il body testuale (tabella vicini) o null. */
    public String getNeighbors(String ipv6) {
        String uri = "coap://[" + ipv6 + "]/neighbors";
        CoapClient client = new CoapClient(uri);
        try {
            CoapResponse r = client.get();
            if (r != null && r.isSuccess()) {
                return r.getResponseText();
            }
            System.out.printf("CoAP GET %s -> %s%n", uri, r == null ? "timeout" : r.getCode());
            return null;
        } catch (ConnectorException | IOException e) {
            System.err.printf("CoAP GET %s fallita: %s%n", uri, e.getMessage());
            return null;
        } finally {
            client.shutdown();
        }
    }
}
