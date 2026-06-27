package com.comunita.mqtt;

import com.comunita.db.Db;
import com.comunita.metrics.MetricsCollector;
import com.comunita.model.Device;
import com.comunita.model.Telemetry;
import com.fasterxml.jackson.databind.ObjectMapper;
import org.eclipse.paho.client.mqttv3.IMqttDeliveryToken;
import org.eclipse.paho.client.mqttv3.MqttCallback;
import org.eclipse.paho.client.mqttv3.MqttClient;
import org.eclipse.paho.client.mqttv3.MqttConnectOptions;
import org.eclipse.paho.client.mqttv3.MqttException;
import org.eclipse.paho.client.mqttv3.MqttMessage;
import org.eclipse.paho.client.mqttv3.persist.MemoryPersistence;

import java.nio.charset.StandardCharsets;
import java.util.Locale;

public final class MqttIngest implements MqttCallback {

    private final MqttClient client;
    private final String telemetryTopic;
    private final String registryTopic;
    private final Db db;
    private final ObjectMapper json = new ObjectMapper();
    private MetricsCollector metrics;

    public void setMetrics(MetricsCollector metrics) {
        this.metrics = metrics;
    }

    public MqttIngest(String broker, String clientId, String telemetryTopic,
                      String registryTopic, Db db) throws MqttException {
        this.client = new MqttClient(broker, clientId, new MemoryPersistence());
        this.telemetryTopic = telemetryTopic;
        this.registryTopic = registryTopic;
        this.db = db;
    }

    public void start() throws MqttException {
        MqttConnectOptions opts = new MqttConnectOptions();
        opts.setCleanSession(true);
        opts.setAutomaticReconnect(true);
        client.setCallback(this);
        client.connect(opts);
        client.subscribe(telemetryTopic, 0);
        client.subscribe(registryTopic, 0);
        System.out.println("MqttIngest: connesso, sub " + telemetryTopic
                + " + " + registryTopic);
    }

    public void stop() throws MqttException {
        if (client.isConnected()) {
            client.disconnect();
        }
        client.close();
    }

    public void publishStatus(int node, int getFrom, String getFromAddr, double amount)
            throws MqttException {
        String topic = "community/" + node + "/status";
        String addr = getFromAddr == null ? "" : getFromAddr;
        String payload = String.format(Locale.US,
                "{\"get_from\":%d,\"get_from_addr\":\"%s\",\"amount\":%.3f,\"source\":\"community\"}",
                getFrom, addr, amount);
        client.publish(topic, payload.getBytes(StandardCharsets.UTF_8), 0, false);
        System.out.printf("status -> %s %s%n", topic, payload);
    }

    public void publishSlot(int slotMs) throws MqttException {
        String topic = "community/slot";
        String payload = String.format(Locale.US, "{\"slot_ms\":%d}", slotMs);

        client.publish(topic, payload.getBytes(StandardCharsets.UTF_8), 0, true);
        System.out.printf("slot -> %s %s%n", topic, payload);
    }

    public void publishFilter(boolean on) throws MqttException {
        String topic = "community/filter";
        String payload = String.format(Locale.US, "{\"on\":%d}", on ? 1 : 0);
        client.publish(topic, payload.getBytes(StandardCharsets.UTF_8), 0, true);
        System.out.printf("filter -> %s %s%n", topic, payload);
    }

    @Override
    public void messageArrived(String topic, MqttMessage message) {
        try {
            if (topic.equals(registryTopic)) {
                Device d = json.readValue(message.getPayload(), Device.class);
                db.upsertDevice(d);
                System.out.printf("registry MQTT <- node=%d type=%s%n", d.node, d.type);
                return;
            }
            Telemetry t = json.readValue(message.getPayload(), Telemetry.class);

            if (metrics != null && !metrics.record(t.node, t.seq, t.gen, t.cons, t.ntx, t.nok,
                    message.getPayload().length)) {
                System.out.printf("ingest %s -> node=%d seq=%d SCARTATO (dato inconsistente)%n",
                        topic, t.node, t.seq);
                return;
            }
            db.insertMeasurement(t);
            System.out.printf("ingest %s -> node=%d seq=%d net=%.3f%n",
                    topic, t.node, t.seq, t.net);
        } catch (Exception e) {

            System.err.println("MqttIngest: messaggio scartato (" + topic + "): " + e.getMessage());
        }
    }

    @Override
    public void connectionLost(Throwable cause) {
        System.err.println("MqttIngest: connessione persa: " + cause.getMessage());
    }

    @Override
    public void deliveryComplete(IMqttDeliveryToken token) {

    }
}
