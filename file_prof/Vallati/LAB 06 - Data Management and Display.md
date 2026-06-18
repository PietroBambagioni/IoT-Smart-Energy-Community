# LAB 06 — Data Management and Display

---

## Part 1 — InfluxDB

### Installation

#### Ubuntu / Debian

```bash
curl https://repos.influxdata.com/influxdata-archive.key | gpg --dearmor | sudo tee /usr/share/keyrings/influxdb-archive-keyring.gpg > /dev/null

echo "deb [signed-by=/usr/share/keyrings/influxdb-archive-keyring.gpg] \
  https://repos.influxdata.com/debian stable main" \
  | sudo tee /etc/apt/sources.list.d/influxdb.list

sudo apt update && sudo apt install influxdb2

sudo systemctl start influxdb
sudo systemctl enable influxdb
```

#### macOS

```bash
brew update
brew install influxdb@2
brew services start influxdb@2
```

#### Docker

```bash
docker run -d \
  --name influxdb \
  -p 8086:8086 \
  -v influxdb-data:/var/lib/influxdb2 \
  influxdb:2
```

---

### Initial Setup

1. Open `http://localhost:8086`
2. Fill in username, password, organization name (e.g. `myorg`), bucket name (e.g. `sensors`) and retention period
3. Copy the operator token shown at the end — it is displayed only once
4. Tokens can be managed later under **Load Data → API Tokens**

---

### Generate Random Data

`code/app/telemetry/data_generator.sh`

```bash
#!/bin/bash
TOKEN="your-operator-token-here"
ORG="myorg"   BUCKET="sensors"   URL="http://localhost:8086"

while true; do
    device_id=$((1 + RANDOM % 10))
    value=$RANDOM

    curl -s -X POST \
      "$URL/api/v2/write?org=$ORG&bucket=$BUCKET&precision=s" \
      -H "Authorization: Token $TOKEN" \
      -H "Content-Type: text/plain" \
      --data-raw "sensors,device_id=${device_id} value=${value}"

    sleep 6
done
```

Run it:

```bash
chmod +x data_generator.sh
./data_generator.sh
```

---

### Query Data — Flux

Basic query:

```flux
from(bucket: "sensors")
  |> range(start: -1h)
  |> filter(fn: (r) => r._measurement == "sensors")
  |> filter(fn: (r) => r.device_id == "3")
```

With aggregation (mean over 5-minute windows):

```flux
from(bucket: "sensors")
  |> range(start: -1h)
  |> filter(fn: (r) => r._measurement == "sensors")
  |> aggregateWindow(every: 5m, fn: mean, createEmpty: false)
  |> yield(name: "mean")
```

---

### Query Data — Python

```bash
pip install influxdb-client
```

`code/app/telemetry/read_data.py`

```python
from influxdb_client import InfluxDBClient

client = InfluxDBClient(url="http://localhost:8086",
                        token="your-token", org="myorg")
query_api = client.query_api()

flux_query = """
  from(bucket: "sensors")
    |> range(start: -10m)
    |> filter(fn: (r) => r._measurement == "sensors")
    |> aggregateWindow(every: 1m, fn: mean, createEmpty: false)
"""

tables = query_api.query(flux_query)
for table in tables:
    for record in table.records:
        print(record.values.get("device_id"),
              record.get_time(), record.get_value())

client.close()
```

---

### Create a Dashboard (InfluxDB UI)

1. **Dashboards → Create Dashboard → New Dashboard**
2. Click **Add Cell**
3. Use the Query Builder or paste a Flux query
4. Choose a visualization type (Graph, Gauge, Table, …)
5. Set the cell title and click the checkmark to save
6. Set the auto-refresh interval and time range from the toolbar

---

## Part 2 — Grafana

### Installation

#### Ubuntu / Debian

```bash
sudo apt-get install -y apt-transport-https software-properties-common wget

sudo mkdir -p /etc/apt/keyrings/
wget -q -O - https://apt.grafana.com/gpg.key \
  | gpg --dearmor \
  | sudo tee /etc/apt/keyrings/grafana.gpg > /dev/null

echo "deb [signed-by=/etc/apt/keyrings/grafana.gpg] \
  https://apt.grafana.com stable main" \
  | sudo tee /etc/apt/sources.list.d/grafana.list

sudo apt-get update && sudo apt-get install grafana

sudo systemctl start grafana-server
sudo systemctl enable grafana-server
```

#### macOS

```bash
brew update
brew install grafana
brew services start grafana
```

#### Docker

```bash
docker run -d \
  --name grafana \
  -p 3000:3000 \
  -v grafana-data:/var/lib/grafana \
  grafana/grafana:latest
```

If InfluxDB is also running in Docker, put both on the same network:

```bash
docker network create iot-net

docker run -d --name influxdb --network iot-net \
  -p 8086:8086 -v influxdb-data:/var/lib/influxdb2 influxdb:2

docker run -d --name grafana --network iot-net \
  -p 3000:3000 -v grafana-data:/var/lib/grafana grafana/grafana:latest
```

---

### Add InfluxDB as Data Source

1. Open `http://localhost:3000` — log in with `admin` / `admin`
2. **Connections → Data sources → Add data source → InfluxDB**
3. Set **Query Language** to `Flux`
4. Fill in:

```
URL:            http://localhost:8086
                (or http://influxdb:8086 if using Docker network)
Organization:   myorg
Token:          <your operator token>
Default Bucket: sensors
```

5. Click **Save & Test**

---

### Create a Dashboard (Grafana)

1. **Dashboards → New → New Dashboard → Add visualization**
2. Select the InfluxDB data source
3. Paste a Flux query:

```flux
from(bucket: "sensors")
  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)
  |> filter(fn: (r) => r._measurement == "sensors")
  |> aggregateWindow(every: v.windowPeriod, fn: mean, createEmpty: false)
```

4. Choose a visualization type (Time series, Gauge, …)
5. Set the panel title and click **Apply**
6. Save with **Ctrl+S**

> Use `v.timeRangeStart`, `v.timeRangeStop` and `v.windowPeriod` to make
> queries respond to the Grafana time range picker and auto-refresh interval.

---

## Exercise

1. Install InfluxDB 2.x (native or Docker) and complete the initial setup.
2. Run `data_generator.sh` to start writing random sensor data.
3. Open the InfluxDB Data Explorer and verify data is arriving. Write a Flux query that computes the **average value per device** over the last 10 minutes.
4. Create a Grafana dashboard with at least two panels:
   - Raw sensor values over time (line graph)
   - Per-device averages (bar chart or gauge)
