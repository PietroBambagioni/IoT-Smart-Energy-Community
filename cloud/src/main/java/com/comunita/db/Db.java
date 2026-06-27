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

public final class Db implements AutoCloseable {

    private static final String INSERT_MEASUREMENT =
            "INSERT INTO measurements (node, ts, gen, cons, net_load, soc, seq, islanding) "
            + "VALUES (?, UTC_TIMESTAMP(), ?, ?, ?, ?, ?, ?)";

    private static final String UPSERT_DEVICE =
            "INSERT INTO devices (id, type, protocol, resource, cap_kwp) "
            + "VALUES (?, ?, ?, ?, ?) "
            + "ON DUPLICATE KEY UPDATE type=VALUES(type), protocol=VALUES(protocol), "
            + "resource=VALUES(resource), cap_kwp=VALUES(cap_kwp)";

    private static final String UPSERT_ACTUATOR =
            "INSERT INTO actuators (node, source, led, last_cmd, updated_at) "
            + "VALUES (?, ?, ?, ?, UTC_TIMESTAMP()) "
            + "ON DUPLICATE KEY UPDATE source=VALUES(source), led=VALUES(led), "
            + "last_cmd=VALUES(last_cmd), updated_at=VALUES(updated_at)";

    private static final String LATEST_STATES =
            "SELECT m.node, m.net_load, m.soc FROM measurements m "
            + "JOIN (SELECT node, MAX(ts) AS mx FROM measurements GROUP BY node) g "
            + "ON m.node = g.node AND m.ts = g.mx "
            + "WHERE m.ts >= UTC_TIMESTAMP() - INTERVAL ? SECOND";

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
