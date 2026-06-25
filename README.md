# Comunità Energetica Peer-to-Peer (IoT 2026)

Comunità di 5 nodi *prosumer* simulati in **Cooja/Contiki-NG** (esame: 5 dongle nRF52840 + 1 border router): ogni nodo prevede a bordo
(ML) il proprio surplus/deficit, pubblica telemetria via **MQTT** e negozia scambi di energia
con i vicini via **CoAP**. Una **Cloud App Java** raccoglie i dati in **MySQL**, esegue il
matching surplus↔deficit closed-loop, espone una **CLI** e alimenta **Grafana**.

> Fonte di verità: [`Implementation_Plan_ComunitaP2P.md`](Implementation_Plan_ComunitaP2P.md)
> (architettura §1, struttura §2, contratti §4, fasi §6). I path e i contratti lì definiti sono vincolanti.
> Lo **stato di avanzamento** (✅/❌ per fase) è nella sezione dedicata del piano.

## Stato (al 2026-06-25)

- ✅ Scaffolding del repo (struttura §2) + `cloud/` Maven (ingest MQTT + control loop + CLI; `App` non più stub).
- ✅ `db/schema.sql` con le 4 tabelle.
- ✅ **Fase 1.1–1.2** — pipeline dati eseguita: `data/processed/nodes.parquet` + `firmware/prosumer/node_data.h` generati e verificati (5 nodi = Customer 157/75/24/300/3, mix ricco di PV in finestra estiva 2012-01). `prepare.py` filtra i 5 Customer **prima** del `melt` (fix memoria/OOM, picco RAM ~0.9 GB).
- ✅ **Fase 1.3** — nodo minimo `firmware/prosumer/prosumer.c` (legge `node_data.h`, calcola e logga `net`) + `Makefile`/`project-conf.h`; logica verificata su host.
- ✅ **Fase 1.4** — client MQTT sul nodo, **validato end-to-end in Cooja**: build + border router + `tunslip6` + Mosquitto → `mosquitto_sub` riceve `community/<id>/telemetry` in JSON (§4.1) con `seq` crescente. Procedura completa e troubleshooting in [`docs/guida_test_1.4_mqtt.md`](docs/guida_test_1.4_mqtt.md).
- ✅ **Fase 1.5** — simulazione Cooja a **2 nodi prosumer + border router**, **validata end-to-end**: `.csc` salvato (`firmware/prosumer/community-2nodes.csc`) → `mosquitto_sub` riceve in parallelo `community/1/telemetry` e `community/2/telemetry` con `seq` indipendenti.
- ✅ **Fase 1.6** — `MqttIngest` (Paho) **validato end-to-end**: Cloud App Java (`cloud/`) si sottoscrive a `community/+/telemetry`, deserializza il JSON (Jackson) e inserisce in `measurements` via JDBC + HikariCP. Run con Mosquitto + MySQL: 4 telemetrie (2 nodi) → 4 righe in `measurements`; payload malformato scartato senza crash. (Task 0.4 ✅: DB `comunita` + 4 tabelle.)
- ✅ **Fase 1.7** — pannello Grafana **"Net-load per nodo"** validato sul flusso reale mote→MQTT→cloud→MySQL→Grafana (due curve, una per nodo) → **milestone M1 raggiunta**. `grafana/docker-compose.yml` avvia Grafana; datasource MySQL + pannello creati nella UI (export `grafana/dashboard.json` da committare). Guida: [`docs/guida_test_1.7_grafana.md`](docs/guida_test_1.7_grafana.md). **Gotcha fuso**: `ts` salvato in **UTC** + datasource *Session timezone = UTC* (altrimenti "no data").
- ✅ **Fase 2 completa (codice + build OK)** — CoAP server/client sul nodo + registrazione dinamica su **entrambi** i protocolli + Observe:
  - **2.1–2.2** server CoAP: `/surplus`,`/soc` (GET), `/allocate` (POST,CON), `/source` (PUT,CON → **LED** grid/community/battery) in `firmware/prosumer/resources/`.
  - **2.3** client CoAP: in deficit `negotiate_process` fa `GET /surplus` dei vicini + `POST /allocate` (CON, `min(deficit,surplus)`). **Fix neighbor table RPL**: gli indirizzi dei vicini si ricavano dalla *neighbor table* IPv6/RPL (prefisso /64 locale + IID del vicino), non più dall'IID Cooja → **portabile su nRF52840**.
  - **2.4–2.5** registrazione dinamica: `community/registry` (MQTT) **+** `POST /registry` (CoAP, `register_process`) verso la cloud, stesso payload §4.1.
  - **2.6** cloud: `MqttIngest` (registry) **+** `coap/RegistryResource` (Californium `CoapServer`) → upsert idempotente in `devices` (POJO `model/Device`); `App` avvia il CoAP server su `fd00::1:5683`.
  - **2.7** ✅ **Observe `/surplus` validato a runtime** (sim 4 prosumer + BR): `EVENT_RESOURCE` push-on-delta; client `coap-client -L 17 -s` riceve le notifiche push. Guida: [`docs/guida_test_2.7_observe.md`](docs/guida_test_2.7_observe.md).
  - Residui: test runtime negoziazione 2.3 fra 2 nodi e popolamento `devices` (2.6) lato cloud.
- 🟡 **Fase 3 — anello cloud + CLI + ML a bordo** → milestone M3 quasi completa:
  - **3.1** `control/ControlLogic.match()` matching greedy multi-donatore (test JUnit) + value object `model/NodeState`,`model/Allocation`.
  - **3.2** policy commutabile `control/Policy` (`FAIRNESS`/`SOC`); `NodeState` += `soc` (test: la policy cambia l'allocazione).
  - **3.3** invio comandi: `coap/CommandClient` (`PUT /source` → LED), `MqttIngest.publishStatus` (`community/<id>/status`), `control/Dispatcher`; `ControlLogic.decideSources` (servito→community/scoperto→grid, testato).
  - **3.4** persistenza: `Db.upsertActuator` (tabella `actuators`) + `Db.latestStates` (filtro nodi stale).
  - **3.7** loop end-to-end: `control/ControlLoop` schedulato in `App` (`control.loop_period_s`) — l'anello cloud è chiuso e cablato (`mvn package` → 9/9 test, jar).
  - **3.5** ✅ CLI picocli `cli/Cli.java` (`set-policy`/`set-price`/`status`) su stdin nel processo cloud, oggetti vivi → effetto live; aggiunto `MqttIngest.publishPrice` (`community/price`).
  - **3.6** ✅ ML a bordo: `ml/train.ipynb` (Colab, albero `max_depth=4`) + `ml/export_model.py` → `model.h`; `prosumer.c` calcola le feature da `node_data.h`, mette `cls` = **output del modello** in telemetria **e usa la previsione per DECIDERE** — se prevede deficit per il prossimo slot, negozia in **anticipo** (innesco autonomo `g_pred_cls == ML_DEFICIT`, non più il dato misurato → la predizione muove davvero il comportamento). Parità Python↔C **0/262800**, feature di bordo **0 mismatch su 3360 slot**. Guida: [`docs/guida_test_2.3_3.5_3.6.md`](docs/guida_test_2.3_3.5_3.6.md).
  - **3.8** ✅ reazione del nodo a `community/<id>/status` (flusso *cloud-directed*: `RegistryResource`+`NodeAddressRegistry` imparano l'IPv6 reale → `get_from_addr` nello status → `prosumer.c` fa `parse_status` e negozia verso il donatore) + **watchdog** di fallback autonomo. Parsing validato su host. Guida: [`docs/guida_test_2.3_3.5_3.6.md`](docs/guida_test_2.3_3.5_3.6.md).
  - **3.9** ✅ **id dinamico assegnato dalla cloud** (build firmware + Java OK; runtime Cooja da spuntare): per un **firmware identico su tutti i dongle** (esame: 5 prosumer nRF52840 + BR, scalabile a qualsiasi N), l'id non è più `(node_id-1)%N_NODES` (su hardware `node_id` viene dall'EUI-64 → collisione mod N → `client_id` MQTT duplicati → flapping) ma **assegnato dalla cloud** al `POST /registry` e ritornato nella risposta. Cloud: `coap/IdAllocator` (idempotente `IID→id`), `RegistryResource` assegna+ritorna l'id, `CommandClient`/`Dispatcher` usano l'**indirizzo reale** dal `NodeAddressRegistry` per `PUT /source`. Nodo (`prosumer.c`): boot riordinato (CoAP register → id in RAM → MQTT), retry/backoff, ri-registrazione su silenzio cloud. Dettaglio: [`docs/design_id_dinamico.md`](docs/design_id_dinamico.md).
  - **Bottone** (override/islanding) ✅ e **decisione ML-driven** (negoziazione anticipata) ✅ — codice + verifica offline; runtime Cooja/dongle da spuntare.
  - **Mancano**: la **build Java** (`mvn package` su JDK 17) e i **test runtime** end-to-end in Cooja (negoziazione 2.3, LED, `actuators`, bottone, negoziazione anticipata ML-driven).
- ✅ **Batteria locale + LED giallo + bottone islanding + dataset PV-ricco** (2026-06-24): ogni nodo ha una **batteria** (`battery_dispatch`, gerarchia PV→batteria→comunità→rete; `BATT_CAP_WH=8000`, `soc` reale, `net` riportato = residuo); il **bottone** è un toggle di **islanding** (isola il nodo su PV+batteria, LED giallo / spento a batteria scarica); il **LED giallo** sul dongle si accende con `leds_single_on(LEDS_YELLOW)` (`LEDS_YELLOW` non è un colore nativo lì); il **dataset** è un mix ricco di PV in finestra estiva (`157,75,24,300,3`, `2012-01-05`). Con i dongle **accesi uno alla volta** i cicli giorno/notte si desincronizzano → tanto **verde** (P2P) e poco grid. `model.h` **ri-addestrato** sul nuovo dataset (`max_depth=4`, acc 0.855 vs baseline 0.851, parità 0/262800).
- ✅ **ML (§5)** — notebook Colab `ml/train.ipynb` + `ml/export_model.py` → `model.h` (vedi Fase 3.6). ❌ **Fasi 4–5**: 2 scenari di stress + 2 meccanismi adattivi + Grafana con/senza adattamento; report/demo/zip.

## Codice dei prof (`file_prof/`)

`file_prof/` contiene i **lab dei docenti** (Righetti: Contiki-NG/Cooja/CoAP; Vallati: MQTT/ML/CoAP/Data). **Prima di implementare ogni fase, leggi il lab corrispondente e usalo come *base*** (senza inventare soluzioni strane o complicate; codice difendibile all'esame). Es.: sui nodi si usa `printf` (non `LOG_*`) ed `etimer`, come nei lab Righetti. Scelte decise: storage **MySQL**, cloud **Java**.

## Struttura del repository

```
data/        pipeline dati offline (prepare.py) + parquet/header generati
ml/          notebook Colab (train.ipynb) + export_model.py → model.h
firmware/    nodi Cooja (prosumer/) + border router
cloud/       Cloud App Java/Maven (MQTT ingest, CoAP server/client, control logic, CLI)
db/          schema.sql (MySQL)
grafana/     docker-compose.yml (Grafana) + dashboard.json (export del pannello)
experiments/ config Cooja + risultati per i 2 scenari di stress
docs/        report + scaletta demo
file_prof/   lab dei docenti (riferimento da seguire, NON codice del progetto)
```

## Prerequisiti

- Contiki-NG + toolchain, Cooja
- Mosquitto (broker MQTT)
- JDK 17+ e Maven
- MySQL 8
- Grafana
- Python 3.10+ con `pandas`, `pyarrow`, `scikit-learn` (pipeline dati offline + training del modello/notebook)

## Avvio rapido (work in progress — vedi Fasi nel piano)

> 🧪 **Test end-to-end in Cooja**: tutti i comandi di bring-up + gli smoke test per ogni feature (Fasi 1→3), in un'unica sequenza copia-incolla, sono in **[`docs/runbook_cooja.md`](docs/runbook_cooja.md)**. Le sezioni sotto sono il quickstart per-componente; le guide per-fase (linkate in fondo al runbook) hanno il dettaglio.

### 1. Dati ✅
I 3 CSV annuali Ausgrid sono in `data/raw/`. Genera gli artefatti con:
```bash
pip install pandas pyarrow
python data/prepare.py --raw data/raw --out data/processed
# genera data/processed/nodes.parquet e firmware/prosumer/node_data.h
```
Note:
- `prepare.py` **auto-rileva l'header** dei CSV (i file reali hanno una riga di banner prima dell'header).
- I 5 nodi sono **fissati** (`--customers 157,75,24,300,3`, default — mix ricco di PV: 3 donatori + 2 richiedenti) su una **finestra estiva** (`--start 2012-01-05`, default; `--start ''` per l'inizio dell'asse comune), filtrati **prima** del `melt`. `node_data.h` è **committato** (il compagno lo ha senza rigenerarlo); `nodes.parquet` resta **gitignorato**. Entrambi si rigenerano con questo comando. *(La scelta precedente era invernale e PV-povera → grid-dominante; dettaglio in [`docs/scelta_nodi_dataset.md`](docs/scelta_nodi_dataset.md).)*
- Il melt su tutti i ~300 Customer (~39M righe) andava in **OOM**: ora il filtro pre-melt lo evita (picco RAM ~0.9 GB), con output identico.

### 1b. Modello ML a bordo ✅
La `cls` è decisa **a bordo** da `firmware/prosumer/model.h` (albero esportato con **emlearn**, lo strumento del LAB 02): il nodo prevede la classe del prossimo net-load, la pubblica in telemetria **e la usa per decidere** — previsione di deficit ⇒ negoziazione anticipata (la predizione governa un comportamento, non è solo un campo del payload). Rigeneralo da CLI oppure dal notebook Colab:
```bash
pip install pandas scikit-learn emlearn
python ml/export_model.py --csv data/processed/nodes.csv --out-h ml/model.h --also firmware/prosumer/model.h
# oppure: apri ml/train.ipynb in Colab, esegui tutto, scarica model.h in firmware/prosumer/
```
`model.h` è **committato** (il firmware builda senza rigenerarlo). Parità Python↔C verificata (**0/262800** campioni), feature di bordo 0 mismatch su 3360 slot.

### 2. Database
```bash
mysql -u <user> -p < db/schema.sql
```

### 3. Cloud App
```bash
cd cloud
mvn -q compile        # build
mvn test              # JUnit ControlLogicTest (matching/policy/sorgenti)
mvn package           # genera il jar eseguibile
java -jar target/cloud-0.1.0.jar   # ingest MQTT→MySQL + CoAP /registry + control loop + CLI — tienilo attivo (terminale interattivo) durante la sim
```
La control logic legge la **policy** e la cadenza dalla sezione `control:` di `cloud/src/main/resources/config.yaml`
(`policy: FAIRNESS|SOC|RECIPROCITY`, `loop_period_s`, `stale_timeout_s`); per i comandi CoAP (`PUT /source`) usa l'**indirizzo reale** del nodo appreso dalla registrazione (`NodeAddressRegistry`, Fase 3.9 — non più la convenzione `coap.node_prefix`, ora legacy).
Con la Cloud App in un **terminale interattivo**, la **CLI (3.5)** accetta: `set-policy <fairness|soc|reciprocity>` (live), `set-price <v>` (pubblica `community/price`), `status` (policy + stato nodi), `quit`.

### 4. Nodi Cooja
Nodo `prosumer` in `firmware/prosumer/`: legge `node_data.h`, calcola `net` (Fase 1.3) e
**pubblica la telemetria via MQTT** su `community/<id>/telemetry` in JSON (Fase 1.4, modulo `mqtt`).
Build per Cooja (richiede Contiki-NG):
```bash
cd firmware/prosumer
make TARGET=cooja      # override percorso: make TARGET=cooja CONTIKI=/path/contiki-ng
```
Border router stock `rpl-border-router` + `tunslip6` (prefisso `fd00::/64`; su macOS scegli una unit
`utun` libera, es. `-t utun11`); gate di sanity: `ping6 fd00::202:2:2:2` (l'indirizzo lo stampa il BR
nei log `Server IPv6 addresses`). Avvia Mosquitto con un listener esplicito
(`printf 'listener 1883 ::\nallow_anonymous true\n' > /tmp/mosq-iot.conf; mosquitto -v -c /tmp/mosq-iot.conf`):
il nodo si connette a `[fd00::1]:1883`, mentre dall'host verifichi con `mosquitto_sub -h ::1 -t 'community/#' -v`
(da host usa `::1`, **non** `fd00::1`).

Per la **simulazione a 2 nodi** (Fase 1.5) apri in Cooja la scena salvata
`firmware/prosumer/community-2nodes.csc` (2 prosumer id 1,2 + border router id 3; Serial Socket
SERVER porta 60001 già configurato): `mosquitto_sub` riceve in parallelo `community/1` e `community/2`.
Guida completa e troubleshooting: [`docs/guida_test_1.4_mqtt.md`](docs/guida_test_1.4_mqtt.md).

Dalla **Fase 2** il nodo è anche **server CoAP** (risorse in `firmware/prosumer/resources/`):
`/surplus`,`/soc` (GET, `/surplus` **Observable**), `/allocate` (POST,CON), `/source` (PUT,CON → LED grid/community/battery),
ed è anche **client CoAP** (in deficit negozia coi vicini) e fa `POST /registry` alla cloud al boot, **da cui riceve l'id** assegnato (Fase 3.9 — firmware identico su tutti i dongle, id non cablato).
Provale da host con **libcoap** `coap-client` — **sempre `-L 17`** (disattiva il `Request-Tag` che Contiki rifiuterebbe con `4.00 Bad Request`) e URL **tra apici** (in zsh le `[...]` sono un glob):

```bash
coap-client -m get -L 17 'coap://[<ip-nodo>]/surplus'
coap-client -m get -L 17 -s 120 'coap://[<ip-nodo>]/surplus'              # Observe (push, 2.7)
coap-client -m put -L 17 -e 'source=community' 'coap://[<ip-nodo>]/source'   # → LED verde
coap-client -m post -L 17 -e 'from=3&to=1&amount=0.2' 'coap://[<ip-nodo>]/allocate'
```

> **Gotcha collisione prefisso `fd00::/64`**: se la LAN dell'host usa già `fd00::/64` (border router Thread/Matter), ping/CoAP verso i nodi escono su `en0` invece che nel tunnel → tutti irraggiungibili. Per questo gli script demo usano `fd11::/64` di **default**. Procedura completa nel test Observe: [`docs/guida_test_2.7_observe.md`](docs/guida_test_2.7_observe.md).

### 4b. Hardware reale (dongle nRF52840) — bring-up automatico

Per l'esame i nodi girano su **5 dongle nRF52840 + 1 border router**. Lo script orchestra tutta la catena (pulizia → Mosquitto → flash di **un** BR → tunnel `tunslip6` → Cloud App → flash dei prosumer), fermandosi ai prompt di **RESET/DFU** fisici:

```bash
scripts/demo_up.sh                 # prefisso fd11::1/64 di default (no collisione fd00)
BR_PORT=/dev/cu.usbmodemXXXX scripts/demo_up.sh   # riprendi senza riflashare il BR
scripts/demo_services.sh           # solo servizi host (BR/prosumer già flashati)
scripts/demo_up.sh stop            # spegne tutto (log/PID in /tmp/community-demo/)
```

`demo_up.sh` riflasha i prosumer con `CLOUD_HOST="$PREFIX_ADDR"`, quindi firmware/tunnel/bind CoAP restano coerenti con la singola variabile `PREFIX`. **Accendi/inserisci i dongle UNO ALLA VOLTA** (aspetta `mqtt=1` + `seq` crescente): evita la congestione al join *e* desincronizza i cicli giorno/notte → scambio P2P (LED verdi) reale. Guida: [`docs/guida_test_hardware_dongle.md`](docs/guida_test_hardware_dongle.md).

### 5. Grafana ✅ (Fase 1.7 — milestone M1)

La dashboard legge da **MySQL**, quindi serve la **Cloud App in esecuzione** (sezione 3) che popola `measurements`.

```bash
cd grafana
docker compose up -d   # Grafana 11 → http://localhost:3000 (admin/admin)
```

Nella UI: aggiungi il datasource **MySQL** (`host.docker.internal:3306`, db/user/pwd `comunita`) e imposta **Session timezone = `UTC`**; crea un pannello *Time series* con

```sql
SELECT ts AS time, CONCAT('node ', node) AS metric, net_load AS value
FROM measurements WHERE $__timeFilter(ts) ORDER BY ts
```

e **Connect null values = Always**. Esporta poi la dashboard in `grafana/dashboard.json`.
Dettagli e troubleshooting (fuso/"no data", linee spezzate, grant MySQL): [`docs/guida_test_1.7_grafana.md`](docs/guida_test_1.7_grafana.md).

## Dataset & licenza

Ausgrid **Solar home electricity data** — licenza **CC BY 3.0 AU**.
Il notebook `ml/train.ipynb` riporta riferimento, link e licenza (requisito di consegna).

## Lingua

Documentazione e commenti in **italiano**; inglese solo dove imposto dal codice
(identificatori, chiavi di protocollo, SQL).
