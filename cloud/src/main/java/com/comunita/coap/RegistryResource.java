package com.comunita.coap;

import com.comunita.db.Db;
import com.comunita.model.Device;
import com.fasterxml.jackson.databind.ObjectMapper;
import org.eclipse.californium.core.CoapResource;
import org.eclipse.californium.core.coap.CoAP.ResponseCode;
import org.eclipse.californium.core.server.resources.CoapExchange;

import java.net.InetAddress;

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
        getAttributes().setTitle("Device registry + id assignment");
    }

    @Override
    public void handlePOST(CoapExchange exchange) {
        try {
            Device d = json.readValue(exchange.getRequestPayload(), Device.class);

            String src = exchange.getSourceAddress().getHostAddress();
            int id = allocator.assign(iidKey(exchange.getSourceAddress()));
            d.node = id;
            db.upsertDevice(d);

            addresses.put(id, src);
            System.out.printf("registry CoAP <- type=%s addr=%s -> id=%d%n", d.type, src, id);

            exchange.respond(ResponseCode.CREATED, Integer.toString(id));
        } catch (Exception e) {
            System.err.println("RegistryResource: payload scartato: " + e.getMessage());
            exchange.respond(ResponseCode.BAD_REQUEST);
        }
    }

    private static String iidKey(InetAddress a) {
        byte[] b = a.getAddress();
        if (b.length == 16) {
            StringBuilder sb = new StringBuilder(16);
            for (int i = 8; i < 16; i++) {
                sb.append(String.format("%02x", b[i]));
            }
            return sb.toString();
        }
        return a.getHostAddress();
    }
}
