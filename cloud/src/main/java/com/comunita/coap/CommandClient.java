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
 * Indirizzo del nodo: convenzione Cooja `<prefix>20N:N:N:N` (es. nodo 2 →
 * fd00::202:2:2:2). La cloud conosce gli id logici e usa questa convenzione per i
 * comandi; il nodo, per la negoziazione P2P, usa invece la neighbor table reale
 * (peer_global_from_nbr). Il prefisso è configurabile (coap.node_prefix) per
 * gestire la collisione di prefisso fd00::/64 → fd11::/64 (vedi guida 2.7).
 */
public final class CommandClient {

    private final String nodePrefix; // es. "fd00::"

    public CommandClient(String nodePrefix) {
        this.nodePrefix = nodePrefix;
    }

    /** PUT /source su un nodo. Ritorna true se la risposta CoAP è di successo. */
    public boolean putSource(int node, String source) {
        String uri = "coap://[" + nodeAddr(node) + "]/source";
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

    /** Indirizzo IPv6 del nodo: <prefix>20N:N:N:N (IID Cooja). */
    private String nodeAddr(int id) {
        return String.format("%s20%x:%x:%x:%x", nodePrefix, id, id, id, id);
    }
}
