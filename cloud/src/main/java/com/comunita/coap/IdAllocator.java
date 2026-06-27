package com.comunita.coap;

import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.atomic.AtomicInteger;

public final class IdAllocator {

    private final Map<String, Integer> byKey = new ConcurrentHashMap<>();
    private final AtomicInteger next = new AtomicInteger(1);

    public int assign(String iidKey) {
        return byKey.computeIfAbsent(iidKey, k -> next.getAndIncrement());
    }

    public int size() {
        return byKey.size();
    }
}
