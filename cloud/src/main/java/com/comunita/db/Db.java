package com.comunita.db;

import com.comunita.model.Device;
import com.comunita.model.NodeState;
import com.comunita.model.Telemetry;
import com.zaxxer.hikari.HikariConfig;
import com.zaxxer.hikari.HikariDataSource;

import java.sql.Connection;
import java.sql.PreparedStatement;
import java.sql.ResultSet;
import java.sql.SQLException;
import java.util.ArrayList;
import java.util.List;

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
            "INSERT INTO measurements (node, ts, gen, cons, net_load, soc, seq, islanding) "
            + "VALUES (?, UTC_TIMESTAMP(), ?, ?, ?, ?, ?, ?)";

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

    /*
     * Stato attuatore per nodo (§4.4, Fase 3.4): upsert su node (PK), una riga
     * per nodo che riflette la sorgente/LED decisa dall'ultimo ciclo di control
     * logic. updated_at in UTC, coerente con measurements (per Grafana).
     */
    private static final String UPSERT_ACTUATOR =
            "INSERT INTO actuators (node, source, led, last_cmd, updated_at) "
            + "VALUES (?, ?, ?, ?, UTC_TIMESTAMP()) "
            + "ON DUPLICATE KEY UPDATE source=VALUES(source), led=VALUES(led), "
            + "last_cmd=VALUES(last_cmd), updated_at=VALUES(updated_at)";

    /*
     * Ultimo stato di ogni nodo con telemetria "fresca" (Fase 3.7): l'ultima riga
     * per nodo (MAX(ts)) entro la finestra di stale → i nodi spenti/persi escono
     * dal matching. net_load/soc alimentano NodeState.
     */
    private static final String LATEST_STATES =
            "SELECT m.node, m.net_load, m.soc FROM measurements m "
            + "JOIN (SELECT node, MAX(ts) AS mx FROM measurements GROUP BY node) g "
            + "ON m.node = g.node AND m.ts = g.mx "
            + "WHERE m.ts >= UTC_TIMESTAMP() - INTERVAL ? SECOND";

    /*
     * Campione di metriche dello stress test (§4.4, Fase 4): una riga per finestra
     * di campionamento, etichettata con scenario + adaptive per le due serie in
     * Grafana (con/senza adattamento). ts in UTC come measurements.
     */
    private static final String INSERT_METRIC =
            "INSERT INTO metrics (ts, scenario, adaptive, adaptive_rate, adaptive_coap, "
            + "latency_ms, pdr, msg_rate, self_cons, grid_import, neg_tx, neg_ok, avg_bytes) "
            + "VALUES (UTC_TIMESTAMP(), ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)";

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
            ps.setInt(7, t.ovr);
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

    /** Upsert dello stato attuatore di un nodo (sorgente/LED, Fase 3.4). */
    public void upsertActuator(int node, String source, String led, String lastCmd)
            throws SQLException {
        try (Connection c = ds.getConnection();
             PreparedStatement ps = c.prepareStatement(UPSERT_ACTUATOR)) {
            ps.setInt(1, node);
            ps.setString(2, source);
            ps.setString(3, led);
            ps.setString(4, lastCmd);
            ps.executeUpdate();
        }
    }

    /** Inserisce un campione di metriche dello stress test (Fase 4). */
    public void insertMetric(String scenario, boolean adaptive, boolean adaptiveRate,
                             boolean adaptiveCoap, double latencyMs,
                             double pdr, double msgRate, double selfCons, double gridImport,
                             int negTx, int negOk, double avgBytes)
            throws SQLException {
        try (Connection c = ds.getConnection();
             PreparedStatement ps = c.prepareStatement(INSERT_METRIC)) {
            ps.setString(1, scenario);
            ps.setBoolean(2, adaptive);
            ps.setBoolean(3, adaptiveRate);
            ps.setBoolean(4, adaptiveCoap);
            ps.setDouble(5, latencyMs);
            // PDR NaN = nessun traffico nella finestra: salva NULL (Grafana disegna
            // un gap) invece di un valore fittizio, così la linea non resta al 100%.
            if (Double.isNaN(pdr)) {
                ps.setNull(6, java.sql.Types.FLOAT);
            } else {
                ps.setDouble(6, pdr);
            }
            ps.setDouble(7, msgRate);
            ps.setDouble(8, selfCons);
            ps.setDouble(9, gridImport);
            ps.setInt(10, negTx);
            ps.setInt(11, negOk);
            if (Double.isNaN(avgBytes)) {
                ps.setNull(12, java.sql.Types.FLOAT);
            } else {
                ps.setDouble(12, avgBytes);
            }
            ps.executeUpdate();
        }
    }

    /** Stato dei nodi attivi (telemetria entro `staleSeconds`) per il ciclo (3.7). */
    public List<NodeState> latestStates(int staleSeconds) throws SQLException {
        List<NodeState> out = new ArrayList<>();
        try (Connection c = ds.getConnection();
             PreparedStatement ps = c.prepareStatement(LATEST_STATES)) {
            ps.setInt(1, staleSeconds);
            try (ResultSet rs = ps.executeQuery()) {
                while (rs.next()) {
                    out.add(new NodeState(rs.getInt("node"),
                            rs.getDouble("net_load"), rs.getDouble("soc")));
                }
            }
        }
        return out;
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
