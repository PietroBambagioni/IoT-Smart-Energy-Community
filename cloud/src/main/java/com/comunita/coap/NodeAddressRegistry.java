package com.comunita.coap;

import java.net.InetAddress;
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

    /**
     * Reverse-lookup: id del nodo il cui indirizzo registrato ha lo stesso IID
     * (ultimi 64 bit) di {@code ipv6}, o null se ignoto. Serve alla CLI per
     * annotare con l'id i vicini riportati da un nodo (che conosce solo gli
     * indirizzi, non gli id assegnati dalla cloud). L'IID e' stabile per chip
     * (EUI-64), quindi link-local e globale di uno stesso nodo combaciano.
     */
    public Integer idForAddress(String ipv6) {
        String iid = iidOf(ipv6);
        if (iid.isEmpty()) {
            return null;
        }
        for (Map.Entry<Integer, String> e : addr.entrySet()) {
            if (iid.equals(iidOf(e.getValue()))) {
                return e.getKey();
            }
        }
        return null;
    }

    /** IID (ultimi 8 byte, hex) di un indirizzo IPv6, o "" se non parsabile. */
    static String iidOf(String ipv6) {
        try {
            byte[] b = InetAddress.getByName(ipv6).getAddress();
            if (b.length == 16) {
                StringBuilder sb = new StringBuilder(16);
                for (int i = 8; i < 16; i++) {
                    sb.append(String.format("%02x", b[i]));
                }
                return sb.toString();
            }
        } catch (Exception ignored) {
            // indirizzo non valido: nessun match
        }
        return "";
    }
}
