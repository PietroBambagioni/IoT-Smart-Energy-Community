package com.comunita.coap;

import com.comunita.metrics.MetricsCollector;

import org.eclipse.californium.core.CoapClient;
import org.eclipse.californium.core.CoapResponse;
import org.eclipse.californium.core.coap.MediaTypeRegistry;
import org.eclipse.californium.elements.exception.ConnectorException;

import java.io.IOException;

public final class CommandClient {

    private MetricsCollector metrics;

    public void setMetrics(MetricsCollector metrics) {
        this.metrics = metrics;
    }

    public boolean putSource(String ipv6, String source) {
        String uri = "coap://[" + ipv6 + "]/source";
        CoapClient client = new CoapClient(uri);

        long t0 = System.nanoTime();
        try {
            CoapResponse r = client.put("source=" + source,
                    MediaTypeRegistry.TEXT_PLAIN);
            boolean ok = r != null && r.isSuccess();
            if (ok && metrics != null) {
                metrics.recordLatency((System.nanoTime() - t0) / 1_000_000.0);
            }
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
