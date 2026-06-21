# Runbook Cooja — tutti i comandi per testare end-to-end

**Una sola sequenza** per portare su l'intero stack in Cooja e provare ogni feature (Fasi 1→3),
copia-incolla per terminale. È il "punto unico" per la **demo d'esame** e per i test runtime;
le spiegazioni di dettaglio (e i troubleshooting estesi) restano nelle guide per-fase, linkate
in fondo. **Non** ripeto qui la prosa: qui ci sono i comandi e gli "atteso".

> Convenzioni: `<repo>` = radice del progetto; `<contiki>` = `~/contiki-ng` (adatta ai tuoi path).
> macOS/zsh: gli URL CoAP vanno **tra apici** (`[...]` è un glob). Su Linux le `utun` diventano `tun`.

---

## ⚠️ Gotcha #1 — collisione prefisso `fd00::/64` (leggi PRIMA)

Se la **LAN dell'host** usa già `fd00::/64` (router Thread/Matter, ecc.), i pacchetti verso i nodi
escono su `en0` invece che nel tunnel → **tutti i nodi irraggiungibili da host**. Due fix:

```bash
# A) host-route /128 sulla unit del tunnel (per ogni nodo che interroghi da host)
sudo route add -inet6 fd00::201:1:1:1 -interface utun11
# B) permanente: usa il prefisso fd11::/64 ovunque (tunslip6, config.yaml coap.*),
#    vedi docs/guida_test_2.7_observe.md
```

La negoziazione **nodo↔nodo** è interna alla mesh e non dipende da questa route (serve solo per i
test manuali *da host*: `coap-client`, `ping6`).

---

## 0. Prerequisiti

- Contiki-NG + Cooja installati (`<contiki>/tools/cooja`), toolchain per `TARGET=cooja`.
- Mosquitto, MySQL 8, Docker (per Grafana), JDK 17 + Maven, libcoap (`coap-client`).
- `firmware/prosumer/node_data.h` e `firmware/prosumer/model.h` sono **committati**; per
  rigenerarli vedi `data/prepare.py` e `docs/guida_test_2.3_3.5_3.6.md` (§3.6).

---

## 1. Build (una volta, dopo ogni modifica al codice)

```bash
# Firmware nodo (mote nativo cooja)
cd <repo>/firmware/prosumer
make TARGET=cooja clean && make TARGET=cooja prosumer.cooja      # → build/cooja/prosumer.cooja

# Border router stock
cd <contiki>/examples/rpl-border-router
make TARGET=cooja border-router.cooja

# Cloud App Java (ingest + CoAP /registry + control loop + CLI)
cd <repo>/cloud
mvn -q package                                                   # → target/cloud-0.1.0.jar (9/9 test)
```

---

## 2. Bring-up dell'ambiente (un terminale per blocco, in quest'ordine)

### T1 — MySQL: DB, utente, schema (una volta)
```bash
cd <repo>
mysql -u root -p -e "CREATE DATABASE IF NOT EXISTS comunita; \
  CREATE USER IF NOT EXISTS 'comunita'@'localhost' IDENTIFIED BY 'comunita'; \
  GRANT ALL ON comunita.* TO 'comunita'@'localhost'; FLUSH PRIVILEGES;"
mysql -u comunita -pcomunita comunita < db/schema.sql
```

### T2 — Broker Mosquitto (listener IPv6 esplicito, NON local-only)
```bash
printf 'listener 1883 ::\nallow_anonymous true\n' > /tmp/mosq-iot.conf
mosquitto -v -c /tmp/mosq-iot.conf
```

### T3 — Cooja + simulazione + Serial Socket
```bash
cd <contiki>/tools/cooja && ./gradlew run
```
Poi nella GUI: **File → Open simulation** → `<repo>/firmware/prosumer/community-2nodes.csc`
(2 prosumer id 1,2 = nodi logici 1,2 + border router id 3). Il **Serial Socket (SERVER)** sul BR
(porta **60001**) è già salvato nel `.csc` e si riapre da solo → **Start**.
*Per più nodi:* `Tools → ...` o ricrea la sim in GUI (vedi guida 1.4 §1 / 2.7 §2).

### T4 — Tunnel SLIP host↔mesh
```bash
cd <contiki>/examples/rpl-border-router    # (o dove hai tunslip6)
sudo ./tunslip6 -a 127.0.0.1 -p 60001 -t utun11 fd00::1/64
```

### T5 — Sanity gate (i nodi sono raggiungibili?)
```bash
ping6 -c3 fd00::201:1:1:1     # nodo logico 1 (l'indirizzo reale lo stampa il BR nei log "Server IPv6 addresses")
```
Se fallisce per **tutti** i nodi → è la collisione prefisso (Gotcha #1).

### T6 — Cloud App (tienila in esecuzione; è anche la CLI)
```bash
cd <repo>/cloud && java -jar target/cloud-0.1.0.jar
# atteso: "MqttIngest: connesso, sub community/+/telemetry"
#         "CoAP server: /registry su [fd00::1]:5683"
#         "... control loop (FAIRNESS, 5s) + CLI attivi"
```

### T7 — (opzionale) Grafana
```bash
cd <repo>/grafana && docker compose up -d        # → http://localhost:3000  (admin/admin)
```
Datasource MySQL su `host.docker.internal:3306`, **Session timezone = UTC** (vedi guida 1.7).

---

## 3. Smoke test per feature (con i nodi `CONNECTED`)

Usa un terminale extra per `mosquitto_sub`/`coap-client`. Indirizzi nodo: `fd00::20N:N:N:N`
(nodo logico N), topic `community/N/...`.

### 1.4 / 1.6 — Telemetria MQTT → MySQL
```bash
mosquitto_sub -h ::1 -t 'community/+/telemetry' -v
# atteso: {"node":1,...,"net":..,"cls":"surplus|neutro|deficit","seq":N}  con seq crescente per nodo
mysql -u comunita -pcomunita comunita -e \
  "SELECT node,ts,net_load,seq FROM measurements ORDER BY node,seq DESC LIMIT 8;"
# atteso: una riga per telemetria (net_load=net, ts=NOW() lato DB)
```

### 2.4 / 2.5 / 2.6 — Registrazione dinamica (MQTT + CoAP) → `devices`
```bash
mosquitto_sub -h ::1 -t 'community/registry' -v       # registrazione MQTT al boot
# nel log della CLOUD: "registry CoAP <- node=1 type=prosumer addr=fd00::201:1:1:1"  (impara l'IPv6 reale)
mysql -u comunita -pcomunita comunita -e "SELECT id,type,protocol,resource FROM devices;"
# atteso: una riga per nodo, protocol=both (upsert idempotente MQTT+CoAP)
```

### 2.1 / 2.2 — CoAP server sul nodo + LED
```bash
coap-client -m get -L 17 'coap://[fd00::201:1:1:1]/surplus'     # gen-cons ("S.mmm" kWh)
coap-client -m get -L 17 'coap://[fd00::201:1:1:1]/soc'
coap-client -m put -L 17 -e 'source=community' 'coap://[fd00::201:1:1:1]/source'   # → LED VERDE
# atteso nel mote: "CoAP /source: sorgente=community -> LED"; LED del mote cambia in Cooja
```

### 2.7 — `/surplus` Observable (push)
```bash
coap-client -m get -L 17 -s 120 'coap://[fd00::201:1:1:1]/surplus'
# atteso: 2.05 iniziale + notifiche push quando il surplus varia oltre soglia. Dettaglio: guida 2.7
```

### 2.3 — Negoziazione P2P autonoma (fallback via watchdog)
**Tieni spenta la Cloud App** (o il control loop) per isolare l'autonoma: dopo `WATCHDOG_SLOTS`
slot senza comando, un nodo in deficit negozia da solo.
```
# log seriale del nodo in deficit (net>0):
watchdog: nessun comando cloud da <N> slot -> fallback autonomo
CoAP client (fallback autonomo): deficit <N> Wh -> neighbor table RPL
CoAP client: GET coap://[fd00::...]/surplus  →  -> <x.xxx> kWh
CoAP client: POST coap://[fd00::...]/allocate  from=..&to=..&amount=..  →  -> 2.04
# sul donatore: "CoAP /allocate: from=.. to=.. amount=.. kWh"
```

### 3.8 — Flusso cloud-directed (la cloud dice CHI contattare + indirizzo reale)
**Con la Cloud App accesa** (T6). Quando il control loop abbina un deficit a un surplus:
```bash
mosquitto_sub -h ::1 -t 'community/+/status' -v
# atteso: community/1/status {"get_from":2,"get_from_addr":"fd00::202:2:2:2","amount":0.200,"source":"community"}
```
```
# log del nodo richiedente:
MQTT status: contatta fd00::202:2:2:2 per <N> Wh
CoAP client (cloud-directed): deficit <N> Wh -> contatto fd00::202:2:2:2
CoAP client: GET/POST coap://[fd00::202:2:2:2]/{surplus,allocate}  →  2.04
```
Test resilienza: **ferma la cloud** → dopo `WATCHDOG_SLOTS` il nodo torna autonomo (vedi 2.3).
Dettaglio: `docs/guida_test_2.3_3.5_3.6.md` §3.8.

### 3.5 — CLI (nel terminale T6 della Cloud App)
```text
status                       # policy corrente + net/soc dei nodi attivi
set-policy soc               # cambia l'ordinamento del matching (effetto al ciclo dopo)
set-price 0.18               # pubblica community/price (innesco scenario 1, Fase 4)
```
```bash
mosquitto_sub -h ::1 -t 'community/price' -v     # verifica set-price
```

### 3.4 — Attuatori persistiti
```bash
mysql -u comunita -pcomunita comunita -e "SELECT node,source,led,updated_at FROM actuators;"
# atteso: una riga per nodo comandato (community=GREEN / grid=RED), aggiornata a ogni ciclo
```

### 1.7 — Grafana
`http://localhost:3000` → pannello "Net-load per nodo" (una curva per nodo). La Cloud App (T6)
deve essere in esecuzione (Grafana legge da MySQL, non da MQTT).

---

## 4. Riepilogo per terminale

| # | Terminale | Comando chiave |
|---|-----------|----------------|
| — | build | `make TARGET=cooja prosumer.cooja` (+ border-router) ; `mvn -q package` |
| T1 | MySQL | `mysql ... < db/schema.sql` (una volta) |
| T2 | broker | `mosquitto -v -c /tmp/mosq-iot.conf` |
| T3 | Cooja | `./gradlew run` → apri `community-2nodes.csc` → Start |
| T4 | tunslip6 | `sudo ./tunslip6 -a 127.0.0.1 -p 60001 -t utun11 fd00::1/64` |
| T5 | sanity | `ping6 fd00::201:1:1:1` |
| T6 | cloud + CLI | `java -jar cloud/target/cloud-0.1.0.jar` |
| T7 | Grafana | `docker compose up -d` |
| + | osserva | `mosquitto_sub -h ::1 -t 'community/#' -v` ; `coap-client -m get -L 17 'coap://[...]/surplus'` |

**Ordine di avvio:** build → T1 → T2 → T3 (sim+SerialSocket) → T4 → T5 (gate) → T6 → T7.

---

## 5. Troubleshooting consolidato

| Sintomo | Causa | Fix |
|---------|-------|-----|
| `ping6`/`coap-client` falliscono per **tutti** i nodi | collisione prefisso `fd00::/64` LAN↔tun | Gotcha #1 (host-route /128 o `fd11::/64`) |
| `tunslip6: open /dev/tun: Resource busy` | unit `utun` occupata | `-t utunN` libera (`ifconfig \| grep utun`) |
| Nodo in loop `MQTT: disconnesso → riprovo` | broker local-only | Mosquitto con `-c /tmp/mosq-iot.conf` (`listener ::`) |
| `mosquitto_sub` non riceve, ma il broker logga i PUBLISH | sub sull'indirizzo sbagliato | da host usa `-h ::1`, **non** `fd00::1` |
| Cloud: `Connection refused` al broker | `localhost`→IPv4 rifiutato | `config.yaml` broker = `tcp://[::1]:1883` |
| Grafana "no data" pur con righe in `measurements` | fuso orario | datasource **Session timezone = UTC** (guida 1.7) |
| `coap-client` → `4.00 Bad Request` | libcoap aggiunge `Request-Tag` | sempre **`-L 17`** |
| `zsh: no matches found: coap://[...]` | `[...]` glob di zsh | URL **tra apici** |
| Il nodo va sempre in fallback autonomo (mai cloud-directed) | watchdog troppo aggressivo | tieni `control.loop_period_s` < `WATCHDOG_SLOTS × 2s` (default 5s < 8s ✓) |
| `status` cloud-directed con `get_from_addr` vuoto | donatore non registrato via CoAP | verifica tun up + log `registry CoAP <- ... addr=...` |

---

## 6. Guide di dettaglio (deep-dive)

- **`docs/guida_test_1.4_mqtt.md`** — telemetria MQTT 1/2 nodi + ingest → MySQL (1.4/1.6); Appendice A (perché da host `fd00::1` non funziona).
- **`docs/guida_test_1.7_grafana.md`** — datasource MySQL + pannello + gotcha fuso (1.7).
- **`docs/guida_test_2.7_observe.md`** — Observe su `/surplus`, sim a 6 nodi, limite observer (2.7).
- **`docs/guida_test_2.3_3.5_3.6.md`** — neighbor table RPL (2.3), CLI (3.5), ML a bordo (3.6), **flusso cloud-directed (3.8)**.
- **`experiments/scenario_M1/README.md`** — costruzione passo-passo della sim a 2 nodi (1.5).
