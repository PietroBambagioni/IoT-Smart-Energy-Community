package com.comunita.coap;

import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/**
 * Directory in-memory id-nodo → indirizzo IPv6 reale (Fase 3, flusso
 * cloud-directed). La popola {@link RegistryResource} leggendo il source address
 * del POST /registry: è l'indirizzo VERO del nodo, quindi PORTABILE (vale anche
 * sui dongle nRF52840, niente convenzione Cooja).
 *
 * La cloud la usa per dire al richiedente X l'indirizzo del donatore Y nel
 * messaggio community/&lt;X&gt;/status: X poi parla direttamente con Y via CoAP.
 *
 * Thread-safe: scritta dal thread CoAP (Californium), letta dal control loop.
 */
public final class NodeAddressRegistry {

    private final Map<Integer, String> addr = new ConcurrentHashMap<>();

    /** Registra/aggiorna l'indirizzo IPv6 di un nodo (no-op se null). */
    public void put(int node, String ipv6) {
        if (ipv6 != null && !ipv6.isEmpty()) {
            addr.put(node, ipv6);
        }
    }

    /** Indirizzo IPv6 del nodo, o null se non ancora registrato via CoAP. */
    public String get(int node) {
        return addr.get(node);
    }

    public int size() {
        return addr.size();
    }
}
