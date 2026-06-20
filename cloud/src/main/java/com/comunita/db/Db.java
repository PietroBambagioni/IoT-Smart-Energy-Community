package com.comunita.db;

import com.comunita.model.Device;
import com.comunita.model.Telemetry;
import com.zaxxer.hikari.HikariConfig;
import com.zaxxer.hikari.HikariDataSource;

import java.sql.Connection;
import java.sql.PreparedStatement;
import java.sql.SQLException;

/**
 * Accesso a MySQL via JDBC + pool HikariCP (§4.4, stack §1.3).
 *
 * Fase 1.6: insert telemetria in `measurements`. Fase 2.6: upsert directory
 * `devices`. Le altre tabelle (actuators, metrics) arrivano nelle Fasi 3–4.
 */
public final class Db implements AutoCloseable {

    /*
     * measurements.ts = UTC_TIMESTAMP() del server DB (orologio unico lato cloud,
     * in UTC): la telemetria porta un `ts` di sim-time, ma lo schema ha una sola
     * colonna DATETIME e per il pannello Grafana (1.7) serve il tempo reale di
     * arrivo. Si salva in UTC perché Grafana filtra i range in UTC: con NOW()
     * (ora locale CEST) le righe risultavano 2 h nel futuro → "no data". Grafana
     * mostra poi l'ora locale col fuso del browser. net_load = `net` del nodo
     * (= cons - gen, già calcolato a bordo).
     */
    private static final String INSERT_MEASUREMENT =
            "INSERT INTO measurements (node, ts, gen, cons, net_load, soc, seq) "
            + "VALUES (?, UTC_TIMESTAMP(), ?, ?, ?, ?, ?)";

    /*
     * Registrazione dinamica idempotente (§4.1): la stessa riga arriva da MQTT
     * (2.4) e da CoAP (2.5), quindi upsert su id (PK) → i due canali aggiornano
     * la stessa entry senza duplicare. `protocol`/`resource` fondono le liste
     * proto/res del payload (vedi mapDevice).
     */
    private static final String UPSERT_DEVICE =
            "INSERT INTO devices (id, type, protocol, resource, cap_kwp) "
            + "VALUES (?, ?, ?, ?, ?) "
            + "ON DUPLICATE KEY UPDATE type=VALUES(type), protocol=VALUES(protocol), "
            + "resource=VALUES(resource), cap_kwp=VALUES(cap_kwp)";

    private final HikariDataSource ds;

    public Db(String jdbcUrl, String user, String password, int poolSize) {
        HikariConfig cfg = new HikariConfig();
        cfg.setJdbcUrl(jdbcUrl);
        cfg.setUsername(user);
        cfg.setPassword(password);
        cfg.setMaximumPoolSize(poolSize);
        cfg.setPoolName("comunita-pool");
        this.ds = new HikariDataSource(cfg);
    }

    public void insertMeasurement(Telemetry t) throws SQLException {
        try (Connection c = ds.getConnection();
             PreparedStatement ps = c.prepareStatement(INSERT_MEASUREMENT)) {
            ps.setInt(1, t.node);
            ps.setFloat(2, t.gen);
            ps.setFloat(3, t.cons);
            ps.setFloat(4, t.net);
            ps.setFloat(5, t.soc);
            ps.setInt(6, t.seq);
            ps.executeUpdate();
        }
    }

    /** Upsert idempotente di un nodo nella directory `devices` (§4.1, Fase 2.6). */
    public void upsertDevice(Device d) throws SQLException {
        try (Connection c = ds.getConnection();
             PreparedStatement ps = c.prepareStatement(UPSERT_DEVICE)) {
            ps.setInt(1, d.node);
            ps.setString(2, d.type);
            ps.setString(3, mapProtocol(d));
            ps.setString(4, d.res == null ? null : String.join(",", d.res));
            ps.setFloat(5, d.cap_kwp);
            ps.executeUpdate();
        }
    }

    /* proto[] → colonna singola: entrambi=both, altrimenti l'unico dichiarato. */
    private static String mapProtocol(Device d) {
        boolean mqtt = d.proto != null && d.proto.contains("mqtt");
        boolean coap = d.proto != null && d.proto.contains("coap");
        if (mqtt && coap) {
            return "both";
        }
        return coap ? "coap" : "mqtt";
    }

    @Override
    public void close() {
        ds.close();
    }
}
