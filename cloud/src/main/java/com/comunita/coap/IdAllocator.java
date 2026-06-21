package com.comunita.coap;

import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * Allocatore idempotente di id logici 1..N per i nodi (Fase 3 — id dinamico).
 *
 * Chiave: l'IID (ultimi 64 bit) dell'indirizzo IPv6 reale del nodo, che deriva
 * dall'EUI-64 del chip → STABILE per dispositivo e portabile (nRF52840). La cloud
 * lo ricava dal source address del POST /registry; il nodo non deve mandare nulla.
 *
 * In-memory: gli id sono stabili finché gira la cloud. Un riavvio della cloud
 * ri-assegna da zero — accettabile, perché l'id è un "posto" e i dongle sono
 * intercambiabili (la serie dati segue il posto, id→idx). Vedi docs/design_id_dinamico.md.
 *
 * Thread-safe: assign() è chiamato dal thread CoAP (Californium). computeIfAbsent
 * su ConcurrentHashMap è atomico → niente race su MAX+1.
 */
public final class IdAllocator {

    private final Map<String, Integer> byKey = new ConcurrentHashMap<>();
    private final AtomicInteger next = new AtomicInteger(1);

    /** Id del nodo con quella chiave; ne assegna uno nuovo (incrementale) se nuovo. */
    public int assign(String iidKey) {
        return byKey.computeIfAbsent(iidKey, k -> next.getAndIncrement());
    }

    public int size() {
        return byKey.size();
    }
}
