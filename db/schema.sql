CREATE TABLE IF NOT EXISTS devices (
  id            INT PRIMARY KEY,
  type          VARCHAR(32),
  protocol      VARCHAR(16),
  resource      VARCHAR(64),
  cap_kwp       FLOAT,
  registered_at DATETIME DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE IF NOT EXISTS measurements (
  id        BIGINT AUTO_INCREMENT PRIMARY KEY,
  node      INT,
  ts        DATETIME,
  gen       FLOAT,
  cons      FLOAT,
  net_load  FLOAT,
  soc       FLOAT,
  seq       INT,
  islanding TINYINT DEFAULT 0,
  INDEX (node, ts)
);

CREATE TABLE IF NOT EXISTS actuators (
  node          INT,
  source        VARCHAR(16),
  led           VARCHAR(16),
  last_cmd      VARCHAR(64),
  updated_at    DATETIME DEFAULT CURRENT_TIMESTAMP,
  PRIMARY KEY (node)
);

CREATE TABLE IF NOT EXISTS metrics (
  id          BIGINT AUTO_INCREMENT PRIMARY KEY,
  ts          DATETIME,
  scenario    VARCHAR(32),
  adaptive    BOOLEAN,
  adaptive_rate BOOLEAN,
  adaptive_coap BOOLEAN,
  latency_ms  FLOAT,
  pdr         FLOAT,
  msg_rate    FLOAT,
  self_cons   FLOAT,
  grid_import FLOAT,
  neg_tx      INT,
  neg_ok      INT,
  avg_bytes   FLOAT,
  INDEX (scenario, adaptive, ts)
);
