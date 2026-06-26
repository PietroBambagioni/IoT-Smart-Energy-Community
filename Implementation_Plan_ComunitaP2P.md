# Implementation Plan — Comunità Energetica Peer-to-Peer (IoT 2026)

> Piano operativo dettagliato per realizzare il progetto descritto nel recap.
> Dominio: *Distributed Energy Systems* · Dataset: Ausgrid *Solar home electricity data* · Gruppo da 2 (Persona A / Persona B).
>
> **Assunzioni di pianificazione** (da adattare): orizzonte ~6–8 settimane, simulazione in **Cooja/Contiki-NG**, broker **Mosquitto** e Cloud App **Java** sull'host, **MySQL** + **Grafana**. Dove serve, le scelte sono motivate inline.

---

## 0 · Sommario esecutivo

**Cosa costruiamo.** Una comunità di 5 nodi *prosumer* simulati in Cooja (esame: 5 dongle nRF52840 + 1 border router). Ogni nodo (a) simula generazione PV e consumo dai dati Ausgrid, (b) **decide a bordo** con un modello ML se sarà in surplus o deficit nel prossimo intervallo, (c) pubblica telemetria via **MQTT** verso la cloud e (d) negozia lo scambio di energia con i vicini via **CoAP** (server *e* client). Una **Cloud App** raccoglie i dati in MySQL, esegue la *control logic* closed-loop di matching surplus↔deficit, espone una **CLI** e alimenta i pannelli **Grafana**. Due scenari di stress (congestione, guasto) attivano due meccanismi adattivi, valutati con/senza adattamento.

**Decisioni chiave (motivate).**
1. **Piattaforma mote = `cooja` (compilazione nativa), non Sky/Z1.** Far coesistere su un nodo un client MQTT + un server CoAP + un client CoAP è pesante in ROM/RAM: su Sky (48 KB) rischia di non entrare. Il mote `cooja` gira come libreria sull'host, niente limiti di memoria → si evita il collo di bottiglia e ci si concentra sulla logica. (Annotare la scelta nel report.)
2. **MQTT per telemetria molti-a-uno, CoAP per negoziazione punto-punto e comandi.** Coerente col bando: pub/sub per il flusso continuo; request/response RESTful (CON + Observe) per scambio fra pari e attuazione puntuale.
3. **Dati embeddati nel firmware** come array C per nodo (periodo rappresentativo accelerato), così la simulazione è autocontenuta e riproducibile, senza dipendere da feed esterni.
4. **ML addestrato in Colab, portato a bordo in forma leggera** (albero decisionale poco profondo → cascata di `if/else` in C, oppure soglie/coefficienti). La *decisione* è presa sul nodo.
5. **Encoding JSON di default, CBOR come leva adattiva** sotto congestione.

**Definizione di "fatto" del progetto** = tutti i requisiti della §13 verdi + demo da 15 min ripetibile + report ≤10 pagine + notebook Colab con riferimento dataset, consegnati ≥4 giorni prima dell'esame.

---

## Stato di avanzamento (al 2026-06-25)

> **Codice dei prof (`file_prof/`)** — regola: prima di implementare ogni fase, leggere il lab corrispondente (Righetti = nodi Contiki-NG/CoAP; Vallati = MQTT/ML/CoAP/Data) e **usarlo come base**, senza inventare cose strane o complicate. Nodi: `printf` (non `LOG_*`) + `etimer`. Scelte **decise**: storage **MySQL** (il LAB 06 usa InfluxDB, ma si segue MySQL da bando); cloud **Java** (Paho+Californium; Paho visto anche in Python, ma si è scelto Java).

> Legenda: ✅ = fatto (evidenza nel repo) · 🟡 = parziale (artefatto nel repo, validazione runtime da eseguire a mano) · ❌ = da fare / non ancora nel repo.
> I task d'**ambiente/runtime** (Cooja, Mosquitto, MySQL attivo, Grafana) non lasciano traccia in git: sono segnati ❌ dal punto di vista del repo, da spuntare a mano se già configurati in locale.

**Fatto finora**

- ✅ Scaffolding completo (struttura §2) + repo Git/README (0.6).
- ✅ `cloud/` Maven compila e produce il jar (0.3b) — `App.java` dalla Fase 1.6 avvia l'ingest MQTT→MySQL (non più stub).
- ✅ `db/schema.sql` scritto con le 4 tabelle (pronto da applicare su MySQL).
- ✅ **1.1** — `data/prepare.py` (con fix header/banner) eseguito → `data/processed/nodes.parquet` (263.040 righe; colonne `Customer,node,timestamp,GC,CL,GG,net_load`). **Fix memoria**: i 5 Customer sono filtrati **prima** del `melt` (`select_customers`, `PINNED_CUSTOMERS=[157,75,24,300,3]`; `assign_nodes` mappa Customer→nodo in modo deterministico) → niente OOM, picco RAM ~0.9 GB (il filtro pre-melt preserva l'output, verificato).
- ✅ **1.2** — `firmware/prosumer/node_data.h` generato e verificato (compila in C; `N_NODES=5`, `N_SLOTS=672`, finestra estiva 2012-01-05→01-18; nodi = Customer 157/75/24/300/3, mix ricco di PV).
- ✅ **1.3** — `firmware/prosumer/prosumer.c` nodo minimo (legge `node_data.h`, mappa `node_id`→idx, calcola e logga `net`) + `Makefile`/`project-conf.h`. Logica e accesso dati verificati su host (parità con `nodes.parquet`); build/run in Cooja con la toolchain locale.

- ✅ **1.4** — client MQTT sul nodo in `firmware/prosumer/prosumer.c` (modulo `mqtt`, stile lab Vallati: macchina a stati INIT→NET_OK→CONNECTING→CONNECTED, `have_connectivity`, `mqtt_register/connect/publish` + handler eventi). Pubblica `community/<id>/telemetry` in JSON (§4.1: `node,ts,gen,cons,net,soc,cls,seq`); `seq` monotòno per il PDR; kWh a 3 decimali con aritmetica intera (no `printf` di float). `Makefile` += modulo `mqtt`; `project-conf.h` abilita `UIP_CONF_TCP`. **Validato end-to-end in Cooja**: build mote + border router stock + `tunslip6` (`fd00::/64`) + Mosquitto su `[fd00::1]:1883` → log broker `Received PUBLISH from prosumer-1` e `mosquitto_sub -h ::1` riceve `community/1/telemetry` con JSON valido e `seq` crescente. Procedura completa + troubleshooting in `docs/guida_test_1.4_mqtt.md`. **Gotcha rete (macOS)**: Mosquitto con listener esplicito (`listener 1883 ::`), non default local-only; subscriber da host su `::1` (non `fd00::1`, indirizzo lato-tunnel — Appendice A della guida); `tunslip6` con unit `utun` libera (`-t utun11`). `soc` placeholder (0.50) fino alla batteria (Fase 3).

- ✅ **1.5** — simulazione Cooja a 2 nodi prosumer + border router **validata end-to-end**. `.csc` salvato (`firmware/prosumer/community-2nodes.csc`, generato dalla GUI): 2 prosumer id 1,2 → nodi 1,2 + BR stock id 3 + `SerialSocketServer` `mote_arg=2` porta 60001 `bound` (riproducibile alla riapertura). `mosquitto_sub` riceve in parallelo `community/1/telemetry` e `community/2/telemetry` con `seq` indipendenti e crescenti.

- ✅ **0.4** — MySQL up, schema applicato: DB `comunita` + utente `comunita`, 4 tabelle (`devices, measurements, actuators, metrics`).

- ✅ **1.6** — `MqttIngest` (Paho) **validato end-to-end**. `cloud/` Java: `mqtt/MqttIngest` (sub `community/+/telemetry`, Jackson→POJO `model/Telemetry`), `db/Db` (HikariCP, insert in `measurements` con `ts=NOW()`, `net_load=net`), `Config` (SnakeYAML), `App` avvia l'ingest + shutdown hook. Run: jar + Mosquitto + MySQL → `mosquitto_pub` di 4 telemetrie (nodi 1,2; seq 0,1) → 4 righe in `measurements` con valori corretti; payload malformato **scartato** senza abbattere l'ingest. **Gotcha broker (host)**: il client cloud usa `tcp://[::1]:1883` (Mosquitto con listener IPv6 `::`); `localhost`→IPv4 viene **rifiutato**, `fd00::1` è lato-tun (per il mote).

- ✅ **1.7** + ✅ **0.5** — pannello Grafana "Net-load per nodo" **validato end-to-end** sul flusso reale mote→MQTT→cloud→MySQL→Grafana (due curve per nodo, allineate al tempo reale). `grafana/docker-compose.yml` avvia Grafana; datasource MySQL e pannello creati **a mano nella UI** (export `grafana/dashboard.json` **ancora da committare** — unico residuo di M1). Guida `docs/guida_test_1.7_grafana.md`. **Gotcha**: (1) **fuso** — `measurements.ts` salvato in **UTC** (`Db.java` `UTC_TIMESTAMP()`) + datasource **Session timezone = `UTC`**, altrimenti Grafana piazza i punti ~2 h fuori → "no data"; (2) container→host: datasource su `host.docker.internal:3306` (non `localhost`), MySQL con `bind-address` raggiungibile e grant da `%`; (3) pannello: Format=**Time series**, **Connect null values=Always** (i due nodi pubblicano a secondi sfalsati); (4) la **Cloud App deve girare** (Grafana legge da MySQL, non da MQTT).

**🎉 Milestone M1 raggiunta.**

- ✅ **2.1 + 2.2** — **server CoAP sul nodo** (avvio Fase 2). Risorse in `firmware/prosumer/resources/`: `res-surplus.c` (GET `/surplus` = gen−cons, >0 offre/<0 chiede), `res-soc.c` (GET `/soc`, placeholder 0.50), `res-allocate.c` (POST **CON** `/allocate`, body form `from&to&amount`), `res-source.c` (PUT **CON** `/source` → `leds_set`: grid=RED/community=GREEN/battery=YELLOW = **primo uso del LED**). `prosumer.c` attiva le 4 risorse (`coap_activate_resource`) e `prosumer-app.h` fa da interfaccia stato↔risorse (le `prosumer_*` vivono in `prosumer.c`); `Makefile` += modulo `coap` + `MODULES_REL=./resources`; `project-conf.h` += flag CoAP (chunk/transactions/neighbor table, stile Lab 7 Righetti). **Build verificata** (`make TARGET=cooja` → `prosumer.cooja` linkato). Residuo: **test runtime** in Cooja (`coap` GET/POST/PUT da host + verifica LED).

- ✅ **2.3 + 2.4** — **client CoAP sul nodo** + **registrazione MQTT** (build OK, test runtime da fare). `prosumer.c`: secondo process `negotiate_process` (in regime autonomo innescato dalla **previsione ML** di deficit, `g_pred_cls==ML_DEFICIT` §3.6; oppure cloud-directed da `status`) che itera la **neighbor table IPv6/RPL** (snapshot dei vicini, salta il default router), fa `GET /surplus` (CON, `COAP_BLOCKING_REQUEST`) e al primo donatore con surplus>0 fa `POST /allocate` (CON, body form `from&to&amount=min(deficit,surplus)`); endpoint peer **ricostruito** dal prefisso /64 locale + IID del vicino (`peer_global_from_nbr`, portabile su nRF52840), nessun coupling con la cloud. `publish_registry()` pubblica una volta su `community/registry` (§4.1) al primo `mqtt_ready`. `coap-blocking-api.h` incluso; `project-conf.h` invariato (le tabelle vicini/rotte erano già a 10). **Build verificata** (`make TARGET=cooja` → `prosumer.cooja`). Residuo: test runtime in Cooja a 2 nodi (log GET/POST + ricezione registry lato cloud quando ci sarà 2.6).

- ✅ **2.5** — **registrazione CoAP lato nodo** (build OK). Terzo process `register_process` in `prosumer.c`: one-shot al boot (svegliato da `process_poll` accanto alla registrazione MQTT, a `mqtt_ready`), fa `POST /registry` (CON) verso la cloud `coap://[fd00::1]:5683` via `COAP_BLOCKING_REQUEST`. Payload §4.1 estratto in `build_registry_json()` e **condiviso** con la registrazione MQTT (no duplicazione); endpoint da `coap_endpoint_parse` (`#define COAP_CLOUD_EP`). **Build verificata** (`make TARGET=cooja`).

- ✅ **2.6** — **`RegistryResource` (Californium) + `MqttIngest` registry → `devices`** (build OK, `mvn compile`). La directory si popola da **entrambi** i canali: `MqttIngest` sottoscrive anche `community/registry` (branch per topic) e `coap/RegistryResource.java` (`CoapResource`, `handlePOST` → `2.01`); entrambi chiamano `Db.upsertDevice` **idempotente** (`INSERT ... ON DUPLICATE KEY UPDATE` su `id`, i due canali colpiscono la stessa riga). POJO `model/Device.java`; `proto[]`→`protocol` (both/mqtt/coap), `res[]`→`resource` CSV. `App.java` avvia un `CoapServer` con endpoint esplicito su `coap.bind_address`=`fd00::1:5683`. Residuo: test runtime (`devices` per 1–4, tun up).

- ✅ **2.7** — **Observe su `/surplus`** (build OK + **validato a runtime**). `res-surplus.c` da `RESOURCE` a `EVENT_RESOURCE` (attributo `obs` + `res_event_handler` → `coap_notify_observers`); `prosumer.c` fa `res_surplus.trigger()` **push-on-delta** a ogni slot (soglia `SURPLUS_OBS_DELTA_WH`=50 Wh). **Provato in Cooja** (4 prosumer + BR) con `coap-client -L 17 -s` → `2.05` + notifiche push. Tre gotcha runtime risolti e documentati in `docs/guida_test_2.7_observe.md`: collisione prefisso `fd00::/64` (host-route su `utun11`), `coap-client -L 17` (no `Request-Tag`), URL tra apici (glob zsh).

- ✅ **3.1** — **`ControlLogic.match()`: matching greedy surplus↔deficit** (test OK). `cloud/.../control/ControlLogic.java` + value object `model/NodeState.java` (input: `node`, `net` kWh, `soc`) e `model/Allocation.java` (output: `from`, `to`, `amount` kWh). Metodo **puro** (nessun I/O): partiziona donatori (`net<-EPS`) e richiedenti (`net>+EPS`), ordina per surplus/deficit DESC, alloca `min(S,D)` **multi-donatore** finché copre; deficit residuo non genera allocazioni (backstop rete, a valle in 3.3). Importi arrotondati a 3 decimali (convenzione `fmt_kwh` del nodo). `EPS_KWH=0.05` (== `EPS_WH=50` sul nodo). **Verificato**: `ControlLogicTest` (solo donatori, solo richiedenti, bilanciato, multi-donatore, surplus insufficiente, priorità deficit, neutro ignorato).

- ✅ **3.2** — **policy di priorità commutabile** (test OK). `control/Policy.java` (`FAIRNESS|RECIPROCITY|SOC`); `ControlLogic.setPolicy()` cambia l'ordine dei richiedenti: `FAIRNESS`=deficit DESC, `SOC`=`soc` crescente (batteria più scarica prima); `RECIPROCITY` placeholder = FAIRNESS. `NodeState` esteso con `soc` (costruttore a 2 arg di comodo → i test 3.1 restano invariati). Test `policyCambiaAllocazione`: stesso input, FAIRNESS serve il deficit maggiore, SOC la batteria più scarica → `to` diverso (done-when 3.2).

- ✅ **3.3** — **invio comandi agli attuatori** (build OK; runtime LED da fare). Cloud→nodo su due canali (§10): `mqtt/MqttIngest.publishStatus()` pubblica `community/<id>/status` `{get_from,amount,source}` (istruzione di scambio → il nodo farà GET /surplus + POST /allocate, **resta client CoAP**); `coap/CommandClient.java` (Californium) fa `PUT /source` (CON, body `source=...`) → **LED** del nodo (indirizzo nodo `<coap.node_prefix>20N:N:N:N`, prefisso configurabile per la collisione fd00/fd11). `control/Dispatcher.java` orchestra i due. La decisione della sorgente è in `ControlLogic.decideSources()` (puro: richiedente servito→`community`, scoperto→`grid`; donatori/neutri non comandati), **testato**.

- ✅ **3.4** — **persistenza `actuators`** (build OK; runtime DB da fare). `Db.upsertActuator(node,source,led,last_cmd)` (upsert su `node` PK, `led` derivato dalla sorgente, `updated_at` in UTC come `measurements`); ogni ciclo riflette la sorgente decisa. `measurements` resta popolata dall'ingest telemetria; `metrics` è Fase 4. Aggiunto anche `Db.latestStates(staleSeconds)` (ultima riga per nodo entro la finestra di stale → i nodi spenti escono dal matching).

- ✅ **3.7** — **loop end-to-end** (build OK; runtime end-to-end da fare). `control/ControlLoop.java` (Runnable): legge `Db.latestStates` → `ControlLogic.match`+`decideSources` → `Dispatcher.dispatch` (status MQTT + PUT /source) → `Db.upsertActuator`. Schedulato in `App` con `ScheduledExecutorService` ogni `control.loop_period_s`; `run()` non propaga eccezioni (non ferma lo scheduler); shutdown hook ferma lo scheduler. `Dispatcher`/`CommandClient` ora **cablati**. `mvn package` **9/9, BUILD SUCCESS, jar**.

- ✅ **Fase 2.3 (fix neighbor table) + 3.5 (CLI) + 3.6 (ML a bordo)** — **(2.3)** `negotiate_process` itera la **neighbor table IPv6/RPL** (`uip_ds6_nbr_head/next`) e ricostruisce l'indirizzo globale del vicino (prefisso /64 locale + IID, `peer_global_from_nbr`) → portabile su nRF52840; snapshot dei peer prima dei `COAP_BLOCKING_REQUEST`; salta il default router. `build_peer_ep` rimossa. **(3.6)** `ml/export_model.py` + `ml/train.ipynb` addestrano un albero `max_depth=4` (lag1/lag48/roll6/hour) → `ml/model.h` + `firmware/prosumer/model.h`; `prosumer.c` calcola le feature da `node_data.h` (`net_at`/`ml_predict_next`), mette `cls = output del modello` (rimossa `classify()`) **e usa la previsione per decidere**: `g_pred_cls==ML_DEFICIT` → **negoziazione anticipata** in regime autonomo (innesco dalla previsione, non dal dato misurato). **Parità Python↔C 0/262800**, feature di bordo **0 mismatch su 3360 slot**, logica decisionale verificata offline, build host `gcc -Wall -Wextra` pulita; albero 0.855 vs baseline 0.851. **(3.5)** `cli/Cli.java` (picocli, stdin nel processo cloud): `set-policy`/`status` live (+ `set-slot`/`set-scenario`/`set-adaptive` Fase 4). *(`set-price`/`community/price` rimossi 2026-06-26 — congestione indotta via `set-slot`.)* **Diagnostica**: comando `neighbors <id>` → GET CoAP `/neighbors` al nodo (nuova risorsa `res-neighbors.c`) che serializza la neighbor table IPv6/RPL (indirizzo, stato NDP); l'id del vicino è risolto lato cloud per IID (`NodeAddressRegistry.idForAddress`). Validati offline; **build Java + runtime Cooja da spuntare**. Guida: `docs/guida_test_2.3_3.5_3.6.md`.

- ✅ **Fase 3.9 — id dinamico assegnato dalla cloud** (build firmware + Java OK; runtime Cooja da spuntare). Obiettivo: **un firmware identico su tutti i dongle** (esame: 5 prosumer reali nRF52840 + 1 BR, scalabile a qualsiasi N). L'id logico non è più `(node_id-1)%N_NODES` (su hardware `node_id` deriva dall'EUI-64 → arbitrario → `% N_NODES` collide → `client_id` MQTT duplicati → **flapping**, osservato a runtime con un 5° mote che ricadeva su nodo 2), ma è **assegnato dalla cloud** alla registrazione CoAP. **Cloud**: `coap/IdAllocator` (allocatore idempotente in-memory `IID→id`, `computeIfAbsent`+`AtomicInteger`, race-safe); `RegistryResource` assegna l'id dall'**IID del source address** (EUI-64, stabile per chip) e lo **ritorna** nel body `2.01`; `CommandClient`/`Dispatcher` usano l'**indirizzo reale** dal `NodeAddressRegistry` per il `PUT /source` (niente più convenzione Cooja `fd00::20N`, rotta sui dongle). **Nodo** (`prosumer.c`): boot **riordinato** (CoAP `register` → id → topic → MQTT), id in **RAM** (`node_num`, 0 = non assegnato), `register_process` a **loop** con backoff (silenzio+retry finché non arriva l'id), ri-registrazione su silenzio della cloud. **Disaccoppiamento**: `N_NODES`=serie embeddate (dati), id=identità runtime → `idx=(id-1)%N_NODES` resta come **guardia anti out-of-bounds**. Contratto §4.1 evoluto (l'id torna nella *risposta* al registry). **Build**: `mvn package` (cloud, test verdi) + `make TARGET=cooja` (firmware) puliti. Dettaglio e decisioni in **`docs/design_id_dinamico.md`**. **Risolto (dataset)**: adottato un **mix estivo PV-ricco** (`PINNED_CUSTOMERS=[157,75,24,300,3]`, finestra 2012-01), `N_NODES=5` con **3 donatori** netti → surplus reale e scambi attivi; analisi in `docs/scelta_nodi_dataset.md`. *(Storico: un fix intermedio aggiungeva Customer 6 alla vecchia finestra invernale, poi superato dal mix estivo.)*

- ✅ **Build su hardware reale (dongle nRF52840)** (firmware prosumer + border router compilano e linkano per `TARGET=nrf52840 BOARD=dongle` — il target dei lab Righetti; flashing/runtime da spuntare). **Metodo = lab Righetti** (Lab 1/3/6): build `make TARGET=nrf52840 BOARD=dongle <prog>`, flash `<prog>.dfu-upload PORT=...` (`nrfutil`+`nrf5sdk-tools`), seriale `make login`, BR `make ... connect-router`. Validata la build per i **dongle fisici** dell'esame (5 prosumer + 1 BR) con la toolchain ARM GNU 15.2 (la stessa dei lab), oltre a Cooja. Due gotcha di toolchain risolti: **(1)** `-Werror=format-truncation` in `fmt_kwh` → i 5 buffer "S.mmm" in `prosumer.c` da `[12]` a `[16]`; **(2)** warning linker `LOAD segment with RWX permissions` reso fatale da `-Wl,--fatal-warnings` (la guardia Contiki-NG aggiunge `--no-warn-rwx-segments` solo per GCC 12/13) → prosumer: `LDFLAGS += -Wl,--no-warn-rwx-segments` nel `Makefile` **guardato ai target `nrf`/`nrf52840`** (committato, build cooja invariata); border router (esempio stock): override `make ... border-router LDFLAGS_WERROR=`. **Gotcha flash**: `dfu-upload` → `__get_mtu`/`NoneType` se il dongle non è in bootloader → premere **RESET** (`SW2`) prima di flashare. Guida hardware end-to-end (DFU, `connect-router`, indirizzi IPv6 reali EUI-64): **`docs/guida_test_hardware_dongle.md`**.

- ✅ **Runtime su hardware reale (dongle nRF52840) — validato end-to-end** (2026-06-23). Portato su l'intero stack sui dongle fisici: **tutti e 5 i prosumer si registrano** (CoAP `POST /registry` + `community/registry` MQTT) con **id distinti e stabili dalla cloud** (3.9 **confermata sul campo**, nessun flapping; `devices` popolata per 5), pubblicano **telemetria** con **`cls` dal modello ML a bordo**, e l'**anello closed-loop gira** (un nodo va in surplus a metà giornata → matching → `community/<id>/status` con `get_from_addr` = **IPv6 reale** del donatore, es. `community/3/status {"get_from":1,"get_from_addr":"fd00::f6ce:…","amount":0.078}`). **Script di bring-up** `scripts/demo_up.sh` (cleanup → Mosquitto → flash di **un** BR → tunnel → cloud → flash prosumer; `BR_PORT=` per riprendere senza riflashare il BR; `stop` per spegnere) sopra `scripts/flash_dongles.sh`/`flash_and_login.sh`. **Gotcha congestione al join (aggiornato 2026-06-24)**: avviando i dongle **insieme**, i nodi marginali stampano `MQTT: non pronto, telemetria rimandata` a ogni slot — `mqtt_ready()` resta false perché il **buffer TCP non viene confermato**; la connessione non cade, ma la telemetria non parte (il nodo resta vivo: slot avanzano, **CoAP/UDP ok** — i nodi `mqtt=0` rispondono alle `GET /surplus`). **Causa = congestione al join simultaneo, NON alimentazione** (verificato: inserendo i dongle **uno alla volta** entrano tutti, anche su hub bus-powered). **Dominio di collisione = canale radio 802.15.4 + il singolo border router (imbuto), NON la cloud app**: al boot simultaneo si sommano join storm RPL (DIS/DIO/DAO + ND insieme), mezzo CSMA/CA condiviso e BR root unico; MQTT-su-TCP è la parte fragile (handshake/ACK affidabili sulla mesh si perdono → connessione incastrata), mentre **CoAP/UDP sopravvive** (i nodi `mqtt=0` rispondono alle `GET /surplus`). **Fix operativo: accendere/inserire i dongle UNO ALLA VOLTA**, aspettando `mqtt=1` + `seq` crescente prima del successivo; aiutano prossimità al BR (un hop, antenna libera) e distanziamento. **Soluzione SW implementata** (2026-06-24, `prosumer.c`, build cooja+nrf OK; automatizza lo staggering): **(1) backoff esponenziale + jitter sul connect** — in `STATE_NET_OK` arma un `etimer` `base×2^tentativi` cappato (`base=2s`, `cap=30s`) + jitter mescolato con `node_id` (EUI-64) → handshake TCP de-correlati tra nodi, retry auto-spaziati (come CSMA/RPL); `mqtt_attempts` azzerato su connessione; **(2) watchdog MQTT** — `mqtt_disconnect`→reconnect dopo `MQTT_WATCHDOG_SLOTS=6` slot (≈12s) di `non pronto` in `STATE_CONNECTED`, per sbloccare il buffer incastrato → **meccanismo adattivo** Fase 4. È lo **scenario di stress "congestione"** del bando concentrato all'avvio. Residuo: test runtime sui dongle (accensione simultanea → aggancio scaglionato; log `(tentativo N)`/`MQTT watchdog`). **Gotcha piattaforma/seriale (macOS)**: usare `TARGET=nrf52840 BOARD=dongle` (non `nrf`/tinyusb → radio incompatibile col BR); RESET ri-enumera la USB → chiude `make login` e fa perdere il banner di boot; **LED rosso fisso = firmware vivo** anche con seriale muto (nodo in `STATE_INIT` senza rete non stampa). Guida: `docs/guida_test_hardware_dongle.md`.

- ✅ **Batteria locale + LED giallo (fix dongle) + bottone islanding + dataset PV-ricco** (2026-06-24; harness offline + build cooja/nrf OK; runtime dongle da spuntare). **Batteria**: `battery_dispatch()` in `prosumer.c` (1×/slot, gerarchia **PV→batteria→comunità→rete**): carica fino al 50% di riserva (`BATT_SHARE_SOC`) e offre l'eccesso (condivide con `soc≥0.50`), scarica in deficit e chiede solo il residuo; `BATT_CAP_WH=8000`, `g_soc` reale, conservazione energia verificata su `node_data.h`. **Telemetria**: `soc` reale (non più placeholder), `net` = residuo dopo batteria, + campo `"day"` (giorno 06–20); `/surplus`/`/soc` ritornano i valori reali; la negoziazione anticipata ML è **gated** dalla carica (`forecast > soc*CAP`). **LED giallo**: sul dongle `LEDS_YELLOW` è indefinito (`LEDS_COLOUR_NONE`) → `led_yellow()` usa `leds_off(LEDS_ALL)` + `leds_single_on(LEDS_YELLOW)` (verificato con app diagnostica `firmware/led-test/`). **Bottone**: `toggle_override()` su **pressione** (toggle islanding a scatto); ON = isolato su PV+batteria, LED giallo / **spento** se batteria scarica (blackout); OFF = riconnesso. **Dataset**: i vecchi 5 Customer (finestra invernale) davano PV ~14% → grid ~95%; nuovo mix `PINNED_CUSTOMERS=[157,75,24,300,3]` (3 donatori net-positivi) + finestra estiva `DEFAULT_START="2012-01-05"` (nuovo arg `--start`) → PV ≈ 164%, `node_data.h` rigenerato. **Finding**: in lockstep il verde resta ~5% (tutti i nodi sincroni); accendendo i dongle **uno alla volta** i cicli giorno/notte si desincronizzano → verde 40-45%, grid 10-15% (P2P reale). **Residui**: eliminare `firmware/led-test/`, runtime sui dongle. *(2026-06-25: `model.h` **ri-addestrato** sul dataset estivo — `max_depth=4`, acc 0.855 vs baseline 0.851, parità 0/262800.)*

- ✅ **Fase 4 (parziale) — adattivo #2 = filtering/aggregation a bordo + QoS comandi + PDR seq-based + scenario unico** (2026-06-26, build cloud+firmware OK). **QoS**: i comandi cloud→nodo (`status`/`slot`/`filter`) vanno a **QoS 0** (il client MQTT di Contiki-NG non gestisce i PUBLISH in ingresso a QoS>0 → li scartava; vedi §4.1). **Adattivo #2** ridefinito da CoAP CON→NON a **filtering della telemetria a bordo** (`community/filter`): send-on-delta (`FILTER_DELTA_WH=50`, `FILTER_MAX_SILENCE=4`) + payload compatto (no `ts/soc/cls/day`) + **aggregazione** `gen`/`cons` (somma per finestra → `self_cons`/`import` lato cloud non perdono energia con telemetria rada) + **sweep P2P autonomo spento** sotto filter (no flood CoAP). `control.stale_timeout_s` 15→25 (i nodi filtrati non scadono dal matching; separato da `fail_timeout_s`). **PDR consolidato a seq-based** (`ricevuti/(ricevuti+persi)` dai gap `seq` = consegna reale; rimossi expected-based e colonna `pdr_seq`; `msg_rate` copre "n. messaggi"); trigger saturazione su PDR reale. **Scenario unico**: rimosso `set-scenario` (CLI + `RunState.setScenario`); `grafana/dashboard.json` riscritto senza `$scenario` e senza i filtri per scenario, label `solo filter`/`rate + filter`, descrizioni corrette. **Anche**: rimosso `set-price`/`community/price`; `/neighbors` senza campo ruolo `parent`/`peer`. Residuo: reflash + ri-misura con/senza dei due adattivi.

**In corso / da fare:** Fase 2 — ✅ completa (build OK; 2.3 ora con **neighbor table RPL**); Fase 3 — ✅ 3.1–3.4 e 3.7 + **3.5 (CLI)** e **3.6 (ML a bordo che decide)** + **3.8 (reazione del nodo a `community/<id>/status`)** (flusso cloud-directed con indirizzo reale del donatore + watchdog di fallback autonomo), tutti fatti (3.1/3.2 test JUnit; 3.5/3.6 validati offline: parità ML 0/262800, harness feature 0 mismatch; parsing dello status validato su host); blocco **ML §5 ✅** (notebook + `export_model.py`). **Decisione guidata dall'ML ✅**: la previsione di deficit innesca la **negoziazione anticipata** (innesco dalla previsione, non dal dato misurato) → chiude il requisito di bando "forecasting + decisione on-device". **Bottone (override/islanding) ✅** (Lab 2 `button_hal`). **Dataset estivo PV-ricco (157,75,24,300,3) ✅** → `N_NODES=5` con 3 donatori, scambi attivi. **Firmware buildabile sia per Cooja sia per i dongle nRF52840; runtime hardware validato end-to-end** (5 prosumer registrati con id dinamici, telemetria + ML `cls` + closed-loop con `status`/indirizzo reale sui dongle, 2026-06-23). Restano: la **build Java** (`mvn package` su JDK17) e i **test runtime** end-to-end (negoziazione 2.3 + anticipata ML, LED, `actuators`, bottone) — in Cooja e/o sui dongle. Poi Fase 4 (stress + adattivi + Grafana) e Fase 5 (report/demo). Dettaglio task-per-task ✅/❌ nelle tabelle delle fasi e nella checklist §13.

> Artefatti: `node_data.h` **committato** (build firmware senza rigenerare); `nodes.parquet` **gitignorato**. Entrambi rigenerabili con `prepare.py`.

---

## 1 · Architettura del sistema

### 1.1 Vista a componenti

```
            COOJA (rete simulata, RPL/IPv6 su 6LoWPAN)
  ┌─────────────────────────────────────────────────────────────┐
  │  [Prosumer 1]   [Prosumer 2]   [Prosumer 3]   [Prosumer 4]   │
  │   - dati PV/cons embeddati (array C, indice su timer)        │
  │   - ML a bordo → classe surplus/neutro/deficit              │
  │   - MQTT client (telemetria + registrazione)                │
  │   - CoAP server: /surplus /soc /allocate /source /neighbors │
  │   - CoAP client: interroga /surplus dei vicini, POST /allocate │
  │   - Bottone (override) + LED (sorgente attiva)              │
  │         └──────────────┬──────────────┘                     │
  │                   [Border Router] (rpl-border-router)        │
  └────────────────────────┼────────────────────────────────────┘
                           │ tunslip6 → tun0 (prefisso fd00::/64)
  ─────────────────────────┼──────────────────────────────────── HOST
                           │
   ┌───────────────┐   ┌───┴───────────────┐   ┌──────────────┐
   │  Mosquitto    │   │  Cloud App (Java) │   │   MySQL      │
   │  (MQTT broker)│◄──┤ Paho MQTT (sub)   ├──►│ devices      │
   └───────────────┘   │ Californium (s+c) │   │ measurements │
                       │ control logic     │   │ actuators    │
                       │ CLI utente        │   │ metrics      │
                       └───────┬───────────┘   └──────┬───────┘
                               │ POST /registry (CoAP)        │
                               │                              ▼
                               │                       ┌──────────────┐
                               └──────────────────────►│   Grafana    │
                                                       │ (MySQL DS)   │
                                                       └──────────────┘
```

### 1.2 Flussi principali

- **Boot / registrazione (dinamica, con assegnazione id — Fase 3.9).** Ogni nodo all'avvio, *prima* di MQTT: fa una `POST /registry` come **CoAP client** verso la cloud, che **assegna l'id** (idempotente sull'IID del source address) e lo **ritorna nella risposta**; il nodo adotta l'id, costruisce topic/serie dati e **solo allora** connette MQTT, dove ri-annuncia su `community/registry` (secondo canale). La Cloud App popola `devices` da entrambi i canali → "registrazione dinamica" su *entrambi* i protocolli. Così il **firmware è identico su tutti i dongle** (l'id non è cablato): vedi `docs/design_id_dinamico.md`.
- **Telemetria periodica (MQTT, molti-a-uno).** Ogni T secondi (sim) il nodo pubblica `community/<id>/telemetry` con `gen, cons, net, soc, seq`. La cloud scrive in `measurements` e aggiorna le metriche.
- **Negoziazione (CoAP, pari-a-pari).** Quando un nodo si prevede in deficit, fa da **client**: `GET /surplus` su uno o più vicini, poi `POST /allocate` (CON) per richiedere energia. In parallelo la Cloud App esegue il matching globale e invia gli `/allocate`/`/source` agli attuatori.
- **Attuazione.** `PUT /source` imposta la sorgente (rete / comunità / batteria) → il nodo accende il **LED** corrispondente e aggiorna `actuators`. Il **bottone** forza override (modalità donatore / islanding / cambio priorità).
- **Stress & metriche.** Durante gli scenari, la cloud calcola latenza (RTT CoAP CON), PDR (da `seq`), messaggi/sec, self-consumption e import; tutto in `metrics` → Grafana.

### 1.3 Stack tecnologico

| Livello | Tecnologia | Note |
|---|---|---|
| Nodi | Contiki-NG, piattaforma `cooja` | MQTT client + CoAP (`coap` module, ex-Erbium) |
| Rete | RPL + 6LoWPAN, `rpl-border-router` + `tunslip6` | prefisso `fd00::/64` |
| Broker | Mosquitto | in ascolto su indirizzo raggiungibile via tun |
| Cloud | Java 17 (Maven): `Eclipse Paho` (MQTT client), `Eclipse Californium` (CoAP server+client, Observe, CON), `MySQL Connector/J` + `HikariCP`, `Jackson` (JSON + CBOR), `picocli` (CLI) | Californium e Paho gestiscono il proprio threading (callback) → niente async esplicito |
| DB | MySQL 8 | 4 tabelle (§4.4) |
| UI | Grafana + datasource MySQL | pannelli con/senza adattamento |
| ML | Colab: `pandas`, `scikit-learn`, `matplotlib` | export modello → header C |

> **Nota sulla scelta del linguaggio.** Il servizio cloud runtime è in **Java** (Paho + Californium sono lo stack IoT/CoAP più maturo in ambiente Java e l'analogo diretto di paho-mqtt/aiocoap). Restano in **Python** solo gli strumenti *offline*: la pipeline dati (`data/prepare.py`) e il **notebook Colab** del modello — quest'ultimo è un requisito di consegna ed è separato dal cloud. Il bando non vincola il linguaggio (vincola la scelta dei *protocolli*), quindi Java va benissimo.
> **Binding CoAP cloud.** Poiché i nodi fanno `POST /registry` *verso* la cloud, il `CoapServer` Californium va legato all'indirizzo IPv6 lato `tun` (es. `fd00::1`) o a tutte le interfacce, così è raggiungibile dalla rete simulata.

---

## 2 · Struttura del repository

```
comunita-p2p/
├── README.md                      # come compilare, lanciare, riprodurre la demo
├── data/
│   ├── raw/                       # 3 CSV annuali Ausgrid (NON committare se pesanti)
│   ├── prepare.py                 # pipeline §4.5 (merge→long→pivot→net_load)
│   └── processed/                 # parquet per ML + node_data.h generati
├── ml/
│   ├── train.ipynb                # notebook Colab (consegna) con link+licenza Ausgrid
│   ├── export_model.py            # sklearn → model.h via emlearn (LAB 02)
│   └── model.h                    # artefatto portato a bordo
├── firmware/
│   ├── prosumer/                  # app nodo: main + MQTT + CoAP res + ML + button/LED
│   │   ├── prosumer.c
│   │   ├── resources/             # res-surplus.c res-soc.c res-allocate.c res-source.c
│   │   ├── node_data.h            # serie PV/consumo embeddata (generata da prepare.py)
│   │   ├── model.h                # copia da ml/
│   │   ├── project-conf.h
│   │   └── Makefile
│   └── border-router/             # rpl-border-router (di norma quello stock)
├── cloud/                         # SERVIZIO CLOUD RUNTIME — Java/Maven
│   ├── pom.xml                    # dipendenze: Paho, Californium, Jackson(+CBOR), Connector/J, HikariCP, picocli
│   └── src/main/
│       ├── java/com/comunita/
│       │   ├── App.java                    # main: avvia MQTT sub + CoAP server + control loop
│       │   ├── mqtt/MqttIngest.java        # Paho MqttCallback: telemetria + registrazione → DB
│       │   │   # comandi cloud→nodo (status/slot/filter) = MqttIngest.publish* a QoS 0 (client MQTT del nodo non gestisce QoS>0 in ingresso)
│       │   ├── coap/RegistryResource.java  # Californium CoapResource: /registry (server) + assegna l'id (3.9)
│       │   ├── coap/IdAllocator.java        # allocatore idempotente IID→id (in-memory, 3.9)
│       │   ├── coap/NodeAddressRegistry.java # id→indirizzo IPv6 reale (per status/PUT source)
│       │   ├── coap/CommandClient.java     # CoapClient PUT /source all'indirizzo reale del nodo
│       │   ├── control/ControlLogic.java   # matching surplus↔deficit + politiche priorità
│       │   ├── control/Policy.java          # enum FAIRNESS / RECIPROCITY / SOC
│       │   ├── metrics/Metrics.java        # PDR, latenza, msg/s, self-consumption, import
│       │   ├── db/Db.java                   # JDBC + HikariCP + DAO
│       │   ├── cli/Cli.java                 # picocli (policy, ruoli, islanding, prezzo)
│       │   ├── codec/Codec.java            # JSON/CBOR via Jackson (switch runtime)
│       │   └── model/                       # POJO: Telemetry, Device, Allocation, ActuatorState
│       └── resources/config.yaml
├── db/
│   └── schema.sql                 # DDL (§4.4)
├── grafana/
│   └── dashboard.json             # export pannelli
├── experiments/
│   ├── scenario1_congestion/      # config Cooja + script di run + risultati CSV
│   └── scenario2_failure/
└── docs/
    ├── report.md                  # bozza report ≤10 pagine
    └── demo_script.md             # scaletta 15 min
```

---

## 3 · Pre-requisiti e ambiente (Fase 0)

| # | Task | Deliverable | Done quando |
|---|---|---|---|
| ✅ 0.1 | Installare Contiki-NG + toolchain, avviare Cooja, compilare un mote `cooja` | ambiente funzionante | mote `prosumer` builda e stampa su serial in Cooja (vedi 1.4) |
| ✅ 0.2 | Border router + `tunslip6`: raggiungere un nodo dall'host via IPv6 | `ping6 fd00::202:2:2:2` (indirizzo reale del BR) | tunnel `fd00::/64` attivo, MQTT mote→host funziona (vedi 1.4) |
| ✅ 0.3 | Mosquitto installato; test pub/sub da CLI host | broker attivo | `mosquitto_sub`/`pub` ok su `::1`; broker riceve la telemetria del mote |
| ✅ 0.3b | JDK 17 + Maven installati; scheletro progetto `cloud/` che compila (`mvn -q compile`) con le dipendenze Paho/Californium/Jackson/Connector-J/picocli | build vuota OK | `mvn package` genera il jar |
| ✅ 0.4 | MySQL up, schema applicato (`schema.sql`) | DB pronto | 4 tabelle esistono (DB `comunita`, utente `comunita`) |
| ✅ 0.5 | Grafana up, datasource MySQL collegato | datasource OK | **validato**: `grafana/docker-compose.yml`, datasource MySQL `host.docker.internal:3306` con **Session timezone = UTC**; il pannello net-load ritorna righe |
| ✅ 0.6 | Repo Git inizializzato con struttura §2, `README` scheletro | repo condiviso | entrambi pushano |

**Criterio di uscita Fase 0:** un nodo in Cooja è raggiungibile via IPv6 dall'host, il broker e il DB rispondono, Grafana legge MySQL.

---

## 4 · Specifiche tecniche di riferimento

Queste specifiche sono il "contratto" condiviso fra A e B: si fissano **ora** per lavorare in parallelo senza incollare i due lati a fatica.

### 4.1 Topic MQTT

| Topic | Direzione | Payload (JSON di default) | Note |
|---|---|---|---|
| `community/registry` | nodo → cloud | `{"node":<assegnato>,"type":"prosumer","cap_kwp":1.68,"res":["/surplus","/soc","/allocate","/source"],"proto":["mqtt","coap"]}` | secondo canale di registrazione (MQTT), dopo aver ottenuto l'id via CoAP. **Fase 3.9**: l'id è **assegnato dalla cloud** alla registrazione **CoAP** (`POST /registry`, ritornato nella risposta); il `node` nella *richiesta* è ignorato (la cloud assegna per IID del source address). Il nodo qui lo ri-annuncia col valore assegnato |
| `community/<id>/telemetry` | nodo → cloud | `{"node":1,"ts":<sim>,"gen":0.42,"cons":0.31,"net":-0.11,"soc":0.65,"cls":"surplus","seq":102,"day":1}` | periodica. **Modello batteria**: `net` = **residuo dopo la batteria locale** (= net-load presentato a comunità/rete; `gen`/`cons` restano grezzi); `soc` è lo stato di carica **reale** (non più placeholder); `day` = 1 di giorno (06–20), 0 di notte. La cloud ignora i campi extra (`@JsonIgnoreProperties`) |
| `community/<id>/status` | cloud → nodo | `{"get_from":3,"get_from_addr":"fd00::...","amount":0.2,"source":"community"}` | **canale di comando del matching** (Fase 3): la cloud istruisce il richiedente su *chi* contattare (`get_from`=id, `get_from_addr`=indirizzo IPv6 **reale** del donatore, appreso dalla registrazione CoAP) e *quanto*; il nodo esegue `GET /surplus`+`POST /allocate` verso quell'indirizzo. **QoS 0** (vedi nota sotto) |
| `community/slot`, `community/filter` | cloud → nodi | `{"slot_ms":N}` / `{"on":0\|1}` | broadcast, leve adattive Fase 4 (data rate / filtering on-node). `retain` per riconsegna ai nodi che si ri-sottoscrivono. **QoS 0** |

> **QoS dei comandi cloud→nodo = 0** (`status`/`slot`/`filter`). Il client MQTT di Contiki-NG **non gestisce i PUBLISH in ingresso con QoS>0** (`os/net/app-layer/mqtt/mqtt.c`: *"incoming PUBLISH with QoS > 0, not supported atm!"* → niente PUBACK e parser disallineato sul packet-id → il nodo scarta il comando). Affidabilità a livello applicativo: ripubblicazione a ogni control loop (status), `retain` (slot/filter), watchdog di fallback. *(Storico: il topic `community/price` per l'innesco del burst è stato rimosso — la congestione si induce con `set-slot`.)*

`seq` è un **contatore monotòno per nodo** (riparte da 0 al boot) → base per il PDR.

### 4.2 Risorse CoAP

**Sul nodo (server):**

| Risorsa | Metodo | Semantica | Tipo |
|---|---|---|---|
| `/surplus` | GET | surplus previsto/corrente in kWh (`>0` offre, `<0` chiede) | Observable |
| `/soc` | GET | stato di carica batteria `[0..1]` | normale |
| `/allocate` | POST | richiesta/conferma scambio: `{"from":3,"to":1,"amount":0.2}` | **CON** |
| `/source` | PUT | imposta sorgente: `{"source":"grid|community|battery"}` → LED | **CON** |
| `/neighbors` | GET | diagnostica: serializza la neighbor table IPv6/RPL del nodo, una riga per vicino `<indirizzo> <stato_NDP>`. Sola lettura | normale |

**Sulla cloud (server):**

| Risorsa | Metodo | Semantica |
|---|---|---|
| `/registry` | POST | registrazione nodo **+ assegnazione id** (Fase 3.9): la cloud assegna l'id dall'IID del source address (idempotente) e lo **ritorna** nel body della risposta `2.01` (text/plain). Canale di bootstrap dell'identità: il nodo lo usa per costruire topic/serie dati prima di MQTT |

Il requisito "**CoAP sia server sia client**" è soddisfatto: ogni nodo *espone* `/surplus,/soc,/allocate,/source* e, **su istruzione della cloud** (`community/<id>/status`, vedi §4.1 e le decisioni di Fase 3), *interroga* il `/surplus` di un vicino e ne invoca `/allocate` — il nodo resta quindi **client CoAP**. La cloud è client verso gli attuatori e server su `/registry`.

### 4.3 Schema messaggi e encoding

- **JSON** di default (leggibilità/debug).
- **CBOR** (`jackson-dataformat-cbor` lato cloud, encoder compatto lato nodo) attivato sotto congestione: stesse chiavi, ~40–60% in meno di byte. La selezione è runtime (header/flag o Content-Format CoAP `60` per CBOR vs `50` per JSON).
- Mantenere chiavi corte e stabili (`net`, `gen`, `cons`, `soc`, `seq`) per non riscrivere il parser quando si passa a CBOR.

### 4.4 Schema database (DDL minimo)

```sql
-- db/schema.sql
CREATE TABLE devices (
  id            INT PRIMARY KEY,
  type          VARCHAR(32),         -- prosumer / sensor / actuator
  protocol      VARCHAR(16),         -- mqtt / coap / both
  resource      VARCHAR(64),         -- topic o path CoAP
  cap_kwp       FLOAT,
  registered_at DATETIME DEFAULT CURRENT_TIMESTAMP
);

CREATE TABLE measurements (
  id        BIGINT AUTO_INCREMENT PRIMARY KEY,
  node      INT,
  ts        DATETIME,                -- UTC, ora di arrivo lato cloud (UTC_TIMESTAMP())
  gen       FLOAT,                   -- generazione PV (GG)
  cons      FLOAT,                   -- consumo (GC+CL)
  net_load  FLOAT,                   -- cons - gen
  soc       FLOAT,
  seq       INT,                     -- per il PDR
  INDEX (node, ts)
);

CREATE TABLE actuators (
  node          INT,
  source        VARCHAR(16),         -- grid / community / battery
  led           VARCHAR(16),         -- colore/stato LED corrente
  last_cmd      VARCHAR(64),
  updated_at    DATETIME DEFAULT CURRENT_TIMESTAMP,
  PRIMARY KEY (node)
);

CREATE TABLE metrics (
  id          BIGINT AUTO_INCREMENT PRIMARY KEY,
  ts          DATETIME,
  scenario    VARCHAR(32),           -- baseline / congestion / failure
  adaptive    BOOLEAN,               -- con/senza adattamento
  latency_ms  FLOAT,                 -- RTT CoAP CON medio nel campione
  pdr         FLOAT,                 -- packet delivery ratio
  msg_rate    FLOAT,                 -- messaggi/sec ricevuti
  self_cons   FLOAT,                 -- self-consumption comunità
  grid_import FLOAT,                 -- import dalla rete
  INDEX (scenario, adaptive, ts)
);
```

### 4.5 Pipeline dati + generazione `node_data.h`

La pipeline del recap (merge → wide→long → pivot → timestamp robusto → `net_load = GC+CL-GG` → selezione nodi) resta la base, con una **variante d'ordine per la memoria**: la selezione dei Customer avviene **PRIMA del `melt`** (`select_customers`), non dopo — altrimenti il melt espande tutti i ~300 Customer (~39M righe) e va in **OOM**. I 5 nodi sono **fissati** (`PINNED_CUSTOMERS=[157,75,24,300,3]` — **mix ricco di PV**: 3 donatori net-positivi a gennaio + 2 richiedenti) e mappati su nodo 1..5 in modo **deterministico** (`assign_nodes`, l'ordine della lista = il nodo). La **finestra** è scelta dall'arg **`--start YYYY-MM-DD`** (default `DEFAULT_START="2012-01-05"`, **estiva**: `window = common[common>=start][:n_slots]`; `--start ''` per l'inizio dell'asse comune). *Storia: la scelta precedente (Customer 1,3,299,300,6, finestra invernale 2010-07) aveva PV ≈14% del consumo → simulazione grid-dominante; il mix estivo porta il PV a ≈164% → batterie piene, scambio P2P vivo, grid in minoranza con i nodi scaglionati. Dettaglio in `docs/scelta_nodi_dataset.md`.* **In aggiunta**, `prepare.py` produce due artefatti:

1. `processed/nodes.parquet` per il training ML.
2. `firmware/prosumer/node_data.h`: per ciascun nodo, un array C di un **periodo rappresentativo** (es. 2 settimane = 672 campioni semiorari, oppure un ciclo giornaliero ripetuto se si vuole una demo più corta), accelerato in simulazione (1 slot ogni ~2 s di sim → 1 giorno ≈ 96 s).

```c
/* node_data.h (generato) — esempio */
#define N_SLOTS 672
static const float gen_n1[N_SLOTS] = { 0.0f, 0.0f, /* ... */ };
static const float cons_n1[N_SLOTS] = { 0.31f, 0.28f, /* ... */ };
/* ...n2, n3, n4... */
```

Sul nodo, un indice `slot = (slot+1) % N_SLOTS` avanza su timer; `net = cons[slot] - gen[slot]`.

---

## 5 · Machine learning a bordo

### 5.1 Obiettivo e formulazione

Prevedere il net-load del **prossimo** intervallo per decidere a bordo donatore/neutro/richiedente. Si adotta la **classificazione a 3 classi** (surplus / neutro / deficit) come target primario — più robusta da portare a bordo del forecast in kWh — tenendo la regressione come confronto nel notebook.

- **Feature (per cliente):** `lag1` (t-1), `lag48` (stesso slot ieri), `lag336` (stesso slot settimana fa), `roll6` (media 3h precedenti), `hour`, `dow`, (opz. `month`).
- **Target classe:** soglia su `net_load[t+1]`: `< -ε` → surplus, `> +ε` → deficit, altrimenti neutro (es. ε = 0.05 kWh; tarare).
- **Split temporale (mai casuale):** train fino a `2012-07-01`, test `2012-07-01 → 2013-06-30`.
- **Metriche:** accuratezza + matrice di confusione (classe); MAE/RMSE (regressione di confronto).

### 5.2 Modelli da provare nel notebook

1. **Baseline naïve:** la classe di `lag48` (persistenza stagionale giornaliera) → soglia di riferimento.
2. **Albero decisionale** (`max_depth` 4–5): buon compromesso accuratezza/portabilità → è il candidato per il porting.
3. (Confronto) **Regressione lineare/logistica** o **RandomForest** piccolo per vedere il tetto di accuratezza.

### 5.3 Porting a bordo

`export_model.py` (e `ml/train.ipynb`) convertono l'albero con **emlearn** — lo strumento del LAB 02 di
Vallati — metodo `inline` + dtype `float`, dentro `model.h`. emlearn genera una funzione autocontenuta
(solo `#include <stdint.h>`) che valuta l'albero con soli confronti:

```c
/* model.h — generato da emlearn (NON modificare a mano) */
int32_t energy_model_predict(const float *features, int32_t n);  /* features = {lag1,lag48,roll6,hour} */
/* ritorna l'indice di classe: 0 = surplus, 1 = neutro, 2 = deficit */
```

> Semplificazione di bordo accettabile: usare meno lag (es. `lag1,lag48,roll6,hour`) per non bufferizzare l'intera settimana; se si vuole `lag336`, serve un ring buffer di 336 `float` (~1.3 KB) — sostenibile sul mote `cooja`.

### 5.4 Requisito di consegna ML

Il **notebook Colab** (`ml/train.ipynb`) va **scaricato e incluso** nello zip e deve contenere il riferimento al dataset **Ausgrid** con **licenza (CC BY 3.0 AU)** e **link**. Tenerlo ordinato dall'inizio; alla fine deve generare/esportare `model.h`.

| # | Task ML | Done quando |
|---|---|---|
| ✅ 5.a | Feature engineering + split temporale | **Fatto**: `build_features` (lag1/lag48/roll6/hour) + split `2012-07-01`, riproducibile da `ml/train.ipynb` e `ml/export_model.py` |
| ✅ 5.b | Baseline + albero + confronto, metriche e confusione | **Fatto**: baseline lag48 (0.851) vs albero `max_depth=4` (0.855), `classification_report` + matrice di confusione nel notebook |
| ✅ 5.c | Export `model.h` e verifica parità Python↔C su un campione | **Fatto + ri-addestrato (2026-06-25)** sul nuovo mix estivo (157,75,24,300,3): albero `max_depth=4`, accuratezza **0.855** vs baseline lag48 **0.851**, parità Python↔C **0/262800** + on-node **0/3360** → **0 mismatch**. (A `max_depth=6` l'albero finiva sotto la baseline e perdeva la parità esatta; depth 4 è l'ottimo.) |
| ✅ 5.d | Riferimento dataset+licenza nel notebook | **Fatto**: cella con dataset Ausgrid + **CC BY 3.0 AU** + link |

---

## 6 · Implementazione per fasi (il cuore del piano)

Ogni task ha **owner**, **deliverable** e **criterio di accettazione** (Done). Le fasi seguono la roadmap del recap, esplose in passi verificabili.

### Fase 1 — Dati pronti + rete minima MQTT

| # | Task | Done quando |
|---|---|---|
| ✅ 1.1 | `prepare.py`: pipeline completa fino a `net_load`, salva parquet | parquet con colonne `Customer,timestamp,GC,CL,GG,net_load` |
| ✅ 1.2 | Generazione `node_data.h` per nodi 1–5 | header compila incluso in un nodo |
| ✅ 1.3 | App `prosumer.c` minima: legge `node_data.h`, calcola `net`, stampa su serial | log coerente in Cooja |
| ✅ 1.4 | MQTT client sul nodo: pubblica `community/<id>/telemetry` (solo JSON) | **validato end-to-end in Cooja**: BR + `tunslip6` + Mosquitto, `mosquitto_sub` riceve il payload §4.1 con `seq` crescente (guida in `docs/guida_test_1.4_mqtt.md`) |
| ✅ 1.5 | 2 nodi prosumer + border router in una simulazione Cooja `.csc` salvata | **Validato end-to-end.** `.csc` salvato (`firmware/prosumer/community-2nodes.csc`, generato dalla GUI): 2 prosumer id 1,2 (→ nodi 1,2 = Customer 157,75) via `[CONFIG_DIR]/prosumer.c` + BR stock id 3 via `[CONTIKI_DIR]/.../border-router.c` + `SerialSocketServer` `mote_arg=2` porta 60001 `bound` (riproducibile alla riapertura). Run: `tunslip6` + Mosquitto → `mosquitto_sub` riceve **entrambi** `community/1/telemetry` e `community/2/telemetry` con `seq` indipendenti e crescenti (procedura §1 in `docs/guida_test_1.4_mqtt.md`) |
| ✅ 1.6 | `MqttIngest` (Paho): sub telemetria → insert JDBC in `measurements` | **Validato end-to-end.** `cloud/`: `MqttIngest` (sub `community/+/telemetry`) + `Db` (HikariCP, `INSERT ... VALUES(?,UTC_TIMESTAMP(),...)`) + POJO `Telemetry` (Jackson) + `Config` (SnakeYAML); `App` avvia l'ingest. Run: jar + Mosquitto + MySQL → `mosquitto_pub` di 4 telemetrie (2 nodi) → 4 righe in `measurements` (`net_load`/`seq` corretti); payload malformato scartato senza crash |
| ✅ 1.7 | Pannello Grafana "net-load per nodo" (sanity check) | **Validato end-to-end**: due curve (una per nodo) sul flusso reale mote→MQTT→cloud→MySQL→Grafana. `grafana/docker-compose.yml` + datasource/pannello creati nella UI; export `grafana/dashboard.json` **ancora da committare**. Gotcha: `ts` in UTC + datasource Session timezone=UTC; Format=Time series; Connect null values=Always. Guida `docs/guida_test_1.7_grafana.md` |

**Milestone M1** ✅ **raggiunta:** due nodi pubblicano telemetria reale Ausgrid via MQTT, la cloud la persiste in MySQL, Grafana la mostra (pannello net-load per nodo). Residuo: committare l'export `grafana/dashboard.json`.

### Fase 2 — CoAP server/client + registrazione dinamica

| #     | Task                                                                                      | Done quando                            |
| -------| -------------------------------------------------------------------------------------------| ----------------------------------------|
| ✅ 2.1 | Risorse CoAP server sul nodo: `/surplus`, `/soc` (GET)                                    | **Build OK** (`res-surplus.c`/`res-soc.c`, `make TARGET=cooja` linka `prosumer.cooja`); `coap GET` da host = test runtime da spuntare in Cooja |
| ✅ 2.2 | Risorsa `/allocate` (POST, CON) e `/source` (PUT, CON) + handler LED                      | **Build OK** (`res-allocate.c`/`res-source.c`, `/source`→`leds_set`: grid=RED/community=GREEN/battery=YELLOW); POST/PUT + LED = test runtime da spuntare in Cooja |
| ✅ 2.3 | CoAP client sul nodo: in deficit fa `GET /surplus` di un vicino e `POST /allocate`        | **Build OK.** `negotiate_process` in `prosumer.c` (secondo process): innescato (autonomo) dalla **previsione ML** di deficit (`g_pred_cls==ML_DEFICIT`, §3.6), oppure cloud-directed da `status`. Itera la **neighbor table IPv6/RPL** (snapshot, salta il default router), `GET /surplus` (CON) via `COAP_BLOCKING_REQUEST`; al primo con surplus>0 fa `POST /allocate` (CON) `from&to&amount=min(deficit,surplus)`. Endpoint peer = mio prefisso /64 + IID del vicino (`peer_global_from_nbr`, portabile nRF52840). Test runtime fra 2 nodi da spuntare in Cooja |
| ✅ 2.4 | Registrazione MQTT: publish su `community/registry` al boot                               | **Build OK.** `publish_registry()` pubblica una volta al primo `mqtt_ready` su `community/registry` il payload §4.1 (`node,type,cap_kwp,res,proto`); flag `registered`. Validazione end-to-end col logging cloud arriva con 2.6 (`MqttIngest` registry → `devices`) |
| ✅ 2.5 | Registrazione CoAP: nodo fa `POST /registry` (client) verso la cloud                      | **Build OK.** `register_process` in `prosumer.c` (terzo process): one-shot al boot (svegliato da `process_poll` accanto alla registrazione MQTT, quando `mqtt_ready`). Endpoint cloud `coap://[fd00::1]:5683` (Californium lato tun, §1.3) via `coap_endpoint_parse`; `POST /registry` (CON) con lo **stesso** payload §4.1 (`build_registry_json`, condiviso con MQTT 2.4). Test runtime (mirror CoAP ricevuto lato cloud) da spuntare con `RegistryResource` (2.6) |
| ✅ 2.6 | `RegistryResource` (Californium `CoapServer`) + `MqttIngest` registry → tabella `devices` | **Build OK** (`mvn compile`). Directory `devices` popolata da **entrambi** i canali: `MqttIngest` sub anche `community/registry` → `Db.upsertDevice`; `RegistryResource` (CoapServer Californium su `coap.bind_address`=`fd00::1:5683`, `handlePOST`) → stesso upsert. POJO `model/Device`, upsert **idempotente** `ON DUPLICATE KEY` su `id` (i due canali colpiscono la stessa riga); `proto[]`→`protocol` (both/mqtt/coap), `res[]`→`resource` CSV. `App` avvia il CoapServer + shutdown. Test runtime (`devices` popolata per 1–4 con tun up) da spuntare |
| ✅ 2.7 | `Observe` su `/surplus` (notifica al variare oltre soglia)                                | **Build OK + validato a runtime in Cooja (sim 4 prosumer + BR).** `res-surplus.c` → `EVENT_RESOURCE` con attributo `obs` + `res_event_handler` (`coap_notify_observers`), stile esempio `res-event`. `prosumer.c`: `notify_surplus_observers()` a ogni slot fa `res_surplus.trigger()` **push-on-delta** (solo se il surplus varia oltre `SURPLUS_OBS_DELTA_WH`=50 Wh). Provato con `coap-client -m get -L 17 -s 120 'coap://[<nodo>]/surplus'` → risposta `2.05` + notifiche push. **Gotcha runtime** (in `docs/guida_test_2.7_observe.md`): (1) collisione prefisso `fd00::/64` con la LAN → host-route `/128` su `utun11` (o prefisso `fd11::/64`); (2) `coap-client` richiede `-L 17` (libcoap manda `Request-Tag` RFC 9175 → Contiki risponde `4.00`); (3) URL tra apici (glob zsh); (4) Observe richiede Mosquitto su (loop di slot a `MQTT_EVENT_CONNECTED`) |

**Milestone M2** ✅ **(codice + build OK; runtime: 2.7 Observe e GET `/surplus` validati):** ogni nodo è server **e** client CoAP, si registra dinamicamente su **entrambi** i protocolli, la directory `devices` si popola da sola, `/surplus` è Observable. Residui runtime: negoziazione 2.3 fra 2 nodi, popolamento `devices` 2.6 lato cloud.

### Fase 3 — Control logic closed-loop + CLI + ML a bordo

**Decisioni di architettura (congelate — non re-litigare).** Spiegazione estesa in `spiegazione.md` §10.

- **Matching solo nella cloud.** La `ControlLogic` ha la vista globale (`measurements`) e fa un **greedy**:
  donatori ordinati per surplus DESC, richiedenti per deficit DESC, alloca `min(S,D)` finché copre (supporta
  **più donatori per richiedente**). *Niente ricerca "ottima"*: con pochi nodi (5) è over-engineering non richiesto.
- **Nodo esecutore-client, non più decisore autonomo (✅ implementato).** La cloud istruisce il richiedente
  via `community/<id>/status` (*chi* contattare con `get_from_addr`, *quanto*); **il nodo esegue**
  `GET /surplus`+`POST /allocate` verso il donatore → resta **client CoAP**. Il `negotiate_process` (2.3)
  non si butta: ora ha **due trigger** — ricezione di `community/<id>/status` (cloud-directed) e, come
  fallback, `last_net_wh>EPS` autonomo dopo il watchdog.
- **Backstop rete.** Deficit residuo non coperto dalla comunità → `PUT /source="grid"` (LED rosso) =
  `grid_import` in `metrics`. Non è un fallimento: è la metrica "buona" da minimizzare.
- **CLI minima** (soddisfa "input utente"): `set-policy <fairness|soc>` (cambia l'ordinamento del matching),
  `set-slot <ms>` (cambia il data rate dei nodi → innesca/regola la congestione),
  `set-adaptive <rate|filter|all> <on|off>` (accende le leve adattive Fase 4),
  `status` (read-only), `neighbors <id>` (diagnostica: GET CoAP `/neighbors` al nodo → ne stampa la
  neighbor table con indirizzo/stato; l'id del vicino è annotato dalla cloud via reverse-lookup per IID).
- **Bottone = toggle islanding** (override locale, **toggle a scatto sulla pressione**): il nodo si
  isola da comunità e rete e gira su PV+batteria, forza il LED (giallo se la batteria regge, **spento**
  al blackout). **Isolamento completo** (così gli altri nodi smettono di prendere energia da lui): la
  telemetria presenta **`net=0`** (neutro → la cloud non lo abbina, niente flag dedicato), **`/surplus`=0**,
  e **`/allocate`/`/source` rifiutano con 5.03**; la P2P in uscita è sospesa (`!g_override`). Visivo per
  la demo + aggancio allo scenario "guasto".
- **Tradeoff noto (✅ risolto):** centralizzare perderebbe resilienza se la cloud è giù → implementato un
  **watchdog** sul nodo: se non arriva `status` entro `WATCHDOG_SLOTS` slot ed è in deficit, riattiva la
  logica 2.3 come **fallback P2P autonomo** (meglio dei due mondi; base per lo scenario "guasto" Fase 4).

| #     | Task                                                                                                                                                              | Done quando                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                 |                                          |                                                                                                                                                                                                                                                                                                                                                                         |
| -------| -------------------------------------------------------------------------------------------------------------------------------------------------------------------| -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------| ------------------------------------------| -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| ✅ 3.1 | `ControlLogic.java`: partiziona donatori/richiedenti, **greedy** `min(S,D)` multi-donatore (ordine per surplus/deficit)                                           | **Fatto**: metodo puro `match(List<NodeState>)→List<Allocation>`; `ControlLogicTest` (`mvn test`)                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                           |                                          |                                                                                                                                                                                                                                                                                                                                                                         |
| ✅ 3.2 | Politica di priorità commutabile (`enum Policy {FAIRNESS,RECIPROCITY,SOC}`): `FAIRNESS`=deficit DESC, `SOC`=batteria più scarica; `setPolicy()` su `ControlLogic` | **Fatto**: `NodeState` += `soc`; test `policyCambiaAllocazione` (stesso input, FAIRNESS vs SOC → `to` diverso). RECIPROCITY placeholder = FAIRNESS                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                          |                                          |                                                                                                                                                                                                                                                                                                                                                                         |
| ✅ 3.3 | Invio comandi: `community/<id>/status` (→ il **nodo** fa `GET /surplus`+`POST /allocate`) + `PUT /source` agli attuatori                                          | **Build OK** (runtime LED da fare): `coap/CommandClient` (Californium PUT /source), `MqttIngest.publishStatus` (`community/<id>/status`), `control/Dispatcher` (orchestra), `ControlLogic.decideSources` puro (servito→community/scoperto→grid, testato). Loop che chiama dispatch = 3.7                                                                                                                                                                                                                                                                                                                                                                    |                                          |                                                                                                                                                                                                                                                                                                                                                                         |
| ✅ 3.4 | Persistenza: `Db.upsertActuator` aggiorna `actuators` (sorgente/LED) ad ogni ciclo (`measurements` già da ingest; `metrics` → Fase 4)                             | **Build OK** (runtime DB da fare): upsert su `node` (PK), `led` da sorgente, `updated_at` UTC; lettura stato `Db.latestStates` con filtro stale                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |                                          |                                                                                                                                                                                                                                                                                                                                                                         |
| ✅ 3.5 | `Cli.java` (picocli): `set-policy <fairness\                                                                                                                      | soc\                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                        | reciprocity>`, `set-slot <ms>`, `set-adaptive`, `status` | **Fatto**: CLI su stdin nel processo cloud (thread daemon in `App`), condivide `ControlLogic`/`MqttIngest`/`Db` vivi → effetto live. `set-policy` cambia l'ordinamento del matching, `set-slot` cambia il data rate (congestione), `set-adaptive <rate\|filter\|all>` accende le leve adattive Fase 4, `status` legge `Db.latestStates`. *(`set-price` e `set-scenario` rimossi 2026-06-26: prezzo non usato, scenario unico.)* Build Java OK (`mvn package`) |
| ✅ 3.6 | Integrazione `model.h` nel nodo: la **classe** è decisa a bordo **e la decisione muove un'azione**                                                                  | **Fatto**: `ml/export_model.py` + `ml/train.ipynb` (Colab) addestrano un albero `max_depth=4` (feature `lag1/lag48/roll6/hour`, split temporale 2012-07-01) → `model.h` **via emlearn** (LAB 02, metodo inline/float); `prosumer.c` calcola le feature da `node_data.h`, `cls = class_name(energy_model_predict(feat,4))` (sostituisce la soglia) **e usa la previsione per DECIDERE**: `g_pred_cls==ML_DEFICIT` → **negoziazione anticipata** in regime autonomo (innesco dalla previsione, non dal dato misurato; quantità da `forecast_deficit_wh`/lag48). Chiude il bando *"forecasting … and making a decision … on the IoT device"*. **Parità Python↔C 0/262800**; feature di bordo **0 mismatch su 3360 slot**; logica decisionale verificata offline (gating + frequenza deficit per nodo); albero 0.855 vs baseline 0.851                                                                                                                                                                                               |                                          |                                                                                                                                                                                                                                                                                                                                                                         |
| ✅ 3.7 | Loop end-to-end: `ControlLoop` (read `latestStates` → `match`+`decideSources` → `Dispatcher` → `upsertActuator`) schedulato in `App` (`control.loop_period_s`)    | **Build OK** (runtime end-to-end da fare): `ScheduledExecutorService`, `run()` non propaga eccezioni; `Dispatcher`/`CommandClient` ora **cablati**. Resta da osservare un giro reale in Cooja (LED)                                                                                                                                                                                                                                                                                                                                                                                                                                                         |                                          |                                                                                                                                                                                                                                                                                                                                                                         |
| ✅ 3.8 | **Reazione del nodo a `community/<id>/status`** (flusso cloud-directed) + **watchdog** di fallback autonomo                                                       | **Fatto** (parsing validato su host; runtime Cooja da spuntare): cloud — `coap/RegistryResource` impara l'IPv6 reale dal `POST /registry` (`coap/NodeAddressRegistry`), `Dispatcher`/`MqttIngest.publishStatus` inviano `get_from_addr`; nodo — `prosumer.c` si sottoscrive a `status`, fa `parse_status` e negozia verso il donatore (`negotiate_process` dual-mode), watchdog `slots_since_status>WATCHDOG_SLOTS` → fallback 2.3. Contratto §4.1 aggiornato (`get_from_addr`). Guida: `docs/guida_test_2.3_3.5_3.6.md`                                                                                                                                    |                                          |                                                                                                                                                                                                                                                                                                                                                                         |
| ✅ 3.9 | **Id dinamico assegnato dalla cloud** (firmware unico per qualsiasi N) + `PUT /source` all'indirizzo reale                                                        | **Build OK** (`mvn package` + `make TARGET=cooja`; runtime Cooja da spuntare): l'id non è più `(node_id-1)%N_NODES` (collideva su nRF52840 → flapping MQTT) ma **assegnato dalla cloud** al `POST /registry` (`coap/IdAllocator` idempotente `IID→id`, ritornato nel body `2.01`); nodo con boot riordinato (CoAP register → id in RAM → MQTT), `register_process` a loop con backoff, ri-registrazione su silenzio cloud; `CommandClient`/`Dispatcher` usano l'indirizzo reale dal `NodeAddressRegistry`. Contratto §4.1 evoluto (id nella risposta). Dettaglio: `docs/design_id_dinamico.md`. **Dataset**: adottato il mix estivo PV-ricco (157,75,24,300,3) → `N_NODES=5` con 3 donatori, scambi attivi (`docs/scelta_nodi_dataset.md`) |                                          |                                                                                                                                                                                                                                                                                                                                                                         |

**Milestone M3** 🟢 **(validata sul campo, lato cloud + nodo):** anello closed-loop cablato — `ControlLogic` (match greedy + policy + sorgenti) → `Dispatcher` (status MQTT + `PUT /source`) → `Db.upsertActuator`, schedulato in `App` (`ControlLoop`); **CLI** (3.5 ✅), **ML a bordo che decide** `model.h` (3.6 ✅, previsione → **negoziazione anticipata**), **reazione del nodo a `community/<id>/status`** (3.8 ✅, flusso cloud-directed + watchdog) e **bottone** (override/islanding ✅). **Validata su hardware reale (2026-06-23):** 5 prosumer registrati con id dinamici, telemetria con `cls` dal modello, matching cloud che pubblica `status` con l'**IPv6 reale** del donatore. **Restano** per la chiusura formale: la verifica visiva diretta di LED/`actuators` + negoziazione P2P 2.3 (+ anticipata ML) + bottone, più la stabilità radio dei nodi marginali. Guida runtime: `docs/guida_test_2.3_3.5_3.6.md`, hardware: `docs/guida_test_hardware_dongle.md`.

### Fase 4 — Stress test + meccanismi adattivi + Grafana

Dettaglio in §7–§8. Output: 4 run (2 scenari × con/senza adattamento) con metriche salvate e pannelli a curve sovrapposte.

| # | Task | Done quando |
|---|---|---|
| ❌ 4.1 | Scenario 1 (congestione) riproducibile + misura latenza/PDR/msg-rate | run baseline registrato in `metrics` |
| ❌ 4.2 | Meccanismo adattivo 1 (rate dinamico/send-on-delta + CBOR) | run "con adattamento" registrato |
| ❌ 4.3 | Scenario 2 (guasto/intermittenza) riproducibile + rilevamento guasto | nodo spento → cloud lo marca stale |
| 🟡 4.4 | Meccanismo adattivo 2 = **filtering/aggregation a bordo** (`community/filter`: send-on-delta + payload compatto + aggregazione gen/cons + sweep P2P off) | **codice fatto** (firmware + cloud), run con/senza da registrare |
| ❌ 4.5 | Pannelli Grafana finali con le due curve (con/senza) per ogni metrica | dashboard completa esportata |

**Milestone M4:** entrambi gli adattamenti dimostrano un miglioramento misurabile e visibile in Grafana.

### Fase 5 — Rifiniture, report, demo

| # | Task | Done quando |
|---|---|---|
| ❌ 5.1 | Report ≤10 pagine (implementazione + caso d'uso + scelte motivate) | PDF ≤10 pagine |
| ❌ 5.2 | Pulizia codice, `README` riproducibile da zero | un terzo lo lancia seguendo il README |
| ❌ 5.3 | Scaletta demo 15 min provata 2 volte a cronometro | demo entro 15 min |
| ❌ 5.4 | Zip finale (codice + notebook + dashboard) e checklist §13 | tutti i requisiti verdi |

**Milestone M5 (consegna):** zip + report + notebook caricati **≥4 giorni** prima dell'esame.

---

## 7 · Stress test e meccanismi adattivi (metodologia)

### 7.1 Definizione delle metriche (come si misurano in Cooja)

- **Latenza** — misurata come **RTT del CoAP CON** lato cloud (orologio host unico): `t_risposta - t_richiesta` sull'handshake `/allocate` — in Java, `System.nanoTime()` attorno alla `CoapClient.advanced(request)` di Californium. Onesto e non ambiguo (evita il confronto fra clock del mote e dell'host). Per MQTT si riportano **inter-arrivo** e jitter, non una latenza one-way assoluta.
- **PDR (Packet Delivery Ratio)** — **seq-based**: `ricevuti / (ricevuti + persi)`, con i persi dai **gap di `seq`** (che avanza solo sugli slot **voluti** → la soppressione del filter non conta come perdita). Aggregato sulla comunità nel campione. È la consegna **reale** del canale; il calo del numero di messaggi per throttle/filter si legge invece su `msg_rate`. *(Storico: prima era expected-based `ricevuti/attesi`, rimosso perché duplicava `msg_rate` e penalizzava il filter.)*
- **Messaggi/sec** — conteggio messaggi ricevuti dalla Cloud App per finestra temporale.
- **Self-consumption comunità** — per slot: `energia_abbinata_internamente / generazione_totale` (o sul consumo; fissare e dichiarare). `abbinata = min(Σsurplus, Σdeficit)`.
- **Import dalla rete** — deficit residuo non coperto dalla comunità.

Salvare ogni campione in `metrics` con `scenario` e `adaptive` (booleano) → query Grafana a due serie.

### 7.2 Scenario 1 — Congestione di rete

- **Come indurla:** alzare il rate di telemetria via `set-slot <ms>` (CLI → `community/slot`, default 2000 → es. 500 = 4× il traffico, **sincronizzato** su tutti i nodi); oppure l'accensione **simultanea** dei dongle (join storm, vedi sotto). Opzionale: ridurre la banda/aumentare i nodi.
- **Cosa si osserva senza adattamento:** msg/sec esplode, PDR cala, latenza dell'handshake CoAP sale.
- **Meccanismo adattivo 1 (rate dinamico + send-on-delta + CBOR):**
  - i nodi **stabili** (bassa varianza recente di `net`) diradano la telemetria (intervallo ×k);
  - i nodi **vicini a una transizione** surplus↔deficit la infittiscono (÷k);
  - in alternativa/aggiunta **send-on-delta**: pubblica solo se `|net - net_inviato| > δ` oppure se cambia la classe, con heartbeat minimo;
  - sotto congestione si passa a **CBOR** per ridurre i byte.
- **Atteso con adattamento:** msg/sec e congestione scendono, PDR recupera, mentre la **qualità della decisione** (self-consumption / correttezza del matching) resta vicina alla baseline senza stress.
- **Variante reale già osservata + meccanismo già in firmware (2026-06-24):** all'accensione **simultanea** dei dongle la congestione si concentra al *join* (join storm RPL + handshake TCP/MQTT contemporanei sul canale 802.15.4 e sul BR unico) → i nodi marginali restano `mqtt=0` (buffer TCP incastrato, vedi gotcha hardware nella sezione "Stato di avanzamento"). Mitigazione **implementata in `prosumer.c`**: **backoff esponenziale + jitter sul connect** (handshake de-correlati tra nodi, retry auto-spaziati) + **watchdog MQTT** (`mqtt_disconnect`→reconnect dopo N slot di `non pronto` per sbloccare il buffer). È un meccanismo adattivo concreto per questo scenario, da valutare **con/senza** (PDR dai `seq`, n. messaggi, tempo all'aggancio di tutti i nodi).

### 7.3 Scenario 2 — Guasto / intermittenza

- **Come indurlo:** spegnere/rimuovere un mote in Cooja; introdurre perdita radio (UDGM con success ratio < 1, o DGRM); ritardare/scartare messaggi; trasmissioni intermittenti.
- **Rilevamento guasto:** la cloud marca un nodo **stale** se non riceve telemetria per `> timeout` (es. 3× intervallo atteso) o se `GET /surplus` va in timeout.
- **Risposta al guasto (degradazione control logic):**
  - escludi i nodi stale dal matching (già nel control loop via `Db.latestStates`/`control.stale_timeout_s`); per un **donatore stale** usa l'ultimo surplus noto **scontato/decaduto** (allocazione conservativa) e **ri-prioritizza** i nodi rimasti;
  - gli handshake di allocazione viaggiano in **CoAP CON** (confirmable) per non perdersi (è la modalità fissa dopo la rimozione del CON→NON).
  - *Nota:* i **due meccanismi adattivi** del progetto sono **#1 = rate** (backoff/jitter/watchdog + auto-revert slot) e **#2 = filtering/aggregation a bordo** (§7.2 / "Stato di avanzamento"); questo blocco è la **risposta al guasto**, non un terzo adattivo.
- **Atteso con adattamento:** dopo la caduta, la self-consumption **degrada con grazia** e recupera; i comandi verso nodi morti calano a ~0. **Senza** adattamento: il sistema continua ad allocare verso il nodo morto, l'energia non abbinata schizza e la self-consumption crolla/oscilla.

### 7.4 Protocollo sperimentale

Per **ciascun** meccanismo: stesso scenario, stessa durata, stesso seed Cooja, **una run senza** e **una con** adattamento. Salvare i CSV in `experiments/scenarioX/` e i campioni in `metrics`. Riportare le due curve sovrapposte.

---

## 8 · Grafana

- **Datasource:** MySQL (tabelle `measurements`, `metrics`, `actuators`).
- **Variabili dashboard:** scenario unico (variabile `$scenario` rimossa); le serie si separano per **modalità adattiva** (`adaptive_rate`/`adaptive_coap` → `nessun adattamento`/`solo frame-rate`/`solo filter`/`rate + filter`).

| Pannello | Query (concetto) | Tipo |
|---|---|---|
| Net-load per nodo | `measurements` per `node` nel tempo | time series |
| Self-consumption comunità (con vs senza) | `metrics.self_cons` raggruppato per `adaptive` | time series, 2 serie |
| Import dalla rete | `metrics.grid_import` per `adaptive` | time series |
| Latenza CoAP CON | `metrics.latency_ms` per `adaptive` | time series |
| PDR | `metrics.pdr` per `adaptive` | time series / gauge |
| Messaggi/sec | `metrics.msg_rate` per `adaptive` | time series |
| Sorgente attiva per nodo | `actuators.source` | state timeline |

Esportare il JSON in `grafana/dashboard.json` per la consegna.

---

## 9 · Divisione del lavoro (matrice operativa)

Coerente col recap, raffinata in proprietà di componente. *Coppia* = pair-programming consigliato sui punti di integrazione.

| Area | Persona A | Persona B | Integrazione (coppia) |
|---|---|---|---|
| Nodi & protocolli | Nodi Cooja, MQTT (telemetria + topic registrazione), border router | CoAP server/client (risorse, registrazione, Observe), bottone/LED | M2: registrazione su due protocolli |
| Dati & ML | — | Pipeline Ausgrid + feature + training Colab + `model.h` | 3.6: porting modello a bordo |
| Cloud & DB | Cloud App (Java), control logic + CLI | `MqttIngest`, `RegistryResource`, directory/attuatori, schema DB | M3: loop closed-loop |
| Stress & UI | Scenario 1 + meccanismo adattivo 1 | Scenario 2 + meccanismo adattivo 2 + pannelli Grafana | M4: confronto con/senza |

---

## 10 · Roadmap settimanale (indicativa, 7 settimane)

| Settimana | Focus | Milestone |
|---|---|---|
| 1 | Fase 0 (ambiente) + 1.1–1.3 (dati + nodo minimo) | ambiente OK |
| 2 | Fine Fase 1 (MQTT end-to-end, Grafana sanity) | **M1** |
| 3 | Fase 2 (CoAP server/client + registrazione) | **M2** |
| 4 | Fase 3.1–3.5 (control logic + CLI) | matching attivo |
| 5 | Fase 3.6–3.7 (ML a bordo + loop completo) | **M3** |
| 6 | Fase 4 (stress + adattivi + Grafana) | **M4** |
| 7 | Fase 5 (report + demo + zip) → consegna ≥4 gg prima | **M5** |

> Buffer: tenere ~3–4 giorni liberi nella settimana 6–7 per gli imprevisti d'integrazione (di solito border router/MQTT su IPv6).

---

## 11 · Gestione dei rischi

| Rischio                                               | Impatto | Probab. | Mitigazione                                                                                         |
| -------------------------------------------------------| ---------| ---------| -----------------------------------------------------------------------------------------------------|
| MQTT + CoAP non entrano in ROM/RAM su Sky/Z1          | alto    | alta    | usare mote **`cooja`** (nativo); annotarlo nel report                                               |
| Connettività IPv6 nodo↔host instabile (tunslip6)      | alto    | media   | fissare prefisso `fd00::/64`, script di avvio ripetibile, testare `ping6` come gate di Fase 0       |
| Misura di latenza ambigua (clock mote vs host)        | medio   | alta    | misurare **RTT CoAP CON** lato host; per MQTT riportare inter-arrivo, non one-way                   |
| Buffer `lag336` troppo pesante a bordo                | basso   | media   | ridurre le feature di bordo (`lag1,lag48,roll6,hour`); `lag336` opzionale                           |
| `Row Quality` / colonne diverse dalle note (Ago 2014) | medio   | media   | selezionare colonne **per nome**, controllare `raw.shape`, niente `skiprows` (come da recap §3)     |
| Bug "mezzanotte" sul timestamp                        | medio   | media   | timestamp da `date` + **posizione** dell'intervallo (inizio); niente localizzazione fuso (recap §4) |
| Scope creep (batteria/SoC, prezzo dinamico)           | medio   | alta    | SoC/prezzo come **opzionali**: prima il percorso surplus↔deficit, poi extra                         |
| Integrazione last-minute fra i due lati               | alto    | media   | milestone di integrazione (M2/M3) con pair-programming, non a fine progetto                         |

---

## 12 · Strategia di test e validazione

- **Pipeline dati:** assert su shape attese, `net_load` finito, timestamp monotòno per cliente, nessun NaN dopo `fillna`.
- **ML:** verifica **parità Python↔C** del modello esportato su ≥100 campioni del test set (stesse classi).
- **Nodi:** test manuali via `coap` CLI (GET/POST/PUT) e `mosquitto_sub`; LED in Cooja coerente con `/source`.
- **Cloud:** unit test (JUnit) su `ControlLogic` con casi sintetici (solo donatori, solo richiedenti, bilanciato, nodo stale).
- **End-to-end:** una run "golden" baseline salvata come riferimento; gli scenari si confrontano contro di essa.
- **Riproducibilità:** un terzo deve poter lanciare tutto seguendo il `README` (gate della Fase 5).

---

## 13 · Checklist di consegna (mappata ai requisiti)

| Requisito (bando)                        | Coperto da                                                            | Stato |
| ------------------------------------------| -----------------------------------------------------------------------| -------|
| MQTT + CoAP con scelta motivata          | entrambi i protocolli implementati e **validati su hardware** (MQTT telemetria/registrazione, CoAP server+client+Observe) + motivazione in §1.3/§4.1–4.2; sintesi nel report ❌ | 🟡     |
| CoAP server **e** client                 | `/surplus,/soc,/allocate,/source` ✅ (2.1/2.2) + `/surplus` Observable ✅ (2.7) + interrogazione vicini ✅ (client, 2.3 — **neighbor table RPL**, portabile nRF52840) + `POST /registry` ✅ (2.5) — registrazione + telemetria validate su **hardware**; LED/`PUT /source` e negoziazione P2P 2.3 da osservare a vista | 🟡     |
| Registrazione dinamica (MQTT **+** CoAP) | nodo: `POST /registry` CoAP ✅ (2.5) **+ id assegnato dalla cloud** ✅ (3.9) + `community/registry` MQTT ✅ (2.4); cloud: `RegistryResource`+`IdAllocator` + `MqttIngest` registry → `devices` ✅ (2.6/3.9) — **validata su hardware** (5 nodi, id distinti, `devices` popolata, no flapping) | 🟢     |
| ML a bordo che **decide** ✅             | `model.h` (albero) su nodo: la **previsione guida un'azione** — `g_pred_cls==ML_DEFICIT` → **negoziazione anticipata** (innesco autonomo, non più il dato misurato); `cls` in telemetria ✅ (3.6). Parità Python↔C 0/262800; **`cls` validato su hardware**; comportamento differenziato per nodo verificato offline | 🟢     |
| Closed-loop control + CLI                | closed-loop ✅ (`ControlLogic`+`Dispatcher`+`ControlLoop`, 3.1–3.4/3.7) + `Cli.java` ✅ (3.5: set-policy/set-slot/set-adaptive/status) — **closed-loop validato su hardware** (`status` col donatore reale) | 🟢     |
| 2 scenari di stress                      | congestione (§7.2) **osservata al join + mitigazione in firmware**; guasto/intermittenza (§7.3) ❌; **valutazione formale con metriche (Fase 4) ❌** | 🟡     |
| 2 meccanismi adattivi                    | meccanismo 1 (backoff+jitter+**watchdog MQTT**) **in firmware** per la congestione; meccanismo 2 (degradazione control logic) ❌; valutazione con/senza ❌ | 🟡     |
| Bottone + LED                            | LED sorgente ✅ (rosso=rete/verde=comunità/**giallo=batteria** via `led_yellow`/`leds_single_on` sul dongle); **bottone = islanding ✅** (Lab 2 `button_hal`, toggle a scatto sulla pressione → isolamento su PV+batteria, LED giallo/spento; verifica offline) — runtime sui dongle da spuntare | 🟡     |
| Encoding motivato                        | JSON↔CBOR legato alla congestione (§4.3)                              | ❌     |
| Web UI Grafana                           | pannello net-load base ✅ (1.7); dashboard con/senza adattamento (§8) ❌ | 🟡     |
| Notebook Colab + dataset                 | `ml/train.ipynb` ✅ (licenza CC BY 3.0 AU + link Ausgrid, esegue end-to-end, esporta `model.h`) + `ml/export_model.py` | ✅     |
| Documento ≤10 pagine                     | `docs/report.md` → PDF                                                | ❌     |
| Codice .zip                              | repo §2 impacchettato                                                 | ❌     |
| Consegna ≥4 giorni prima                 | M5                                                                    | ❌     |

---

## 14 · Primi 3 passi concreti (da fare adesso)

1. **Fase 0 completa** in parallelo: A fa girare border router + `ping6` di un nodo; B mette su Mosquitto + MySQL (`schema.sql`) + Grafana datasource. È il gate che sblocca tutto il resto.
2. **Congelare le interfacce** della §4 (topic, risorse, schemi, DDL) in `docs/` come contratto condiviso: da qui A e B lavorano davvero in parallelo.
3. **M1 il prima possibile:** `prepare.py` fino a `net_load` + `node_data.h`, poi 2 nodi che pubblicano via MQTT e la cloud che persiste in `measurements`. Avere un end-to-end vivo presto rende ogni passo successivo incrementale.

> Nota dal recap: dati e `net_load` sono già pronti dalla pipeline — quindi il passo naturale è rifinire le feature e addestrare la baseline in Colab **in parallelo** all'allestimento dei 2 nodi minimi in Cooja con MQTT. Da lì si aggiungono CoAP, registrazione e control logic.
