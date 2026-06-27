package com.comunita;

import com.comunita.cli.Cli;
import com.comunita.coap.CommandClient;
import com.comunita.coap.IdAllocator;
import com.comunita.coap.NodeAddressRegistry;
import com.comunita.coap.RegistryResource;
import com.comunita.control.ControlLogic;
import com.comunita.control.ControlLoop;
import com.comunita.control.Dispatcher;
import com.comunita.control.Policy;
import com.comunita.control.RunState;
import com.comunita.db.Db;
import com.comunita.metrics.MetricsCollector;
import com.comunita.mqtt.MqttIngest;

import org.eclipse.californium.core.CoapServer;
import org.eclipse.californium.core.config.CoapConfig;
import org.eclipse.californium.core.network.CoapEndpoint;
import org.eclipse.californium.elements.config.Configuration;
import org.eclipse.californium.elements.config.UdpConfig;

import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.TimeUnit;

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

        RunState run = new RunState();
        MetricsCollector metrics = new MetricsCollector(
                db, run, ingest,
                cfg.integer("metrics", "period_s"),
                cfg.integer("metrics", "fail_timeout_s"),
                cfg.dbl("metrics", "sat_pdr"),
                cfg.integer("metrics", "sat_windows"));
        ingest.setMetrics(metrics);
        ingest.start();

        NodeAddressRegistry addresses = new NodeAddressRegistry();
        IdAllocator allocator = new IdAllocator();

        CoapServer coap = startCoapServer(
                cfg.strEnv("COAP_BIND_ADDRESS", "coap", "bind_address"),
                cfg.integer("coap", "port"),
                db, addresses, allocator);

        ControlLogic logic = new ControlLogic();
        logic.setPolicy(Policy.valueOf(cfg.str("control", "policy")));
        CommandClient commandClient = new CommandClient();
        commandClient.setMetrics(metrics);
        Dispatcher dispatcher = new Dispatcher(
                ingest, commandClient, addresses);
        ControlLoop loop = new ControlLoop(
                db, logic, dispatcher, cfg.integer("control", "stale_timeout_s"));

        int period = cfg.integer("control", "loop_period_s");
        int metricsPeriod = cfg.integer("metrics", "period_s");
        ScheduledExecutorService scheduler = Executors.newScheduledThreadPool(2);
        scheduler.scheduleAtFixedRate(loop, period, period, TimeUnit.SECONDS);

        scheduler.scheduleAtFixedRate(metrics::flush, metricsPeriod, metricsPeriod, TimeUnit.SECONDS);

        CountDownLatch shutdown = new CountDownLatch(1);
        Runtime.getRuntime().addShutdownHook(new Thread(() -> {
            scheduler.shutdownNow();
            try {
                ingest.stop();
            } catch (Exception ignored) {

            }
            coap.destroy();
            db.close();
            shutdown.countDown();
        }));

        Cli cli = new Cli(logic, ingest, db, cfg.integer("control", "stale_timeout_s"),
                addresses, commandClient, run);
        Thread cliThread = new Thread(cli::loop, "cli");
        cliThread.setDaemon(true);
        cliThread.start();

        System.out.printf("Comunita P2P - Cloud App :: ingest MQTT + CoAP /registry + control loop (%s, %ds) + CLI attivi. Ctrl-C per uscire.%n",
                logic.policy(), period);
        shutdown.await();
    }

    private static CoapServer startCoapServer(String bindAddr, int port, Db db,
                                              NodeAddressRegistry addresses,
                                              IdAllocator allocator)
            throws Exception {

        CoapConfig.register();
        UdpConfig.register();
        Configuration coapCfg = Configuration.getStandard();
        CoapEndpoint endpoint = new CoapEndpoint.Builder()
                .setInetSocketAddress(
                        new InetSocketAddress(InetAddress.getByName(bindAddr), port))
                .setConfiguration(coapCfg)
                .build();

        CoapServer server = new CoapServer(coapCfg);
        server.addEndpoint(endpoint);
        server.add(new RegistryResource(db, addresses, allocator));
        server.start();
        System.out.printf("CoAP server: /registry su [%s]:%d%n", bindAddr, port);
        return server;
    }
}
