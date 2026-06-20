# Guida test 1.7 — Pannello Grafana "Net-load per nodo" (+ 0.5 datasource MySQL)

Sanity check di **M1**: la telemetria persistita in `measurements` (Fase 1.6) deve
essere visibile come curva in Grafana, **una serie per nodo**. Datasource e dashboard
si creano **a mano nella UI**, poi la dashboard si **esporta** in `grafana/dashboard.json`
(artefatto di consegna §2).

> **Capire la catena prima di tutto.** Grafana legge da **MySQL**, NON da MQTT. Il flusso è:
> `mote → MQTT → Cloud App (MqttIngest) → MySQL.measurements → Grafana`.
> Se la **Cloud App Java non gira**, Mosquitto riceve ma nessuno scrive in `measurements`
> e Grafana resta vuota. È l'errore più comune.

## 0. Prerequisito — pipeline dati attiva

Devono girare, in quest'ordine:

1. Simulazione Cooja (mote prosumer + border router) — vedi `guida_test_1.4_mqtt.md`.
2. `tunslip6` (tunnel `fd00::/64`).
3. Mosquitto (`mosquitto -v -c /tmp/mosq-iot.conf`).
4. **Cloud App** — `cd cloud && java -jar target/cloud-0.1.0.jar` (tienila aperta).

Verifica veloce che i dati arrivino in DB:

```bash
mysql -u comunita -pcomunita -h 127.0.0.1 comunita \
  -e "SELECT COUNT(*) tot, MAX(ts) ultimo_utc FROM measurements;"
```

`ultimo_utc` deve avanzare (è in **UTC**: ~2 h indietro rispetto all'orologio CEST — è corretto, vedi §5).

## 1. Avvio Grafana

```bash
cd grafana
docker compose up -d        # → http://localhost:3000   (login admin / admin)
```

Il volume `grafana-data` conserva datasource e dashboard fra i riavvii.
Stop: `docker compose down` (i dati restano; `down -v` per azzerare tutto).

## 2. Aggiungere il datasource MySQL (UI)

**Connections → Data sources → Add data source → MySQL**, poi:

| Campo | Valore |
| --- | --- |
| Host | `host.docker.internal:3306` |
| Database | `comunita` |
| User | `comunita` |
| Password | `comunita` |
| **Session timezone** | **`UTC`** ← obbligatorio (vedi §5) |

**Save & test** deve dare verde. `host.docker.internal` perché Grafana è nel
container e MySQL sull'host (`localhost` qui sarebbe il container stesso).

## 3. Creare il pannello (UI)

**Dashboards → New → New dashboard → Add visualization** → scegli il datasource
MySQL → tipo **Time series**. Editor in modalità **Code**, incolla:

```sql
SELECT ts AS time, CONCAT('node ', node) AS metric, net_load AS value
FROM measurements
WHERE $__timeFilter(ts)
ORDER BY ts
```

Poi imposta:

- **Format = `Time series`** (in fondo all'editor query) → `metric` (`node 1`, `node 2`)
  diventa il nome di ogni serie. Con *Table* avresti una sola serie "value".
- **Graph styles → Connect null values = `Always`** → i due nodi pubblicano a secondi
  **sfalsati**, quindi nell'asse unito di Grafana, dove un nodo ha un punto l'altro è
  `null`: senza questo, le linee si **spezzano** (effetto "frammentato").
- Unit del pannello su **kWh** (Standard options → Unit → *energy/kWh*).
- Titolo "Net-load per nodo", range **Last 15 minutes**, refresh 5s.

I dati sono "recenti" (`ts = UTC_TIMESTAMP()`), quindi tieni il range su *now-…*.

> **Picchi ampi (-1…+2.75 kWh) sono normali**: la sim riproduce i dati reali Ausgrid
> accelerati (1 slot semiorario ≈ 2 s), quindi una giornata intera scorre in pochi
> minuti → forti oscillazioni. È il dato vero, non rumore.

## 4. Esportare in `grafana/dashboard.json` (consegna)

Apri la dashboard → menu **Share / Export → Export → Save to file** (attiva
**"Export for sharing externally"** così il datasource diventa un input
parametrico). Salva come `grafana/dashboard.json` (artefatto §2; ri-esporta e
ricommitta se cambi il pannello).

## 5. Gotcha fuso orario (il più insidioso) — sintomo "no data"

**Sintomo:** con *Last 15 min* il pannello dice **No data**, ma allargando il range
(o zoomando indietro ~2 h) i dati ci sono.

**Causa:** `measurements.ts` è un `DATETIME` **senza fuso**. La Cloud App lo scrive in
**UTC** (`Db.java`: `UTC_TIMESTAMP()`). Se non dici a Grafana che la sessione è UTC,
Grafana legge quel `DATETIME` come **ora locale CEST** e piazza i punti ~2 h fuori
dalla finestra corrente → "no data".

**Fix (già nel §2):** datasource → **Session timezone = `UTC`**. Così sia il filtro
`$__timeFilter` sia la lettura della colonna usano UTC e combaciano con `ts`. Grafana
mostra poi l'ora locale col fuso del browser.

Diagnosi al volo (confronto locale vs UTC):

```bash
# in CEST trova righe, in UTC no → è proprio lo sfasamento
mysql -u comunita -pcomunita -h 127.0.0.1 comunita \
  -e "SELECT COUNT(*) FROM measurements WHERE ts >= UTC_TIMESTAMP() - INTERVAL 30 MINUTE;"
```

## 6. Gotcha connessione container → MySQL host (macOS)

Perché *Save & test* del datasource passi servono due condizioni lato MySQL:

1. **bind-address** raggiungibile da Docker. Se MySQL ascolta solo su `127.0.0.1`, il
   container non lo raggiunge → in `my.cnf` `bind-address = 0.0.0.0`, poi
   `brew services restart mysql`.
2. **host del grant**: la connessione arriva dall'IP del bridge Docker, non da
   `127.0.0.1`. Se Grafana dà *access denied*, crea il grant da `%`:

   ```sql
   CREATE USER IF NOT EXISTS 'comunita'@'%' IDENTIFIED BY 'comunita';
   GRANT SELECT ON comunita.* TO 'comunita'@'%';
   FLUSH PRIVILEGES;
   ```

   (Per la sola dashboard basta `SELECT`; l'ingest cloud usa la connessione `localhost`.)
