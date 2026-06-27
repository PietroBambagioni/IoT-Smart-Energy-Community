package com.comunita.coap;

import java.net.InetAddress;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

public final class NodeAddressRegistry {

    private final Map<Integer, String> addr = new ConcurrentHashMap<>();

    public void put(int node, String ipv6) {
        if (ipv6 != null && !ipv6.isEmpty()) {
            addr.put(node, ipv6);
        }
    }

    public String get(int node) {
        return addr.get(node);
    }

    public int size() {
        return addr.size();
    }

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

        }
        return "";
    }
}
