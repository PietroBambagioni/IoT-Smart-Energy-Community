package com.comunita;

import com.comunita.coap.RegistryResource;
import com.comunita.db.Db;
import com.comunita.mqtt.MqttIngest;

import org.eclipse.californium.core.CoapServer;
import org.eclipse.californium.core.network.CoapEndpoint;
import org.eclipse.californium.elements.config.Configuration;

import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.util.concurrent.CountDownLatch;

/**
 * Entry point della Cloud App (§2, §1.2 del piano).
 *
 * Fase 1.6: ingest MQTT (Paho) → telemetria in MySQL.
 * Fase 2.6: registrazione dinamica su entrambi i canali → directory `devices`:
 *   - MqttIngest sottoscrive anche community/registry;
 *   - CoapServer Californium espone /registry (RegistryResource) legato
 *     all'indirizzo IPv6 lato tun (config coap.bind_address), raggiungibile dai nodi.
 * Control logic e CLI arrivano in Fase 3.
 *
 * Prerequisiti runtime: Mosquitto attivo (listener su 1883), MySQL con lo schema
 * applicato (`db/schema.sql`, task 0.4) e il tunnel tunslip6 up (per il CoAP dai
 * nodi). Config in resources/config.yaml.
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
                cfg.str("mqtt", "topics", "registry"),
                db);
        ingest.start();

        CoapServer coap = startCoapServer(
                cfg.str("coap", "bind_address"),
                cfg.integer("coap", "port"),
                db);

        CountDownLatch shutdown = new CountDownLatch(1);
        Runtime.getRuntime().addShutdownHook(new Thread(() -> {
            try {
                ingest.stop();
            } catch (Exception ignored) {
                // best effort in chiusura
            }
            coap.destroy();
            db.close();
            shutdown.countDown();
        }));

        System.out.println("Comunita P2P - Cloud App :: ingest MQTT + CoAP /registry attivi. Ctrl-C per uscire.");
        shutdown.await();
    }

    /* CoapServer Californium legato all'indirizzo IPv6 lato tun (§1.3): solo così
     * i nodi raggiungono /registry. Endpoint esplicito sull'address configurato
     * invece del bind di default su tutte le interfacce. */
    private static CoapServer startCoapServer(String bindAddr, int port, Db db)
            throws Exception {
        Configuration coapCfg = Configuration.getStandard();
        CoapEndpoint endpoint = new CoapEndpoint.Builder()
                .setInetSocketAddress(
                        new InetSocketAddress(InetAddress.getByName(bindAddr), port))
                .setConfiguration(coapCfg)
                .build();

        CoapServer server = new CoapServer(coapCfg);
        server.addEndpoint(endpoint);
        server.add(new RegistryResource(db));
        server.start();
        System.out.printf("CoAP server: /registry su [%s]:%d%n", bindAddr, port);
        return server;
    }
}
