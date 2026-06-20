# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Specifiche ufficiali del progetto — `IoT Project 2026.pdf` (FA FEDE)

**`IoT Project 2026.pdf` è il bando del corso: sono le specifiche ufficiali e vincolanti del progetto (i requisiti d'esame).** In caso di dubbio o conflitto tra documenti, **fa fede questo file, sopra ogni altro**. Gerarchia delle fonti:

1. **`IoT Project 2026.pdf`** — requisiti ufficiali: *cosa* è obbligatorio per l'esame. **Massima priorità.**
2. **`Implementation_Plan_ComunitaP2P.md`** — piano operativo che *implementa* il bando: *come* (struttura §2, contratti §4, fasi §6).
3. **`file_prof/`** — codice/stile dei lab dei docenti, da usare come **base** dell'implementazione.
4. **`Recap_Progetto_IoT_ComunitaP2P.pdf`** — sintesi di dominio (non normativa).

**Requisiti obbligatori del bando (group project da 2)** — la checklist di consegna del piano (§13) deve mapparli tutti:
- **MQTT *e* CoAP** entrambi, con scelta motivata; **CoAP sia server sia client**.
- **Registrazione dinamica** dei dispositivi su **entrambi** i protocolli (directory nel DB).
- **ML a bordo** che prende decisioni autonome sul dispositivo.
- **Cloud App** che salva in **MySQL** + **control logic closed-loop** sugli attuatori.
- **Input utente** (CLI) per la logica applicativa.
- **2 scenari di stress** (congestione + guasto/intermittenza) e **2 meccanismi adattivi**, valutati con/senza adattamento (latenza, PDR, n. messaggi).
- **Bottone *e* LED** sui sensori.
- **Encoding motivato** in base al caso d'uso.
- **Web UI in Grafana** per le metriche degli stress test.
- **Notebook Colab** scaricato e incluso, con riferimento al dataset.
- **Consegna**: codice `.zip` + documento (**max 10 pagine**), **≥4 giorni prima** dell'esame.

## Stato del repository

**In sviluppo.** Lo stato dettagliato per fase è in `Implementation_Plan_ComunitaP2P.md` → sezione **"Stato di avanzamento"** (marker ✅/❌).

Fatto finora:

- **Scaffolding** completo (struttura §2), repo Git + `README.md`, `cloud/` Maven che compila (stub `App.java`), `db/schema.sql` con le 4 tabelle.
- **Fase 1.1–1.2**: `data/prepare.py` eseguito → `data/processed/nodes.parquet` (210.432 righe; colonne `Customer,node,timestamp,GC,CL,GG,net_load`) e `firmware/prosumer/node_data.h` (`N_NODES=4`, `N_SLOTS=672`, finestra 2010-07-01→07-14). Nodi = Customer **1, 3, 299, 300**. Entrambi verificati (parquet con colonne attese; header compila in C con `gcc -Wall`). **Fix memoria**: `prepare.py` ora filtra i 4 Customer **prima** del `melt` (`select_customers` + `assign_nodes`, `PINNED_CUSTOMERS=[1,3,299,300]`) → niente OOM (picco RAM ~0.9 GB), output `node_data.h` invariato (verificato byte-per-byte).
- **Fase 1.3**: `firmware/prosumer/prosumer.c` (nodo minimo: legge `node_data.h`, mappa `node_id`→indice, calcola `net` e lo logga su serial con `printf`) + `Makefile` (`TARGET=cooja`) + `project-conf.h`. Logica e accesso dati verificati su host (parità con `nodes.parquet`); build/run in Cooja richiede la toolchain Contiki-NG locale (dip. 0.1).

- **Fase 1.4** ✅ **validata end-to-end in Cooja**: client MQTT sul nodo in `firmware/prosumer/prosumer.c` (modulo `mqtt`, stile lab Vallati: macchina a stati INIT→NET_OK→CONNECTING→CONNECTED, `have_connectivity`, `mqtt_register/connect/publish` + handler eventi). Pubblica `community/<id>/telemetry` in JSON (§4.1: `node,ts,gen,cons,net,soc,cls,seq`); `seq` monotòno per il PDR; kWh a 3 decimali con aritmetica intera (no `printf` di float). `Makefile` aggiunge il modulo `mqtt`; `project-conf.h` abilita `UIP_CONF_TCP`. Catena provata: build in Cooja + border router stock + `tunslip6` (`fd00::/64`) + Mosquitto su `[fd00::1]:1883` → `mosquitto_sub` riceve `community/1/telemetry` con JSON valido e `seq` crescente (procedura completa in `docs/guida_test_1.4_mqtt.md`). `soc` è un placeholder (0.50) finché in Fase 3 non c'è la batteria. **Gotcha rete (macOS)**: Mosquitto va avviato con un listener esplicito (`listener 1883 ::`), non in default local-only; dall'host il subscriber usa `::1` (non `fd00::1`, indirizzo lato-tunnel — vedi Appendice A della guida).

- **Fase 1.5** ✅ **validata end-to-end**: simulazione Cooja a 2 nodi prosumer + border router. `.csc` salvato in `firmware/prosumer/community-2nodes.csc` (**generato dalla GUI di Cooja**, che è il suo formato di salvataggio): 2 mote prosumer id 1,2 (→ nodi logici 1,2 = Customer 1,3, topic `community/1|2/telemetry`) via `[CONFIG_DIR]/prosumer.c` + border router stock id 3 via `[CONTIKI_DIR]/examples/rpl-border-router/border-router.c` + `SerialSocketServer` `mote_arg=2` porta 60001 `bound=true` (così alla riapertura il socket per `tunslip6` si riapre da solo). Run provato: `tunslip6` + Mosquitto → `mosquitto_sub -h ::1` riceve in parallelo `community/1/telemetry` e `community/2/telemetry` con `seq` indipendenti e crescenti. Procedura §1 in `docs/guida_test_1.4_mqtt.md`. **Gotcha Serial Socket**: va aperto dal menu **Tools → Serial Socket (SERVER)** (plugin di simulazione, salvato nel `.csc`), non dal tasto destro sul mote (finestra "Mote tools", che Cooja non serializza). **Gotcha**: l'ordine di dichiarazione dei motetype fissa la numerazione dei nodi (prosumer prima → id 1,2) e l'indice `mote_arg` del Serial Socket (BR ultimo → indice 2).

- **Fase 1.6** ✅ **validata end-to-end** (+ task **0.4** ✅): Cloud App Java (`cloud/`) ingerisce la telemetria MQTT in MySQL. Nuovi file: `mqtt/MqttIngest.java` (Paho `MqttCallback`, sub `community/+/telemetry`, QoS 0), `model/Telemetry.java` (POJO §4.1, Jackson `@JsonIgnoreProperties`), `db/Db.java` (HikariCP + `INSERT INTO measurements ... VALUES(?,UTC_TIMESTAMP(),?,?,?,?,?)`), `Config.java` (SnakeYAML, nav per path); `App.java` ora avvia l'ingest + shutdown hook (non più stub). **Decisione**: `measurements.ts = UTC_TIMESTAMP()` del server DB (orologio unico lato cloud **in UTC**; lo schema ha una sola colonna DATETIME, il `ts` sim-time della telemetria non è persistito; UTC perché Grafana filtra i range in UTC — vedi gotcha fuso in Fase 1.7); `net_load = net` (già calcolato a bordo). Prova: DB `comunita`+utente `comunita`+4 tabelle, jar + Mosquitto + MySQL → `mosquitto_pub` di 4 telemetrie (nodi 1,2; seq 0,1) → 4 righe in `measurements`; payload non-JSON **scartato** (try/catch nel `messageArrived`) senza abbattere l'ingest. **Gotcha broker (host)**: il client cloud usa `tcp://[::1]:1883` (Mosquitto con listener IPv6 `::`); `localhost`→IPv4 viene **rifiutato** (connection refused), `fd00::1` è l'indirizzo lato-tunnel (per il mote). `config.yaml` aggiornato di conseguenza.

- **Fase 1.7** ✅ **validata end-to-end** (+ task **0.5** ✅): pannello Grafana "Net-load per nodo" sul flusso reale mote→MQTT→cloud→MySQL→Grafana (due curve, una per nodo, allineate al tempo reale). `grafana/docker-compose.yml` avvia Grafana 11; **niente provisioning**: datasource e dashboard si creano a mano nella UI e la dashboard si **esporta** in `grafana/dashboard.json` (artefatto §2 — **export ancora da committare**). Datasource MySQL su **`host.docker.internal:3306`** (Grafana è nel container, MySQL sull'host). Procedura completa in `docs/guida_test_1.7_grafana.md`. **Gotcha fuso orario (il più insidioso)**: `measurements.ts` ora è in **UTC** (`Db.java`: `NOW()`→`UTC_TIMESTAMP()`) e nel datasource va impostato **Session timezone = `UTC`**; senza, Grafana legge il DATETIME come ora locale e i punti finiscono ~2 h fuori dalla finestra → "no data". **Gotcha pannello**: Format query = **Time series** (non Table) per avere una serie per nodo; **Connect null values = Always** perché i due nodi pubblicano a secondi sfalsati (l'altro è null) → altrimenti la linea si spezza. **Gotcha catena**: la Cloud App (`java -jar cloud/target/cloud-0.1.0.jar`) deve essere **in esecuzione** — Grafana legge da MySQL, non da MQTT; senza l'ingest, `measurements` non si popola.

- **Fase 2.1–2.2** ✅ **(build OK, test runtime da fare)**: server CoAP sul nodo. `firmware/prosumer/resources/`: `res-surplus.c` (GET `/surplus` = gen−cons, >0 offre/<0 chiede), `res-soc.c` (GET `/soc`, placeholder 0.50), `res-allocate.c` (POST **CON** `/allocate`, body form `from&to&amount`), `res-source.c` (PUT **CON** `/source` → `leds_set`: grid=RED/community=GREEN/battery=YELLOW = **primo uso del LED**). `prosumer.c` attiva le 4 risorse (`coap_activate_resource`) e `prosumer-app.h` è l'interfaccia stato↔risorse (le `prosumer_*` vivono in `prosumer.c`). `Makefile` += `$(CONTIKI_NG_APP_LAYER_DIR)/coap` e `MODULES_REL += ./resources`; `project-conf.h` += flag CoAP (`COAP_MAX_OPEN_TRANSACTIONS`, `REST_MAX_CHUNK_SIZE`, `NBR_TABLE_CONF_MAX_NEIGHBORS`/`UIP_CONF_MAX_ROUTES`, stile Lab 7 Righetti). **Build verificata**: `make TARGET=cooja` linka `prosumer.cooja`. Manca solo il test runtime in Cooja (`coap` GET/POST/PUT da host + LED).

- **Fase 2.3–2.4** ✅ **(build OK, test runtime da fare)**: **client CoAP sul nodo** + **registrazione MQTT** in `prosumer.c`. **2.3**: secondo process `negotiate_process`, svegliato da `process_poll` quando la telemetria dello slot è in deficit (`last_net_wh > EPS_WH`). Itera i vicini `1..N_NODES` (salta sé stesso), fa `GET /surplus` (CON) via `COAP_BLOCKING_REQUEST` (`coap-blocking-api.h`) e al **primo** donatore con surplus>0 invia `POST /allocate` (CON, body form `from=<peer>&to=<me>&amount=<min(deficit,surplus)>`); poi si ferma. L'endpoint del peer è costruito da `build_peer_ep`: copia il **mio** prefisso /64 (`uip_ds6_get_global`) e sovrascrive l'IID con la convenzione Cooja `fd00::20p:p:p:p` (nessun coupling con la cloud/registry → la negoziazione è autonoma). `parse_kwh_wh` fa l'inverso di `fmt_kwh` ("S.mmm"→Wh interi). Guard `negotiating` contro la ri-entranza (i timeout su vicini assenti possono superare i 2 s di cadenza). **2.4**: `publish_registry()` pubblica **una volta** su `community/registry` (§4.1: `node,type,cap_kwp,res,proto`) al primo `mqtt_ready`, flag `registered`; `cap_kwp` è placeholder `"1.68"` (la potenza di picco per-nodo non è nei dati embeddati). **Build verificata** (`make TARGET=cooja` → `prosumer.cooja`); `project-conf.h` invariato (tabelle vicini/rotte già a 10 dalla 2.1–2.2). **Gotcha IID**: `build_peer_ep` assume l'IID Cooja `0x0200|id : id : id : id` (validato nei docs come `fd00::202:2:2:2`); se la build usasse linkaddr diversi, è un fix di una riga — il log stampa l'endpoint (`coap_endpoint_snprint`) per verificarlo a runtime. Residui: test runtime in Cooja a 2 nodi (log GET/POST della negoziazione) e ricezione registry lato cloud (arriva con 2.6, `MqttIngest` registry → `devices`).

- **Fase 2.5** ✅ **(build OK)**: **registrazione CoAP lato nodo**. Terzo process `register_process` in `prosumer.c`: one-shot al boot (svegliato da `process_poll` accanto alla registrazione MQTT 2.4, quando `mqtt_ready`). Fa `POST /registry` (CON) verso la cloud `coap://[fd00::1]:5683` (Californium lato tun) via `COAP_BLOCKING_REQUEST`, con lo **stesso** payload §4.1 della pubblicazione MQTT — JSON estratto in `build_registry_json()`, condiviso tra MQTT e CoAP. `coap_endpoint_parse` per l'endpoint cloud, `#define COAP_CLOUD_EP`. **Build verificata** (`make TARGET=cooja` → `prosumer.cooja`).

- **Fase 2.6** ✅ **(build OK, `mvn compile`)**: **`RegistryResource` (Californium) + `MqttIngest` registry → tabella `devices`**. La directory si popola da **entrambi** i canali: `MqttIngest` sottoscrive anche `community/registry` (branch per topic in `messageArrived`) e `coap/RegistryResource.java` (`CoapResource`, `handlePOST` → `2.01 CREATED`) — entrambi chiamano `Db.upsertDevice`. Nuovo POJO `model/Device.java` (§4.1). Upsert **idempotente** `INSERT ... ON DUPLICATE KEY UPDATE` su `id` (PK): i due canali colpiscono la stessa riga, niente duplicati; `proto[]`→colonna `protocol` (both/mqtt/coap, `mapProtocol`), `res[]`→`resource` CSV. `App.java` avvia un `CoapServer` Californium con endpoint esplicito su `coap.bind_address`=`fd00::1:5683` (raggiungibile dai nodi via tun) + `coap.destroy()` nello shutdown; `MqttIngest` riceve anche il `registry` topic da `config.yaml`. **Build verificata**. Residuo: test runtime (`devices` popolata per 1–4 con tun up).

- **Fase 2.7** ✅ **(build OK + Observe validato a runtime)**: **`/surplus` Observable**. `res-surplus.c` da `RESOURCE` a `EVENT_RESOURCE` (attributo `obs` + `res_event_handler` → `coap_notify_observers`), stile esempio `res-event` di Contiki-NG. `prosumer.c`: `notify_surplus_observers()` a ogni slot fa `res_surplus.trigger()` **push-on-delta** (notifica solo se il surplus varia oltre `SURPLUS_OBS_DELTA_WH`=50 Wh dall'ultimo notificato). **Validato a runtime in Cooja** (sim 4 prosumer + BR): `coap-client -m get -L 17 -s 120 'coap://[<nodo>]/surplus'` riceve risposta `2.05` + notifiche push. Procedura in `docs/guida_test_2.7_observe.md`. **Gotcha runtime (3, tutti nella guida)**: (1) **collisione prefisso `fd00::/64`** — se la LAN dell'host usa già `fd00::/64` (border router Thread/Matter, ecc.), i pacchetti verso i nodi escono su `en0` invece che nel tunnel → tutti i nodi irraggiungibili; fix: host-route `/128` su `utun11` (`sudo route add -inet6 fd00::20N:N:N:N -interface utun11`), oppure prefisso `fd11::/64`; (2) **`coap-client` richiede `-L 17`** — libcoap aggiunge `Request-Tag` (RFC 9175) che il parser CoAP di Contiki rifiuta → `4.00 Bad Request`; `-L 17` (`USE_LIBCOAP|NO_PREEMPTIVE_RTAG`) lo disattiva; (3) **zsh**: URL CoAP **tra apici** (`'coap://[...]'`), le `[...]` sono un glob. Inoltre l'Observe richiede Mosquitto su (il loop di slot che notifica parte a `MQTT_EVENT_CONNECTED`).

**Fase 2 completa (codice + build OK; M2 raggiunta lato build, runtime: 2.7 Observe + GET `/surplus` validati).** **M1 raggiunta.** Resta da committare l'export `grafana/dashboard.json`. Ancora da fare: test runtime residui di Fase 2 (negoziazione 2.3 fra 2 nodi, `devices` 2.6 lato cloud), control logic + CLI + ML a bordo (Fase 3), stress + adattivi + Grafana (Fase 4), report/demo (Fase 5).

Prima di implementare qualsiasi cosa, leggi `Implementation_Plan_ComunitaP2P.md`: la struttura delle cartelle (§2), i contratti (§4) e le fasi (§6) lì definiti sono vincolanti. Quando crei un componente, segui i path esatti del piano (es. `cloud/`, `firmware/prosumer/`, `data/prepare.py`, `ml/train.ipynb`). Le **specifiche ufficiali** del progetto sono in `IoT Project 2026.pdf` (vedi sezione in cima: ha la precedenza su tutto); recap di dominio in `Recap_Progetto_IoT_ComunitaP2P.pdf`.

> **Artefatti generati**: `firmware/prosumer/node_data.h` è **committato** (così il compagno builda il firmware senza rigenerarlo; va rigenerato e ricommittato se cambia la pipeline). `data/processed/nodes.parquet` resta **gitignorato**. Entrambi rigenerabili con `prepare.py`.

## Codice dei prof (`file_prof/`) — da seguire PRIMA di implementare

La cartella `file_prof/` contiene i **lab dei docenti** (Righetti: Contiki-NG/Cooja/CoAP; Vallati: MQTT/ML/CoAP client/Data & Display). **Regola: usa il codice e lo stile dei lab come *base di riferimento*** — leggi il lab corrispondente prima di implementare una fase e parti da lì, **senza inventare soluzioni strane o inutilmente complicate**. Non serve usare *solo* il codice dei prof, ma deve restarne la base (codice difendibile all'esame).

- **Nodi (C, Contiki-NG)** → `file_prof/Righetti`. Output su seriale con **`printf`** (`#include <stdio.h>`), **non** le macro `LOG_*`. Timer con **etimer** (`etimer_set` / `etimer_expired` / `etimer_reset`). Makefile minimale (`CONTIKI_PROJECT`, `CONTIKI`, `include $(CONTIKI)/Makefile.include`). `random_rand()` per simulare sensori.
- **MQTT / ML / CoAP client / dashboard** → `file_prof/Vallati`.

Scelte già **decise** (non re-litigare):
- **Storage = MySQL** (come da bando). Il LAB 06 dei prof usa InfluxDB, ma Grafana funziona con entrambi: si segue MySQL.
- **Cloud = Java** (Paho + Californium). I lab mostrano Paho anche in Python, ma il gruppo ha scelto **Java** consapevolmente (Paho visto sia in Java sia in Python): è una decisione, non una divergenza.

## Cos'è il progetto

Progetto universitario IoT (gruppo da 2): **comunità energetica peer-to-peer**. 3–4 nodi *prosumer* simulati in Cooja/Contiki-NG che prevedono a bordo (ML) il proprio surplus/deficit di energia, pubblicano telemetria via MQTT e negoziano scambi di energia tra vicini via CoAP. Una Cloud App Java raccoglie i dati in MySQL, esegue il matching surplus↔deficit closed-loop, espone una CLI e alimenta Grafana. Due scenari di stress (congestione, guasto) attivano due meccanismi adattivi, valutati con/senza adattamento. Dataset: Ausgrid *Solar home electricity data*.

## Architettura (big picture)

Tre piani che comunicano attraverso il `tun` del border router (`tunslip6`, prefisso IPv6 `fd00::/64`):

1. **Nodi Cooja** (`firmware/prosumer/`, C su piattaforma `cooja`): ognuno legge dati PV/consumo **embeddati** in `node_data.h`, classifica il prossimo net-load con `model.h` (ML portato a `if/else`), è **client MQTT** (telemetria + registrazione) ed **insieme server e client CoAP** (espone `/surplus /soc /allocate /source`, e in deficit interroga i vicini). Bottone = override, LED = sorgente attiva.
2. **Cloud App Java** (`cloud/`, Maven, package `com.comunita`): `MqttIngest` (Paho) ingerisce telemetria/registrazione → MySQL; `RegistryResource` + `CommandClient` (Californium) fanno da server `/registry` e client verso gli attuatori; `ControlLogic` abbina surplus/deficit con policy di priorità; `Cli` (picocli) governa il sistema a runtime; `Codec` commuta JSON↔CBOR (Jackson).
3. **Persistenza/UI**: MySQL (4 tabelle, vedi sotto) + Grafana (datasource MySQL, pannelli con/senza adattamento).

**Solo strumenti offline restano in Python**: `data/prepare.py` (pipeline dati) e `ml/train.ipynb` (notebook Colab, è un requisito di consegna). Il runtime cloud è Java, non Python — il recap PDF cita una cloud Python (paho/aiocoap) ma il piano l'ha **deliberatamente migrata a Java** (stack Paho+Californium più maturo); segui il piano.

## Decisioni vincolate (non re-litigare senza motivo)

- **Piattaforma mote = `cooja` (nativa), non Sky/Z1**: MQTT client + CoAP server + CoAP client insieme non entrano nella ROM/RAM di Sky (48 KB). Il mote `cooja` gira come libreria sull'host → niente limiti di memoria.
- **MQTT per telemetria molti-a-uno, CoAP per negoziazione punto-punto + comandi** (CON + Observe).
- **Dati embeddati nel firmware** come array C per nodo (periodo rappresentativo accelerato), così la simulazione è autocontenuta.
- **ML addestrato in Colab, portato a bordo come albero poco profondo → cascata di `if/else` in C**. La decisione è presa **sul nodo**.
- **JSON di default, CBOR come leva adattiva** sotto congestione (Content-Format CoAP `50` JSON / `60` CBOR). Mantenere chiavi corte e stabili (`net`, `gen`, `cons`, `soc`, `seq`) per non riscrivere il parser passando a CBOR.

## Contratti condivisi (§4 del piano — congelati per lavorare in parallelo)

Questi non vanno cambiati unilateralmente: A e B implementano i due lati contro lo stesso contratto.

**Topic MQTT**: `community/registry` (nodo→cloud, boot), `community/<id>/telemetry` (nodo→cloud, periodica, contiene `seq` = contatore monotòno per nodo, base del PDR), `community/price` (cloud→nodi, innesco burst scenario 1), `community/<id>/status` (cloud→nodo, opzionale).

**Risorse CoAP nodo (server)**: `/surplus` (GET, Observable, `>0` offre/`<0` chiede), `/soc` (GET), `/allocate` (POST, **CON**), `/source` (PUT, **CON** → LED). **Cloud (server)**: `/registry` (POST). Il nodo è anche **client**: in deficit fa `GET /surplus` di un vicino e `POST /allocate`.

**Tabelle MySQL** (`db/schema.sql`): `devices`, `measurements`, `actuators`, `metrics`. I campi sono in §4.4 del piano. `measurements.net_load = GC + CL − GG`; `metrics` ha colonne `scenario` e `adaptive` (booleano) per le query a due serie in Grafana.

## Pipeline dati e ML (gotcha noti)

- `prepare.py` produce **due** artefatti: `processed/nodes.parquet` (per il training) e `firmware/prosumer/node_data.h` (array C per nodo). Pipeline: merge 3 CSV con pandas → wide→long → pivot GC/CL/GG → timestamp robusto → `net_load` → seleziona nodi 1–4.
- **Trappole del dataset Ausgrid** (i file reali divergono dalle note ufficiali 2014): seleziona le colonne **per nome** (l'ordine `Generator Capacity`/`Postcode` è invertito); **header auto-rilevato** — i CSV reali hanno una riga di *banner* prima dell'header, quindi `prepare.py` cerca la prima riga che inizia con `Customer` (`_find_header_row`) invece di assumere l'header in cima; le colonne orarie sono individuate per pattern `H:MM` (tollera l'eventuale colonna "Row Quality"); costruisci il timestamp da `date` + **posizione** dell'intervallo (l'etichetta "0:00" causa il "bug della mezzanotte"), senza localizzazione del fuso.
- **Memoria (RISOLTO)**: il melt su tutti i ~300 Customer espande ~39M righe e andava in OOM. `prepare.py` ora **filtra i 4 Customer prima del melt** (`select_customers`, default `PINNED_CUSTOMERS=[1,3,299,300]`) → picco RAM ~0.9 GB; `assign_nodes` mappa Customer→nodo in modo **deterministico** (la selezione "per completezza" era ambigua: decine di Customer con copertura piena 1096 giorni → pari merito). Output identico al committato.
- **ML**: classificazione a 3 classi (surplus/neutro/deficit) come target primario; **split temporale, mai casuale** (train < `2012-07-01`, test ≥). `export_model.py` genera `model.h`; va verificata la **parità Python↔C** su ≥100 campioni. Il notebook deve citare dataset Ausgrid + licenza CC BY 3.0 AU + link.

## Misurazione metriche (scelta non ovvia)

La **latenza** si misura come **RTT del CoAP CON lato cloud** (`System.nanoTime()` attorno a `CoapClient.advanced()` di Californium), per usare un orologio unico ed evitare il confronto tra clock del mote e dell'host. Per MQTT si riportano inter-arrivo e jitter, **non** una latenza one-way. PDR dai `seq` monotòni.

## Comandi

- **Pipeline dati** (funzionante): `python data/prepare.py --raw data/raw --out data/processed` → genera `nodes.parquet` + `node_data.h`. Richiede `pandas` + `pyarrow`. I 4 nodi sono fissati (`--customers 1,3,299,300` di default) e filtrati **prima** del `melt` (no OOM).
- **Cloud Java**: `cd cloud && mvn -q compile` / `mvn package` (genera il jar); `java -jar target/cloud-0.1.0.jar` avvia l'ingest MQTT→MySQL (Fase 1.6, non più stub). Va tenuto **in esecuzione** mentre gira la sim, altrimenti niente arriva in `measurements` (e Grafana resta vuota).
- **Nodi**: build in Cooja sulla piattaforma `cooja` (`cd firmware/prosumer && make TARGET=cooja`, override `CONTIKI=...`). Border router stock `rpl-border-router` + `tunslip6` (su macOS scegli una unit `utun` libera, es. `-t utun11`); gate di sanity `ping6 fd00::202:2:2:2` (l'indirizzo globale dipende dal link-layer del BR; lo stampa il BR nei log `Server IPv6 addresses`). **Gotcha collisione prefisso**: se la LAN dell'host usa già `fd00::/64`, i nodi risultano irraggiungibili (pacchetti su `en0` invece che nel tun) → host-route `/128` su `utun11` o prefisso `fd11::/64` (vedi `docs/guida_test_2.7_observe.md`).
- **Broker/test manuali**: Mosquitto con listener esplicito (`printf 'listener 1883 ::\nallow_anonymous true\n' > /tmp/mosq-iot.conf; mosquitto -v -c /tmp/mosq-iot.conf`), poi `mosquitto_sub -h ::1 -t 'community/#' -v` (dall'host usa `::1`, non `fd00::1`); `mosquitto_pub` per i test. CoAP da host con **libcoap** `coap-client`, **sempre con `-L 17`** (disattiva il `Request-Tag` che Contiki rifiuterebbe con `4.00`) e URL **tra apici** (glob zsh), es. `coap-client -m get -L 17 'coap://[fd00::201:1:1:1]/surplus'` e Observe `coap-client -m get -L 17 -s 120 'coap://[fd00::201:1:1:1]/surplus'`. Procedura fino a 1.4 in `docs/guida_test_1.4_mqtt.md`; test Observe (2.7) in `docs/guida_test_2.7_observe.md`.
- **DB**: applicare `db/schema.sql` su MySQL 8.
- **Grafana** (Fase 1.7): `cd grafana && docker compose up -d` → `http://localhost:3000` (admin/admin). Datasource e pannello a mano nella UI (vedi `docs/guida_test_1.7_grafana.md`); **obbligatorio Session timezone = `UTC`** nel datasource, altrimenti "no data" da sfasamento di fuso.
- **Test cloud** (da scrivere): JUnit su `ControlLogic` (casi: solo donatori, solo richiedenti, bilanciato, nodo stale).

## Lingua

Documentazione e commenti del progetto sono in **italiano**. Mantieni l'italiano nei documenti/report; usa l'inglese solo dove lo impone il codice (identificatori, chiavi di protocollo, SQL).
