package com.comunita.mqtt;

import com.comunita.db.Db;
import com.comunita.model.Telemetry;
import com.fasterxml.jackson.databind.ObjectMapper;
import org.eclipse.paho.client.mqttv3.IMqttDeliveryToken;
import org.eclipse.paho.client.mqttv3.MqttCallback;
import org.eclipse.paho.client.mqttv3.MqttClient;
import org.eclipse.paho.client.mqttv3.MqttConnectOptions;
import org.eclipse.paho.client.mqttv3.MqttException;
import org.eclipse.paho.client.mqttv3.MqttMessage;
import org.eclipse.paho.client.mqttv3.persist.MemoryPersistence;

/**
 * Ingest MQTT della telemetria (Paho client, §1.2 / Fase 1.6 del piano).
 *
 * Si sottoscrive a community/+/telemetry, deserializza il JSON §4.1 in Telemetry
 * (Jackson) e lo inserisce in `measurements` (Db). Paho invoca i callback su un
 * thread interno: niente async esplicito (§1.3).
 *
 * QoS 0 per la telemetria (flusso continuo, la perdita la misura il PDR via seq).
 * La registrazione (community/registry) e i comandi CoAP arrivano nelle Fasi 2–3.
 */
public final class MqttIngest implements MqttCallback {

    private final MqttClient client;
    private final String telemetryTopic;
    private final Db db;
    private final ObjectMapper json = new ObjectMapper();

    public MqttIngest(String broker, String clientId, String telemetryTopic, Db db)
            throws MqttException {
        this.client = new MqttClient(broker, clientId, new MemoryPersistence());
        this.telemetryTopic = telemetryTopic;
        this.db = db;
    }

    /** Connette al broker e sottoscrive il topic della telemetria. */
    public void start() throws MqttException {
        MqttConnectOptions opts = new MqttConnectOptions();
        opts.setCleanSession(true);
        opts.setAutomaticReconnect(true);
        client.setCallback(this);
        client.connect(opts);
        client.subscribe(telemetryTopic, 0);
        System.out.println("MqttIngest: connesso, sub " + telemetryTopic);
    }

    public void stop() throws MqttException {
        if (client.isConnected()) {
            client.disconnect();
        }
        client.close();
    }

    @Override
    public void messageArrived(String topic, MqttMessage message) {
        try {
            Telemetry t = json.readValue(message.getPayload(), Telemetry.class);
            db.insertMeasurement(t);
            System.out.printf("ingest %s -> node=%d seq=%d net=%.3f%n",
                    topic, t.node, t.seq, t.net);
        } catch (Exception e) {
            // Un payload malformato o un errore DB non deve abbattere l'ingest.
            System.err.println("MqttIngest: messaggio scartato (" + topic + "): " + e.getMessage());
        }
    }

    @Override
    public void connectionLost(Throwable cause) {
        System.err.println("MqttIngest: connessione persa: " + cause.getMessage());
    }

    @Override
    public void deliveryComplete(IMqttDeliveryToken token) {
        // Solo subscriber in Fase 1.6: nessuna pubblicazione da confermare.
    }
}
