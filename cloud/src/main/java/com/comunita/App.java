package com.comunita;

import com.comunita.db.Db;
import com.comunita.mqtt.MqttIngest;

import java.util.concurrent.CountDownLatch;

/**
 * Entry point della Cloud App (§2, §1.2 del piano).
 *
 * Fase 1.6: avvia l'ingest MQTT (Paho) che persiste la telemetria in MySQL.
 * I componenti CoAP (RegistryResource, CommandClient), control logic e CLI
 * verranno aggiunti nelle Fasi 2–3.
 *
 * Prerequisiti runtime: Mosquitto attivo (listener su 1883) e MySQL con lo
 * schema applicato (`db/schema.sql`, task 0.4). Config in resources/config.yaml.
 */
public final class App {

    private App() {
    }

    public static void main(String[] args) throws Exception {
        Config cfg = Config.load();

        Db db = new Db(
                cfg.str("db", "jdbc_url"),
                cfg.str("db", "user"),
                cfg.str("db", "password"),
                cfg.integer("db", "pool_size"));

        MqttIngest ingest = new MqttIngest(
                cfg.str("mqtt", "broker"),
                cfg.str("mqtt", "client_id"),
                cfg.str("mqtt", "topics", "telemetry"),
                db);
        ingest.start();

        CountDownLatch shutdown = new CountDownLatch(1);
        Runtime.getRuntime().addShutdownHook(new Thread(() -> {
            try {
                ingest.stop();
            } catch (Exception ignored) {
                // best effort in chiusura
            }
            db.close();
            shutdown.countDown();
        }));

        System.out.println("Comunita P2P - Cloud App :: ingest MQTT attivo. Ctrl-C per uscire.");
        shutdown.await();
    }
}
