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

/**
 * Ingest MQTT della telemetria (Paho client, §1.2 / Fase 1.6 del piano).
 *
 * Si sottoscrive a community/+/telemetry (→ `measurements`) e community/registry
 * (→ directory `devices`, Fase 2.6), deserializza il JSON §4.1 con Jackson e
 * delega a Db. Paho invoca i callback su un thread interno: niente async (§1.3).
 *
 * QoS 0 per la telemetria (flusso continuo, la perdita la misura il PDR via seq).
 * I comandi CoAP arrivano nelle Fasi 2–3.
 */
public final class MqttIngest implements MqttCallback {

    private final MqttClient client;
    private final String telemetryTopic;
    private final String registryTopic;
    private final Db db;
    private final ObjectMapper json = new ObjectMapper();
    private MetricsCollector metrics;   // Fase 4: PDR/#msg + guardia inconsistenza (nullable)

    /** Collega il collettore di metriche (Fase 4). */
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

    /** Connette al broker e sottoscrive telemetria + registrazione. */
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

    /**
     * Pubblica l'istruzione di matching su community/&lt;node&gt;/status (Fase 3.3):
     * dice al nodo richiedente da chi prendere energia e quanto. Il nodo, alla
     * ricezione, esegue GET /surplus + POST /allocate verso `getFrom` (resta client
     * CoAP). QoS 0: il client MQTT di Contiki-NG NON gestisce i PUBLISH in ingresso
     * con QoS>0 (mqtt.c: "incoming PUBLISH with QoS > 0, not supported") → il parser
     * si disallinea sul packet-id e il nodo scarta il comando. L'affidabilità è a
     * livello applicativo: la cloud ripubblica lo status a ogni control loop + watchdog.
     */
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

    /**
     * Pubblica il nuovo slot di telemetria su community/slot: broadcast cloud→nodi
     * (Fase 4, scenario congestione). Tutti i nodi cambiano insieme il data rate
     * → traffico sincronizzato. QoS 0: il client del nodo non gestisce i PUBLISH in
     * ingresso a QoS>0 (vedi publishStatus); il retain garantisce la riconsegna.
     */
    public void publishSlot(int slotMs) throws MqttException {
        String topic = "community/slot";
        String payload = String.format(Locale.US, "{\"slot_ms\":%d}", slotMs);
        // retain=true: il broker conserva l'ultimo slot e lo riconsegna a ogni nodo
        // che (ri)sottoscrive dopo una disconnessione → niente nodi rimasti a un rate
        // vecchio dopo le tempeste di riconnessione del watchdog.
        client.publish(topic, payload.getBytes(StandardCharsets.UTF_8), 0, true);
        System.out.printf("slot -> %s %s%n", topic, payload);
    }

    /**
     * Pubblica il flag di filtering a bordo su community/filter: broadcast cloud→nodi
     * (Fase 4, adattivo #2). on=true → i nodi filtrano la telemetria (send-on-delta +
     * payload compatto); on=false → telemetria piena. QoS 0: il client del nodo non
     * gestisce i PUBLISH in ingresso a QoS>0 (vedi publishStatus); il retain garantisce
     * la riconsegna ai nodi che si ri-sottoscrivono dopo una disconnessione.
     */
    public void publishFilter(boolean on) throws MqttException {
        String topic = "community/filter";
        String payload = String.format(Locale.US, "{\"on\":%d}", on ? 1 : 0);
        client.publish(topic, payload.getBytes(StandardCharsets.UTF_8), 0, true);   // retain (vedi publishSlot)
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
            // Fase 4: PDR/#msg + scarto dei dati inconsistenti (duplicati / fuori
            // ordine, non reboot). record() ritorna false → non persistere.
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
