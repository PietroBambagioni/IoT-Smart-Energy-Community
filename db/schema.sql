-- db/schema.sql — DDL Comunità Energetica P2P (§4.4 del piano)
-- MySQL 8. Applicare con: mysql -u <user> -p < db/schema.sql
-- 4 tabelle: devices, measurements, actuators, metrics.

CREATE TABLE IF NOT EXISTS devices (
  id            INT PRIMARY KEY,
  type          VARCHAR(32),         -- prosumer / sensor / actuator
  protocol      VARCHAR(16),         -- mqtt / coap / both
  resource      VARCHAR(64),         -- topic o path CoAP
  cap_kwp       FLOAT,
  registered_at DATETIME DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS measurements (
  id        BIGINT AUTO_INCREMENT PRIMARY KEY,
  node      INT,
  ts        DATETIME,                -- UTC, ora di arrivo lato cloud (UTC_TIMESTAMP()); UTC per Grafana
  gen       FLOAT,                   -- generazione PV (GG)
  cons      FLOAT,                   -- consumo (GC+CL)
  net_load  FLOAT,                   -- cons - gen
  soc       FLOAT,
  seq       INT,                     -- per il PDR
  INDEX (node, ts)
);

CREATE TABLE IF NOT EXISTS actuators (
  node          INT,
  source        VARCHAR(16),         -- grid / community / battery
  led           VARCHAR(16),         -- colore/stato LED corrente
  last_cmd      VARCHAR(64),
  updated_at    DATETIME DEFAULT CURRENT_TIMESTAMP,
  PRIMARY KEY (node)
);

CREATE TABLE IF NOT EXISTS metrics (
  id          BIGINT AUTO_INCREMENT PRIMARY KEY,
  ts          DATETIME,
  scenario    VARCHAR(32),           -- baseline / congestion / failure
  adaptive    BOOLEAN,               -- con/senza adattamento (= rate OR coap, compat)
  adaptive_rate BOOLEAN,             -- adattivo #1 (auto-revert data rate) attivo
  adaptive_coap BOOLEAN,             -- adattivo #2 (negoziazione CON->NON) attivo
  latency_ms  FLOAT,                 -- RTT CoAP CON medio nel campione
  pdr         FLOAT,                 -- PDR seq-based: ricevuti/(ricevuti+persi dai gap seq) = consegna reale del canale
  msg_rate    FLOAT,                 -- messaggi/sec ricevuti (cattura throttle/filter: meno messaggi)
  self_cons   FLOAT,                 -- self-consumption comunità
  grid_import FLOAT,                 -- import dalla rete
  neg_tx      INT,                   -- Fase 4: messaggi CoAP di negoziazione (finestra)
  neg_ok      INT,                   -- Fase 4: allocazioni riuscite (finestra)
  avg_bytes   FLOAT,                 -- Fase 4 (adattivo #2 filtering): byte medi/telemetria
  INDEX (scenario, adaptive, ts)
);
-- DB già creato (colonne aggiunte dopo): applicare una volta
--   ALTER TABLE metrics ADD COLUMN neg_tx INT, ADD COLUMN neg_ok INT;
--   ALTER TABLE metrics ADD COLUMN adaptive_rate BOOLEAN, ADD COLUMN adaptive_coap BOOLEAN;
--   ALTER TABLE metrics ADD COLUMN avg_bytes FLOAT;
-- (pdr ora = seq-based; la colonna pdr_seq introdotta e poi rimossa: DROP se presente)
--   ALTER TABLE metrics DROP COLUMN pdr_seq;
