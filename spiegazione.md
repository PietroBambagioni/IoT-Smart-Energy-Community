# Spiegazione del progetto — Comunità Energetica Peer-to-Peer (IoT 2026)

> Documento-companion per **capire e difendere** il progetto: spiega *cosa* costruiamo, *perché*,
> la *teoria* dietro ogni pezzo e *a che punto siamo*. **Non è normativo**: le fonti di verità
> restano, in ordine, `IoT Project 2026.pdf` (bando) → `Implementation_Plan_ComunitaP2P.md` →
> `file_prof/` (lab dei prof) → `CLAUDE.md`. Qui si spiega; lì si decide.
>
> Aggiornato al **2026-06-21**. Stato: **Fase 1 completa ✅ (M1 raggiunta)** — telemetria reale
> nodo→MQTT→cloud→MySQL→Grafana; **Fase 2 completa ✅ (codice + build OK)** — CoAP server+client
> sul nodo (negoziazione 2.3 ora con **neighbor table RPL**, portabile su nRF52840), registrazione
> dinamica MQTT+CoAP → `devices`, `/surplus` Observable (validato a runtime con `coap-client -L 17`);
> **Fase 3 — anello cloud closed-loop + CLI (3.5) + ML a bordo (3.6) ✅**: matching greedy + policy
> commutabile + invio comandi (status MQTT + `PUT /source`) + persistenza `actuators` + loop schedulato
> in `App`; CLI picocli e classe ML `model.h` ora fatti e validati offline (parità Python↔C 0/262800); il
> **nodo reagisce a `community/<id>/status`** (P2P guidato dalla cloud) con **watchdog** di fallback autonomo →
> **M3 🟡 quasi completa** (+ **id dinamico assegnato dalla cloud, 3.9** ✅ — firmware unico per qualsiasi N, vedi §6bis). Prossimo: **bottone** (override), test runtime
> in Cooja, build Java su JDK17; poi Fasi 4–5 (stress + adattivi; report/demo). Il codice cloud è spiegato
> classe per classe in **§10.7**, config/schema in **§10.8–10.9**, il firmware in **§9**.

---

## Indice
1. Il problema e il dominio
2. L'idea in una frase + architettura a 3 piani
3. Teoria — i mattoni (Contiki/Cooja, rete, MQTT, CoAP, encoding, ML, cloud)
4. Il dataset Ausgrid
5. I contratti condivisi (§4)
6. Cosa abbiamo **fatto** (Fasi 1–2 complete; Fase 3 cloud + CLI + ML + cloud-directed)
6bis. Id dinamico assegnato dalla cloud (Fase 3.9)
7. Cosa stiamo facendo **adesso** (chiusura M3)
8. Cosa **faremo** (Fasi 4–5)
9. Approfondimento: `prosumer.c` funzione per funzione
10. La Cloud App (Fase 3): comportamento, codice classe-per-classe, `config.yaml`, `schema.sql`
10bis. Il blocco ML in dettaglio: `train.ipynb`, `export_model.py`, `model.h`
11. Le decisioni chiave (e il perché)
12. Mappa requisiti del bando → dove sono soddisfatti
13. Glossario rapido

---

## 1. Il problema e il dominio

**Dominio (dal bando):** *Distributed Energy Systems* — sistemi IoT per monitorare e coordinare più
entità che **consumano e/o producono** energia, con controllo del carico, prioritizzazione e gestione
delle risorse.

**Caso d'uso scelto:** una **comunità energetica peer-to-peer (P2P)**. Alcune case ("nodi") hanno
pannelli **fotovoltaici (PV)**: a volte **producono più di quanto consumano** (→ *surplus*), a volte
**meno** (→ *deficit*). Invece di scambiare tutto con la rete elettrica nazionale, i vicini si
**scambiano energia tra loro**: chi ha surplus lo offre, chi è in deficit lo chiede. Una "cloud"
coordina gli abbinamenti e tutto viene misurato.

**Concetti chiave (teoria del dominio):**
- **Prosumer** = *producer + consumer*: un'utenza che sia consuma sia produce energia.
- **net-load** (carico netto) = `consumo − generazione`. Se **>0** sei in deficit (assorbi), se **<0**
  sei in surplus (cedi). È la grandezza centrale del progetto.
- **Self-consumption (autoconsumo) di comunità** = quanta energia prodotta viene usata *dentro* la
  comunità invece di essere riversata in rete. Massimizzarla è l'obiettivo "buono".
- **Import dalla rete** = il deficit che la comunità non riesce a coprire da sola.

**Perché IoT:** ogni casa è un piccolo dispositivo embedded che **misura**, **decide** e **comunica**
in tempo (quasi) reale. È un classico problema IoT: tanti nodi a risorse limitate, una rete a basso
consumo, una cloud che aggrega e attua.

---

## 2. L'idea in una frase + architettura a 3 piani

**In una frase:** 5 nodi *prosumer* simulati in Cooja (esame: 5 dongle nRF52840 + 1 border router) prevedono **a bordo** (ML) il proprio
surplus/deficit, **pubblicano telemetria via MQTT**, **negoziano energia coi vicini via CoAP**; una
**Cloud App Java** salva tutto in **MySQL**, fa il **matching** surplus↔deficit (control loop),
espone una **CLI** e alimenta **Grafana**. Due scenari di stress con due meccanismi adattivi chiudono
il quadro.

**I tre piani** (comunicano attraverso il `tun` del border router, prefisso IPv6 `fd00::/64`):

```
  PIANO 1 — NODI (Cooja/Contiki-NG, C)            PIANO 2 — CLOUD (Java)        PIANO 3 — DATI/UI
  ┌─────────────────────────────┐                 ┌──────────────────────┐      ┌──────────────┐
  │ [Prosumer 1] ... [Prosumer N]│  MQTT (telem.)  │ MqttIngest (Paho)    │ JDBC │   MySQL      │
  │  - dati PV/cons embeddati    │ ───────────────►│ ControlLogic         │─────►│ 4 tabelle    │
  │  - ML a bordo (surplus/def.) │                 │ RegistryResource     │      └──────┬───────┘
  │  - MQTT client               │  CoAP (negoz.)  │ CommandClient (CoAP) │             ▼
  │  - CoAP server + client      │ ◄──────────────►│ Cli (picocli)        │      ┌──────────────┐
  │  - bottone + LED             │                 │ Codec JSON/CBOR      │      │   Grafana    │
  │        [Border Router] ──────┼── tunslip6 ─────┤ Mosquitto (broker)   │      └──────────────┘
  └─────────────────────────────┘  (fd00::/64)     └──────────────────────┘
```

---

## 3. Teoria — i mattoni

### 3.1 Contiki-NG e Cooja
- **Contiki-NG** è un **sistema operativo per IoT** a bassissime risorse (kB di RAM). Il modello di
  concorrenza sono i **protothread**: ogni applicazione è un `PROCESS` cooperativo che "cede" la CPU
  con macro tipo `PROCESS_WAIT_EVENT_UNTIL(...)`. Niente thread pesanti: si lavora a **eventi**.
- I **timer** (`etimer`) generano un evento (`PROCESS_EVENT_TIMER`) alla scadenza: è così che un nodo
  fa cose "ogni T secondi" senza bloccare.
- **Cooja** è il **simulatore** di reti Contiki-NG: emula i nodi e la radio, così possiamo provare
  l'intero sistema **senza hardware**. Noi usiamo i **mote `cooja`** (nativi): il firmware è compilato
  come libreria che gira sull'host → **niente limiti di ROM/RAM** (a differenza dei mote Sky/Z1).

### 3.2 Lo stack di rete (come i nodi "parlano")
Dal basso verso l'alto:
- **IEEE 802.15.4**: radio a basso consumo (il "Wi-Fi dei sensori"), pacchetti piccoli.
- **6LoWPAN**: comprime l'**IPv6** per farlo stare su 802.15.4 → ogni nodo ha un indirizzo IPv6.
- **RPL**: protocollo di **routing** per reti lossy a basso consumo; costruisce un albero verso il
  border router (la "radice").
- **Border Router (BR)**: il nodo-gateway che collega la rete dei sensori al mondo esterno. Ha due
  "facce": dentro la WSN (radio) e fuori (verso l'host).
- **tunslip6**: programma sull'host che, via linea seriale (SLIP), crea un'interfaccia virtuale
  **`tun0` = `fd00::1`** e fa da ponte IP tra host e WSN. Da qui in poi, dall'host, i nodi sono
  raggiungibili come normali indirizzi IPv6 (es. il BR è `fd00::201:1:1:1`).
  *(Riferimento lab: Righetti — Lab 6 "IPv6 Border Router".)*

### 3.3 MQTT (telemetria, molti-a-uno)
- Modello **publish/subscribe**: i messaggi non vanno da nodo a cloud direttamente, ma passano da un
  **broker** (noi: **Mosquitto**). Chi pubblica scrive su un **topic** (un canale gerarchico, es.
  `community/1/telemetry`); chi è interessato si **iscrive** a quel topic (anche con wildcard `+`/`#`).
- **QoS** 0/1/2 = garanzie di consegna (0 = "al più una volta", il più leggero: noi lo usiamo per la
  telemetria). **Retain** = il broker tiene l'ultimo messaggio per i nuovi iscritti.
- **Perché MQTT qui:** flusso **continuo e molti-a-uno** (tanti nodi → una cloud). È efficiente per la
  telemetria periodica. *(Lab: Vallati — LAB 01/05.)*

### 3.4 CoAP (negoziazione punto-punto + comandi)
- **CoAP** = *Constrained Application Protocol*: una specie di **HTTP/REST per dispositivi piccoli**,
  ma su **UDP**. Risorse con URI (`/surplus`, `/soc`, `/allocate`, `/source`) e metodi **GET/POST/PUT/
  DELETE**.
- **CON vs NON**: i messaggi **CON**(firmable) richiedono un **ACK** (affidabili, con ritrasmissione);
  i **NON** no. Noi usiamo **CON** per le operazioni critiche (`/allocate`, `/source`).
- **Observe**: estensione "publish/subscribe" di CoAP — un client può "osservare" una risorsa e
  ricevere **notifiche push** quando cambia, invece di interrogarla in continuazione (polling).
- **Content-Format**: indica l'encoding del payload (es. `50` = JSON, `60` = CBOR).
- **Perché CoAP qui:** scambi **punto-punto** (un nodo chiede a un vicino) e **comandi** verso gli
  attuatori; request/response RESTful è il modello giusto. *(Lab: Vallati — LAB 03/04; Righetti — Lab 7
  "CoAP Server".)*

### 3.5 MQTT *e* CoAP — perché entrambi
Il bando li **richiede entrambi**, con scelta motivata. Noi li usiamo per ciò in cui ognuno è forte:
**MQTT** per il flusso telemetrico molti-a-uno; **CoAP** per la negoziazione fra pari e l'attuazione
puntuale (CON + Observe). Inoltre CoAP deve essere **sia server sia client** sul nodo.

### 3.6 Encoding: JSON vs CBOR
- **JSON**: testo leggibile (`{"net":1.553,...}`) — comodo per debug. È il **default**.
- **CBOR**: la versione **binaria** e compatta di JSON (~40–60% di byte in meno). Stesse chiavi.
- **Scelta motivata (requisito del bando):** JSON di default, **CBOR come leva adattiva** sotto
  congestione (meno byte = meno traffico). Teniamo chiavi corte/stabili (`net`,`gen`,...) così passare
  a CBOR non richiede di riscrivere il parser.

### 3.7 Machine Learning a bordo (edge ML)
- Idea: la **decisione** (sarò in surplus/neutro/deficit nel prossimo intervallo?) è presa **sul
  nodo**, senza chiedere a un server (requisito del bando: ML che decide autonomamente sul device).
- **E quella decisione muove un comportamento**: se il modello prevede *deficit* per il prossimo
  slot, il nodo — in regime autonomo — **negozia energia in anticipo** (cerca un donatore prima che
  il deficit si manifesti), invece di reagire al dato misurato. È la parte *"forecasting some metrics
  and making a decision … directly on the IoT device"* del bando: la previsione non è solo un campo
  di telemetria, è l'innesco di un'azione.
- **Formulazione:** classificazione a **3 classi** (surplus/neutro/deficit) sul `net_load` del prossimo
  slot, con soglia ε. Feature: lag temporali (valore di ieri stesso orario, media recente), ora, giorno.
- **Pipeline:** si addestra **in Colab** (scikit-learn) un **albero decisionale poco profondo**; poi si
  **porta a bordo** convertendolo **con emlearn** (lo strumento del LAB 02) in `model.h`, una funzione C di
  soli confronti. Niente librerie ML pesanti a runtime
  sul mote: solo confronti. *(Lab: Vallati — LAB 02 "ML".)*
- **Split temporale, mai casuale**: si addestra sul passato e si testa sul futuro (altrimenti "bari").

### 3.8 Cloud, MySQL, control loop, Grafana
- **Cloud App in Java** (Maven, package `com.comunita`): stack **Eclipse Paho** (MQTT) + **Eclipse
  Californium** (CoAP server+client) + **Jackson** (JSON/CBOR) + **MySQL Connector/J + HikariCP** (DB)
  + **picocli** (CLI).
- **MySQL** (richiesto dal bando): 4 tabelle (`devices`, `measurements`, `actuators`, `metrics`).
- **Control logic closed-loop**: la cloud legge i dati (sensori) → calcola il matching surplus↔deficit
  → **attua** sugli attuatori (comandi `/allocate`, `/source`). "Closed-loop" = l'output (attuazione)
  dipende dall'input misurato, in un anello continuo.
- **Grafana**: dashboard web sui dati in MySQL (pannelli con/senza adattamento per gli stress test).

### 3.9 Il LED e le tre sorgenti energetiche
Il **LED** non è solo una lucina: è la **spia visiva della sorgente da cui il nodo sta attingendo
energia** in quel momento. La risorsa CoAP `/source` (PUT, CON) imposta la sorgente attiva e, di
riflesso, il colore del LED (`prosumer_set_source` → `leds_set`). Un prosumer in deficit ha tre
"rubinetti" da cui coprire il fabbisogno, ed è la control logic della cloud (o il **bottone** come
override locale, Fase 3) a deciderlo:

- **`grid` → ROSSO** — *rete elettrica nazionale*. Opzione di ripiego: il nodo **compra** energia dal
  gestore esterno. È lo stato "peggiore" per il progetto — costa di più, non è autoconsumo, è il
  deficit che la comunità **non** è riuscita a coprire al suo interno (massima dipendenza esterna).
- **`community` → VERDE** — *scambio peer-to-peer*. Il nodo è alimentato dal **surplus di un vicino**,
  esito di una negoziazione CoAP (`GET /surplus` + `POST /allocate`) andata a buon fine. È lo stato
  **ideale**: l'energia resta dentro la comunità (massimizza la self-consumption, l'obiettivo "buono").
- **`battery` → GIALLO** — *accumulo locale*. Il nodo si auto-alimenta dalla propria batteria (lo SoC
  esposto da `/soc`). Stato intermedio: autonomo, ma consuma una riserva finita.

In altre parole il LED rende **osservabile a occhio** la chiusura del control loop durante la demo:
previsione del deficit (ML) → negoziazione (CoAP) → la cloud attua la sorgente (`PUT /source`) → il
colore conferma la decisione (verde se la comunità ha coperto il fabbisogno, rosso se si è dovuto
ricorrere alla rete, giallo se si è usato l'accumulo).

---

## 4. Il dataset Ausgrid

**Ausgrid "Solar home electricity data"**: misure reali (semiorarie) di ~300 utenze australiane con PV,
su 3 anni. Tre categorie: **GC** (general consumption), **CL** (controlled load), **GG** (gross
generation = produzione PV). `net_load = GC + CL − GG`. Licenza **CC BY 3.0 AU** (da citare).

Noi selezioniamo **5 utenze** (Customer **157, 75, 24, 300, 3**) come i 5 nodi: un **mix ricco di PV**
in finestra **estiva** (2012-01) con **3 donatori** netti (157 = PV 384% del consumo, 75 = 162%, 24 = 161%)
+ **2 richiedenti** (300, 3) → PV ≈ **164%** del consumo della comunità, così la negoziazione P2P e il
closed-loop hanno surplus reale da scambiare. La pipeline
`data/prepare.py` pulisce i CSV e produce **due** artefatti: `nodes.parquet` (per il training ML) e
`node_data.h` (gli array C **embeddati** nel firmware). Trappole gestite: header preceduto da un banner,
colonne per nome, timestamp da `data`+posizione dell'intervallo (no "bug della mezzanotte"), e il fix
memoria (filtrare i 5 nodi **prima** del `melt`, altrimenti ~39M righe → OOM).

---

## 5. I contratti condivisi (§4 del piano)

Sono "congelati" così le due persone (A/B) lavorano in parallelo contro la stessa interfaccia.

**Topic MQTT:**
- `community/registry` (nodo→cloud, al boot): registrazione. **Fase 3.9**: l'**id** è assegnato dalla cloud via **CoAP** `POST /registry` (ritornato nella risposta); questo topic MQTT è il **secondo** canale, ri-annuncia l'id già assegnato. Vedi §6bis.
- `community/<id>/telemetry` (nodo→cloud, periodica): `{node,ts,gen,cons,net,soc,cls,seq}`; `seq` =
  contatore monotòno per nodo → base del **PDR** (packet delivery ratio).
- `community/price` (cloud→nodi): innesco del burst nello scenario di congestione.
- `community/<id>/status` (cloud→nodo): **canale di comando del matching** (Fase 3) — la cloud dice al
  nodo *chi* contattare e *quanto* (`{get_from, get_from_addr, amount, source}`, con `get_from_addr` =
  indirizzo IPv6 **reale** del donatore appreso dalla registrazione CoAP); il nodo esegue
  `GET /surplus`+`POST /allocate` verso quell'indirizzo.

**Risorse CoAP del nodo (server):** `/surplus` (GET, Observable), `/soc` (GET), `/allocate` (POST,
CON), `/source` (PUT, CON → LED), `/neighbors` (GET, diagnostica: serializza la neighbor table
IPv6/RPL del nodo). **Cloud (server):** `/registry` (POST). Il nodo è anche **client**:
in deficit fa `GET /surplus` di un vicino e `POST /allocate`.

**Tabelle MySQL:** `devices` (directory), `measurements` (telemetria), `actuators` (stato sorgente/LED),
`metrics` (latenza, PDR, msg/s, self-consumption, import — con colonne `scenario` e `adaptive`).

---

## 6. Cosa abbiamo **fatto** (Fase 1 + Fase 2 complete, Fase 3 anello cloud)

> Traguardo della Fase 1 = **M1 ✅ raggiunta**: due nodi pubblicano telemetria reale via MQTT, la
> cloud la salva in MySQL, Grafana la mostra. Poi **Fase 2 completa** (codice + build OK): il nodo è
> server **e** client CoAP, si registra su entrambi i protocolli, `/surplus` è Observable (M2). Poi
> **Fase 3 — anello cloud closed-loop + CLI + ML a bordo + flusso cloud-directed + id dinamico**
> (codice + build OK, validati offline): la cloud abbina surplus↔deficit e attua, la CLI la governa a
> runtime, il nodo decide la classe con l'ML (emlearn) e reagisce a `community/<id>/status` con un
> watchdog di fallback autonomo; l'id logico è assegnato dalla cloud alla registrazione (§6bis) →
> **M3 🟡 quasi completa** (restano il **bottone** e i **test runtime** in Cooja).

- **1.1–1.2 — Dati pronti.** `prepare.py` produce `nodes.parquet` (263.040 righe) e `node_data.h`
  (5 nodi × 672 slot = 2 settimane; donatori netti = Customer 157/75/24, richiedenti = 300/3). *Teoria:* preparazione dati +
  "embedding" della serie nel firmware per una simulazione autocontenuta. *Fix:* selezione nodi prima del
  melt → niente OOM.
- **1.3 — Nodo minimo.** `prosumer.c`: legge `node_data.h`, su `etimer` avanza di slot, calcola `net`
  e lo stampa con `printf`. *Teoria:* struttura `PROCESS`/`etimer` di Contiki (stile Lab 3 Righetti).
- **1.4 — MQTT sul nodo** ✅ validato in Cooja. Il nodo diventa **client MQTT**: macchina a stati
  INIT→NET_OK→CONNECTING→CONNECTED, `have_connectivity()`, `mqtt_register/connect/publish`. Pubblica
  `community/<id>/telemetry` in JSON. *Teoria:* pub/sub MQTT (Lab 01 Vallati); `seq` per il PDR; niente
  `printf` di float (aritmetica intera). *Gotcha:* Mosquitto con listener esplicito; da host si usa
  `::1`, non `fd00::1`.
- **1.5 — 2 nodi + border router** ✅ validato. Simulazione Cooja salvata in
  `firmware/prosumer/community-2nodes.csc`: 2 prosumer (id 1,2) + BR (id 3) + Serial Socket SERVER
  (porta 60001) + `tunslip6`. *Teoria:* border router/tunslip6 (Lab 6 Righetti). Risultato:
  `community/1` e `community/2` arrivano in parallelo con `seq` indipendenti.
- **1.6 — Ingest cloud → MySQL** ✅ validato (+ task 0.4: DB pronto). Cloud App Java: `MqttIngest`
  (Paho) si iscrive a `community/+/telemetry`, deserializza con Jackson (`Telemetry.java`) e fa
  `INSERT` in `measurements` via JDBC+HikariCP (`Db.java`); `Config.java` legge `config.yaml`.
  *Decisioni:* `ts = UTC_TIMESTAMP()` del DB (UTC, così Grafana — che filtra in UTC — allinea i punti);
  `net_load = net`. *Nota teoria/lab:* il **concetto** MQTT-subscribe
  viene dai lab; lo **storage** del lab era InfluxDB+Grafana → noi usiamo **MySQL** (bando) e **Java**
  (scelta del gruppo): divergenza voluta e difendibile.
- **1.7 — Pannello Grafana "net-load per nodo"** ✅ → **M1 raggiunta**. Datasource MySQL + pannello
  *time series* (una serie per nodo). *Gotcha:* `ts` salvato in **UTC** + datasource **Session
  timezone = UTC** (altrimenti i punti finiscono ~2 h fuori dalla finestra → "no data"); Format =
  *Time series*, *Connect null values = Always* (i due nodi pubblicano a secondi sfalsati → senza,
  le linee si spezzano). La Cloud App deve **girare** (Grafana legge da MySQL, non da MQTT).
- **2.1–2.2 — Server CoAP sul nodo** ✅ (build OK; test runtime in Cooja da fare). Il nodo espone
  4 risorse (`firmware/prosumer/resources/`): `/surplus` e `/soc` in **GET**, `/allocate` in
  **POST (CON)**, `/source` in **PUT (CON)** che accende il **LED** (grid=rosso, community=verde,
  battery=giallo → **primo uso del LED**). *Teoria:* CoAP server in stile **Lab 7 (Righetti)** —
  `RESOURCE(...)` + handler con `coap_set_payload`; l'affidabilità CON è gestita dal core CoAP.
  `prosumer-app.h` separa lo **stato del nodo** (in `prosumer.c`) dalle **risorse**.
- **2.3 — Client CoAP** ✅ (build OK; **fix neighbor table RPL**). Quando il nodo si prevede in deficit, un
  secondo process `negotiate_process` interroga i vicini (`GET /surplus`, CON) e al primo donatore con
  surplus>0 fa `POST /allocate` (CON, `min(deficit,surplus)`). È la metà "client" del requisito *CoAP
  server **e** client*. L'indirizzo del vicino non è più indovinato con l'IID Cooja: si **itera la
  neighbor table** IPv6/RPL e si ricostruisce l'indirizzo globale dal prefisso /64 locale + IID del vicino
  (`peer_global_from_nbr`) → **portabile su nRF52840** (vedi §9.1/§9.5).
- **2.4–2.5 — Registrazione dinamica su entrambi i protocolli** ✅ (build OK). Al boot il nodo si
  annuncia sia su `community/registry` (**MQTT**, `publish_registry`) sia con `POST /registry`
  (**CoAP**, `register_process` → `coap://[fd00::1]:5683` della cloud). Stesso payload §4.1 condiviso
  (`build_registry_json`). *Teoria:* "registrazione dinamica su entrambi i protocolli" del bando.
- **2.6 — Cloud: directory `devices`** ✅ (build OK, `mvn compile`). La cloud popola `devices` da
  **entrambi** i canali: `MqttIngest` sottoscrive anche `community/registry`, e `RegistryResource`
  (Californium `CoapServer` su `fd00::1:5683`) gestisce `POST /registry`; entrambi fanno
  `Db.upsertDevice` **idempotente** (`ON DUPLICATE KEY` su `id`, così i due canali non duplicano).
  POJO `model/Device`. *Requisito chiuso:* directory dei dispositivi nel DB.
- **2.7 — Observe su `/surplus`** ✅ (build OK + **validato a runtime**). La risorsa è `EVENT_RESOURCE`
  (attributo `obs`): il nodo invia **notifiche push** quando il surplus varia oltre soglia
  (push-on-delta, `SURPLUS_OBS_DELTA_WH`=50 Wh). Provato in Cooja (4 prosumer + BR) con
  `coap-client -m get -L 17 -s 120 'coap://[<nodo>]/surplus'` → arrivano le notifiche. *Gotcha runtime
  (in guida):* collisione prefisso `fd00::/64` con la LAN (host-route su `utun11` o prefisso `fd11::/64`),
  `coap-client` necessita `-L 17` (libcoap manda `Request-Tag` che Contiki rifiuta → `4.00`), URL tra
  apici (glob zsh). *Teoria:* Observe = il "pub/sub" di CoAP, evita il polling. Guida:
  `docs/guida_test_2.7_observe.md`.
- **3.1 — Matching greedy** ✅ (test). `control/ControlLogic.match()` (puro): partiziona donatori/
  richiedenti, ordina per surplus/deficit, alloca `min(S,D)` **multi-donatore** finché copre; il deficit
  residuo resta alla rete. Value object `model/NodeState` e `model/Allocation`. *Teoria:* control logic
  = decisione su misura; greedy sufficiente con pochi nodi (5) (niente ottimizzazione). Dettaglio in §10.7.
- **3.2 — Policy commutabile** ✅ (test). `control/Policy` (`FAIRNESS|RECIPROCITY|SOC`): cambia l'ordine
  dei richiedenti (FAIRNESS=deficit maggiore, SOC=batteria più scarica) → stesso input, allocazione
  diversa (è il requisito "input utente" che la CLI di 3.5 azionerà). `NodeState` += `soc`.
- **3.3 — Invio comandi** ✅ (build). Due canali (§10.2): `MqttIngest.publishStatus()` → `community/
  <id>/status` (istruzione di scambio, il nodo resta **client**); `coap/CommandClient` → `PUT /source`
  (Californium, CON) → **LED**. `control/Dispatcher` li orchestra; `ControlLogic.decideSources()` (puro,
  testato) decide la sorgente (servito→community / scoperto→grid).
- **3.4 — Persistenza `actuators`** ✅ (build). `Db.upsertActuator()` riflette sorgente/LED per nodo;
  `Db.latestStates()` legge l'ultimo stato dei nodi **freschi** (filtro stale → i nodi spenti escono dal
  matching). `measurements` resta popolata dall'ingest; `metrics` è Fase 4.
- **3.7 — Loop end-to-end** ✅ (build). `control/ControlLoop` (Runnable) chiude l'anello
  read→match→decide→dispatch→persist; schedulato in `App` (`ScheduledExecutorService`, ogni
  `control.loop_period_s`). *Teoria:* è il **closed-loop** del bando (§10.1). `mvn package` → 9/9 test + jar.
- **2.3 (fix) + 3.5 + 3.6 — neighbor table RPL, CLI, ML a bordo** ✅ (validati offline; build Java + runtime
  Cooja da spuntare). **(2.3)** `negotiate_process` ora itera la *neighbor table* IPv6/RPL e ricostruisce
  l'indirizzo globale del vicino (prefisso /64 locale + IID, `peer_global_from_nbr`) → **portabile nRF52840**,
  niente più IID Cooja hardcoded. **(3.6)** `ml/train.ipynb` (Colab) + `ml/export_model.py` addestrano un
  albero `max_depth=4` (feature `lag1/lag48/roll6/hour`, split temporale) → `model.h`; `prosumer.c` mette in
  telemetria `cls = ml_class_next()` **e usa la previsione per decidere** (se `g_pred_cls == ML_DEFICIT`
  innesca la negoziazione anticipata, non più il dato misurato). Parità Python↔C **0/262800**, feature di bordo
  **0 mismatch su 3360 slot**; albero 0.855 vs baseline 0.851. **(3.5)** `cli/Cli.java` (picocli):
  `set-policy`/`set-price`/`status` su stdin nel processo cloud, effetto live. Guida runtime:
  `docs/guida_test_2.3_3.5_3.6.md`.

---

## 6bis. Approfondimento — Id dinamico assegnato dalla cloud (Fase 3.9)

> È la modifica architetturale più recente e la più importante per difendere il deploy su
> **hardware reale** (i 5 dongle nRF52840 dell'esame). Le decisioni complete — perché le
> alternative sono scartate, i 3 default, il finding sulla finestra dati — sono in
> **`docs/design_id_dinamico.md`**; qui c'è la spiegazione discorsiva.

### Il problema: perché il vecchio mapping si rompe su hardware
Ogni nodo ha bisogno di un **id logico** (1..N) che decide **due cose**: il **topic MQTT**
(`community/<id>/...`, `client_id=prosumer-<id>`) e la **serie dati** Ausgrid che replica
(`idx = (id-1) % N_NODES` su `node_data.h`). Il firmware originale ricavava l'id dall'**id
hardware**: `idx = (node_id-1) % N_NODES`.

- In **Cooja** `node_id` è 1,2,3… assegnato dal simulatore → funziona.
- Sui **dongle nRF52840** `node_id` è un `uint16` derivato dagli **ultimi 2 byte del
  link-layer address**, che viene dal `FICR->DEVICEID` di fabbrica (`arch/cpu/nrf/sys/
  linkaddr-arch.c`) → valori **arbitrari per chip**. Quindi `node_id % N_NODES` schiaccia
  numeri arbitrari in N secchielli: con 5 dongle la probabilità che cadano tutti distinti è
  `5!/5^5 ≈ 3.8%` → **~96% di collisione**. Due dongle col medesimo id → stesso `client_id`
  MQTT → il broker ne **espelle** uno (i client_id devono essere unici) → loop di
  disconnessione/riconnessione, il **flapping** osservato a runtime (un 5° mote ricadeva su
  nodo 2 → due `prosumer-2` che si sloggavano a vicenda).

> Il MAC/EUI-64 *è* unico per chip, ma `node_id` ne usa solo 16 bit e il `% N_NODES` annulla
> comunque l'unicità. Il problema non è "due MAC uguali": è che il mapping non è né
> deterministico né controllabile.

### La decisione (e il vincolo che la forza)
Vincolo: **un firmware identico su tutti i dongle**, scalabile a qualsiasi N (4, 5, 9…).
Questo esclude un binario-per-nodo (`-DMY_NODE=k`), il `NODE_ID` scritto in flash e la tabella
`EUI-64→id` dentro il firmware. L'unica via è **l'id assegnato dalla cloud alla registrazione**
— che è anche *registrazione dinamica vera*, in linea col bando.

**Disaccoppiamento chiave**: separiamo `N_NODES` (quante **serie dati** sono embeddate — livello
dati) dall'**id logico** (identità a runtime, dalla cloud). Lo stesso binario contiene tutte le
serie; ogni nodo ne sceglie una con `idx=(id-1)%N_NODES`, dove il `% N_NODES` resta come
**guardia anti out-of-bounds** (se i nodi superano le serie, riusa invece di leggere fuori array).

### Il flusso
```
boot → linkaddr (EUI-64, c'è da subito) → attende RPL (have_connectivity)
     → POST /registry (CoAP CON) alla cloud
     → la cloud ASSEGNA l'id (idempotente per chip) e lo RITORNA nella risposta 2.01
     → il nodo: node_num=id ; idx ; topic ; SOLO ORA connette MQTT
     → MQTT: publish_registry (secondo canale) + subscribe community/<id>/status
```
L'id vive in **RAM** sul nodo: allo spegnimento si perde → al boot si ri-registra e la cloud
(idempotente) gli **ridà lo stesso id**. Niente flash sul nodo.

### Lato cloud (3 classi)
- **`coap/IdAllocator`** — allocatore idempotente `IID→id`:
  `byKey.computeIfAbsent(iid, k -> next.getAndIncrement())`. `computeIfAbsent` su
  `ConcurrentHashMap` è **atomico** e `getAndIncrement()` su `AtomicInteger` pure → **race-safe
  in una riga** (due `POST /registry` simultanei non producono id doppi). Chiave = **IID**
  (ultimi 64 bit dell'indirizzo IPv6 = EUI-64, stabile per chip).
- **`coap/RegistryResource`** — `handlePOST`: assegna l'id dall'IID del *source address*, lo
  scrive in `Device.node`, fa `upsertDevice`, popola `NodeAddressRegistry` (id→indirizzo reale)
  e **ritorna l'id** nel body `2.01` (text/plain decimale).
- **`coap/CommandClient` + `control/Dispatcher`** — il `PUT /source` (LED) ora va all'**indirizzo
  reale** del nodo (da `NodeAddressRegistry`), non più alla convenzione Cooja `fd00::20N` (che
  sui dongle non esiste).

### Lato nodo (`prosumer.c`)
- Boot **riordinato**: `node_num=0` (non assegnato); CoAP server su subito; **MQTT solo dopo**
  l'id. Nuovo stato `STATE_REGISTERING`.
- `register_process` non è più one-shot ma un **loop**: `POST /registry` con **backoff** finché
  non arriva l'id (silenzio+retry — senza id il nodo non ha nulla da pubblicare, quindi **tace**),
  poi `adopt_identity()` (setta `node_num`/`idx`/topic) e sblocca il main per MQTT.
- **Ri-registrazione** ogni `RE_REGISTER_SLOTS` slot di silenzio della cloud: l'id vive nella RAM
  del nodo, ma se è la *cloud* a riavviarsi perde la mappa id→indirizzo → il re-POST la rinfresca
  (stesso id, idempotente).

### Contratto §4.1 evoluto
Il `POST /registry` non porta più un `node` significativo in *richiesta* (la cloud assegna per
IID); l'id torna nella **risposta**. La registrazione MQTT su `community/registry` resta come
**secondo canale** (requisito "entrambi i protocolli"), ora con l'id assegnato.

### Dati: la finestra e i donatori (risolto col dataset estivo PV-ricco)
Scegliendo le serie era emerso che una finestra **invernale** (inverno australiano) con utenze poco
produttive lasciava il PV a una frazione minima del consumo → quasi tutti i nodi in deficit *per
struttura*, niente surplus da scambiare. **Risolto** passando a un **mix ricco di PV in finestra
estiva**: Customer **157, 75, 24, 300, 3** (`PINNED_CUSTOMERS`) su `--start 2012-01-05` (finestra
2012-01-05→01-18) → **3 donatori** netti (157 = PV 384% del consumo, 75 = 162%, 24 = 161%) + **2
richiedenti** (300, 3), PV ≈ **164%** del consumo della comunità → surplus reale, P2P e closed-loop si
attivano. `node_data.h` è stato **rigenerato e ricommittato** (`N_NODES=5`, finestra estiva).
*(Storico: un fix intermedio aggiungeva Customer 6 come donatore alla vecchia finestra invernale
2010-07; poi superato dal mix estivo.)* Analisi e confronto candidati: `docs/scelta_nodi_dataset.md`.

---

## 7. Cosa stiamo facendo **adesso**

**Fase 3 — anello cloud + CLI + ML a bordo + reazione del nodo a `status` fatti** (3.1/3.2 con test;
3.3/3.4/3.7 build OK; **3.5 CLI e 3.6 ML a bordo ✅**, validati offline; **reazione del nodo a
`community/<id>/status` + watchdog ✅**, parsing del payload validato su host). Restano, per chiudere **M3**:
1. **Bottone** — override/islanding sul nodo.
2. **Build Java** — `mvn package` su **JDK 17** (la sandbox di sviluppo ha solo un JRE 11, niente Maven).
3. **Test runtime** end-to-end in Cooja: negoziazione 2.3 fra 2+ nodi, `cls` dal modello, LED che cambiano,
   righe in `actuators`.

Residui minori di prima: (a) test runtime di Fase 2 (`devices` 2.6); (b) committare l'export
`grafana/dashboard.json` (coda di M1).

---

## 8. Cosa **faremo** (Fasi 2–5)

### Fase 2 — CoAP server/client + registrazione dinamica → **M2** ✅ (codice + build OK)
**Completata** (dettaglio in §6, 2.1–2.7). Il nodo espone `/surplus` e `/soc` (GET), `/allocate`
(POST,CON) e `/source` (PUT,CON→LED) ed è anche **client** (in deficit interroga il `/surplus` di un
vicino e fa `POST /allocate`). Ogni nodo si **registra al boot su entrambi i protocolli**
(`community/registry` MQTT + `POST /registry` CoAP); la cloud (server Californium `/registry` + ingest
MQTT) popola la tabella `devices` con upsert idempotente. `/surplus` è **Observable** (push, Observe
validato a runtime). *Requisiti chiusi:* CoAP server+client, registrazione dinamica su entrambi i
protocolli, primo uso del **LED**. *Residui:* test runtime negoziazione (2.3) e `devices` (2.6).

### Fase 3 — Control logic closed-loop + CLI + ML a bordo → **M3 🟡 quasi completa**
**Anello cloud + CLI + ML a bordo ✅** — dettaglio in §6 e nel codice in §9/§10.7. La cloud
(`ControlLogic`) partiziona donatori/richiedenti e calcola gli abbinamenti (`min(surplus,deficit)`,
greedy multi-donatore) con la **policy** corrente (FAIRNESS/SOC); `Dispatcher` invia i comandi agli
attuatori (`community/<id>/status` + `PUT /source` → LED), `Db` persiste (`actuators`) e `ControlLoop`
chiude il giro in un ciclo schedulato in `App`. La **CLI** (`cli/Cli.java`, 3.5) governa policy/prezzo/
stato a runtime; l'**ML a bordo** (`model.h`, 3.6) rende la `cls` in telemetria l'output del modello
(decisione sul nodo) e **la usa per agire**: la previsione di deficit innesca la negoziazione anticipata
in regime autonomo (parità Python↔C verificata, 0/262800).
Il **nodo reagisce** a `community/<id>/status` (P2P *guidato dalla cloud*: fa il parse di `get_from_addr` e
contatta il donatore con `GET /surplus`+`POST /allocate`), con un **watchdog** che riattiva la negoziazione
autonoma 2.3 se la cloud tace (parsing del payload validato su host). Il **bottone** (override/islanding,
Lab 2 `button_hal`) è implementato e verificato offline.
**Ancora da fare (per chiudere M3):** la **build Java** (`mvn package`, JDK17) e il **test runtime**
end-to-end (previsione → decisione/negoziazione anticipata → telemetria → matching → attuazione → DB →
Grafana, con i LED e il bottone).

### Fase 4 — Stress test + meccanismi adattivi + Grafana → **M4**
Due scenari **obbligatori**: **congestione** (alzare il rate/burst sincronizzato al `community/price`) e
**guasto/intermittenza** (spegnere un nodo, perdita radio). Si misurano **latenza** (RTT del CoAP CON
lato cloud, orologio unico), **PDR** (dai `seq`), **msg/s**, self-consumption, import. Due **meccanismi
adattivi**: (1) rate dinamico / send-on-delta + **CBOR** sotto congestione; (2) degradazione della
control logic + CON sui critici sotto guasto. Ogni meccanismo si valuta **con vs senza** adattamento
(due curve sovrapposte in Grafana).

### Fase 5 — Rifiniture, report, demo, consegna → **M5**
Report **≤10 pagine** (implementazione + caso d'uso + scelte motivate), `README` riproducibile, demo
da 15 min provata a cronometro, **zip** (codice + notebook Colab + dashboard). Consegna **≥4 giorni
prima** dell'esame.

---

## 9. Approfondimento: `prosumer.c` funzione per funzione

> Il firmware di un nodo vive (quasi) tutto in `firmware/prosumer/prosumer.c`. Qui c'è la mappa
> **funzione per funzione**, raggruppata per ruolo, così sai cosa fa ogni pezzo e dove mettere le mani.
> Le risorse CoAP (`/surplus`, `/soc`, `/allocate`, `/source`) stanno invece nei file separati di
> `resources/` (vedi §5); `prosumer.c` le *attiva* e ne ospita lo *stato*.

### 9.1 I tre processi (protothread)
Contiki è a **eventi cooperativi**: ogni `PROCESS` sta fermo finché non riceve un evento. Qui ce ne sono
tre, dichiarati in `AUTOSTART_PROCESSES`:

- **`prosumer_process`** — il **main**. Al boot (Fase 3.9): **attende l'id dalla cloud** (§6bis) e lo adotta in `idx`/id logico
  (`node_num`), attiva le 4 risorse CoAP (`coap_activate_resource`), accende il LED di default (ROSSO/grid),
  registra il client MQTT. Poi gira la **macchina a stati** (`INIT → NET_OK → CONNECTING → CONNECTED`,
  + `DISCONNECTED`) su un `etimer` da 0,5 s. Appena registrato si **sottoscrive** a `community/<id>/status`
  (il canale di comando della cloud). In stato `CONNECTED`, a ogni slot (ogni 2 s di sim): pubblica la
  telemetria (con la **classe ML**, §9.2bis), avanza lo slot, notifica gli observer di `/surplus`, e
  incrementa il **watchdog**: se non arriva un comando dalla cloud da `WATCHDOG_SLOTS` slot e **il modello
  prevede deficit** per il prossimo slot (`g_pred_cls == ML_DEFICIT`), sveglia il negoziatore in modalità
  **autonoma** (negoziazione **anticipata** guidata dall'ML, §9.2bis/§10.2/§10.6). L'innesco è la
  **previsione**, non più il dato misurato: senza l'ML il nodo non negozierebbe da sé. La reazione *guidata
  dalla cloud* avviene invece nell'handler MQTT (`mqtt_event`, §9.5).
- **`negotiate_process`** — il **client CoAP di negoziazione**, ora in **due modalità** (selezionate dal
  flag `g_have_target`). Dorme su `PROCESS_WAIT_EVENT_UNTIL(POLL)`; quando il main o `mqtt_event` lo
  svegliano (`process_poll`):
  - **cloud-directed** — contatta il **singolo** indirizzo del donatore indicato dalla cloud in
    `community/<id>/status` (parsato da `parse_status` → `g_target_addr`);
  - **fallback autonomo** (Fase 2.3, **neighbor table RPL**) — fa uno **snapshot** dei vicini scorrendo la
    *neighbor table* IPv6/RPL (`uip_ds6_nbr_head/next`), saltando il default router (BR/parent) e
    ricostruendo l'indirizzo globale di ciascuno con `peer_global_from_nbr`.
  In entrambi i casi interroga i peer con `GET /surplus` (CON) e al primo con surplus>0 manda
  `POST /allocate` (CON, `min(deficit,surplus)`), poi si ferma. Lo snapshot **prima** delle richieste
  evita di tenere vivo un puntatore alla tabella attraverso i `COAP_BLOCKING_REQUEST` (che cedono il
  controllo). Bloccante → process separato per non congelare la macchina a stati MQTT.
- **`register_process`** — Fase 3.9 (**non più one-shot**): **loop** che ottiene l'id dalla cloud — `POST /registry` (CON, con **backoff/retry** finché non arriva l'id e **ri-registrazione** su silenzio della cloud), `adopt_identity()` setta id/idx/topic e sblocca il main; endpoint a
  `coap://[fd00::1]:5683`. Bloccante → process a sé.

### 9.2 Helper di dati e formattazione
- **`fmt_kwh(buf,len,kwh)`** — converte un `float` in kWh nella stringa `"S.mmm"` (3 decimali) con
  **aritmetica intera** (moltiplica per 1000, arrotonda, formatta interi). Serve a **non usare il `printf`
  di float**, non portabile/oneroso sui mote. È la convenzione di encoding di tutti i valori numerici.
- **`parse_kwh_wh(s,len)`** — l'**inverso** di `fmt_kwh`: da `"S.mmm"` a **Wh interi**. Tollera payload
  non terminati da `\0` (usa `len`), ferma ai 3 decimali, normalizza a millesimi. Usato dal client CoAP
  per leggere il `/surplus` di un vicino.

### 9.2bis La classe ML a bordo (Fase 3.6) — `net_at` + `ml_predict_next` → decisione
La vecchia `classify()` a soglia è stata **rimossa**: la classe ora è la **previsione del
modello** (`model.h`, generato da `ml/train.ipynb` / `ml/export_model.py` **con emlearn**, lo strumento del
LAB 02 di Vallati), e quella previsione **non solo viaggia in telemetria ma decide un'azione** (la
negoziazione anticipata, §9.1/§10.6).
- **`net_at(s)`** — ritorna il `net` (kWh) di uno slot `s` della serie embeddata (`cons_data[idx][s] −
  gen_data[idx][s]`), con **wrap ciclico** (`((s % N_SLOTS)+N_SLOTS) % N_SLOTS`) così gli indici negativi
  dei lag restano validi. È il mattone con cui si calcolano le feature.
- **`ml_predict_next()`** — riempie l'array `float feat[4] = {lag1, lag48, roll6, hour}` per lo slot da
  prevedere `p = slot+1` (`lag1 = net_at(p−1)`, `lag48 = net_at(p−48)`, `roll6 = media(net_at(p−1..p−6))`,
  `hour = (p % 48) / 2`), valuta `energy_model_predict(feat, 4)` (funzione generata da **emlearn** in
  `model.h`: solo confronti, header autocontenuto) e **memorizza** l'indice di classe in **`g_pred_cls`**.
  `ml_class_next()` ne ritorna la stringa (`class_name`) per la telemetria. Memorizzare in `g_pred_cls`
  fa sì che il valore **pubblicato** (`cls`) e quello che **muove la decisione** siano lo *stesso*.
- **`forecast_deficit_wh()`** — quando la decisione ML innesca la negoziazione, stima **quanta** energia
  chiedere dalla feature **`lag48`** (net alla stessa mezz'ora di ieri, un proxy della previsione — **non**
  il dato misurato), con floor a `EPS_WH`. Così anche la *quantità* deriva dalla previsione.
- **La decisione** (in `prosumer_process`, §9.1): se `g_pred_cls == ML_DEFICIT` e il nodo è in regime
  autonomo (cloud silente, non in override), sveglia `negotiate_process` **in anticipo**. È la
  **decisione presa sul nodo che governa una funzione del caso d'uso** (requisito di bando). Parità
  Python↔C e indicizzazione delle feature verificate: **0 mismatch** su 262.800 campioni + 3.360 slot
  embeddati (5 nodi×672); simulazione su `node_data.h`: i nodi richiedenti (300, 3) prevedono deficit nella
  maggior parte degli slot, i donatori (157/75/24) molto di rado → comportamento coerente e differenziato
  per nodo (vedi `docs/guida_test_2.3_3.5_3.6.md`).

### 9.3 API per le risorse CoAP (lo stato del nodo)
Sono le funzioni che le risorse in `resources/` chiamano via `prosumer-app.h` (lo stato vive qui, le
risorse sono solo il "canale"):
- **`prosumer_surplus_str(buf,len)`** — scrive il surplus corrente (`gen − cons`) come kWh. La legge
  `res-surplus.c` nel GET handler.
- **`prosumer_soc_str(buf,len)`** — lo SoC (oggi placeholder `0.50`; batteria reale in Fase 3). La legge
  `res-soc.c`.
- **`prosumer_source()` / `prosumer_set_source(src)`** — leggono/impostano la **sorgente attiva** e, in
  `set`, accendono il **LED** corrispondente (grid→ROSSO, community→VERDE, battery→GIALLO); valore non
  valido → ritorna 0 (la risorsa risponde `4.00`). È l'attuatore chiamato dal PUT di `res-source.c`.
- **`prosumer_on_allocate(from,to,amount)`** — callback invocata dal POST di `res-allocate.c` quando
  arriva una richiesta di scambio; oggi logga (in Fase 3 aggiornerà lo stato energetico/batteria).

### 9.4 Funzioni MQTT
- **`have_connectivity()`** — vero se il nodo ha un **indirizzo IPv6 globale preferito** *e* una **default
  route** (cioè la rete RPL/6LoWPAN è salita). Gate prima di ogni operazione MQTT.
- **`publish_telemetry()`** — costruisce il JSON §4.1 (`node,ts,gen,cons,net,soc,cls,seq`) con `fmt_kwh` e
  lo pubblica su `community/<id>/telemetry` (QoS 0); il campo **`cls` è l'output del modello**
  (`ml_class_next()`, §9.2bis), non più la soglia, e nel calcolarlo **aggiorna `g_pred_cls`** (l'innesco
  della decisione di negoziazione anticipata). Memorizza `last_net_wh` (ora usato per `/surplus` e la
  telemetria, non più come innesco) e incrementa `seq` **solo se** il messaggio è stato accodato (così il
  PDR resta coerente).
- **`build_registry_json(buf,len)`** — produce il payload di **registrazione** §4.1
  (`node,type,cap_kwp,res[],proto[]`). È **condiviso**: lo usano sia la registrazione MQTT sia quella CoAP,
  unica fonte di verità del JSON.
- **`publish_registry()`** — pubblica una volta il registry su `community/registry` e alza il flag
  `registered`.
- **`mqtt_event(...)`** — handler asincrono degli eventi MQTT: su `CONNECTED` passa a `STATE_CONNECTED` e
  avvia il `pub_timer`; su `DISCONNECTED` sveglia il main per riconnettere; il ramo `PUBLISH` (messaggi in
  arrivo) **gestisce `community/<id>/status`** (Fase 3): azzera il watchdog, fa il parse del comando della
  cloud (`parse_status`) e — se valido — sveglia `negotiate_process` in modalità cloud-directed verso
  `get_from_addr`. (`community/price` per lo scenario 1 arriverà in Fase 4.)

### 9.5 Funzioni CoAP client + handler di risposta
- **`peer_global_from_nbr(ep, nbr_addr)`** — (Fase 2.3, **sostituisce `build_peer_ep`**) costruisce
  l'**endpoint CoAP globale di un vicino** dal suo indirizzo nella neighbor table: copia il **mio** prefisso
  /64 e sovrascrive gli ultimi 8 byte (l'**IID**) con quelli del vicino. **Portabile** (vale sui dongle
  nRF52840, IID da EUI-64): nessuna convenzione di indirizzo Cooja. Ritorna `false` se la rete non è pronta
  o se l'indirizzo coincide con questo nodo. La scelta del *quale* vicino contattare è del
  `negotiate_process`, che itera la neighbor table reale (§9.1) invece di indovinare gli indirizzi.
- **`client_surplus_handler(resp)`** — risposta alla `GET /surplus`: estrae il payload, lo converte con
  `parse_kwh_wh` in `g_peer_surplus_wh`, alza `g_surplus_valid`. Su `resp==NULL` = timeout (vicino assente).
- **`client_allocate_handler(resp)`** — risposta alla `POST /allocate`: logga il codice CoAP (o timeout).
- **`client_register_handler(resp)`** — risposta alla `POST /registry` verso la cloud (o timeout = cloud
  non raggiungibile).

> **Nota sui `static` e le globali `g_*`:** i protothread di Contiki **non preservano lo stack** tra i
> context switch, quindi le variabili che devono sopravvivere a un `PROCESS_WAIT`/`COAP_BLOCKING_REQUEST`
> sono dichiarate `static` (dentro i process) o globali (`g_deficit_wh`, `g_peer_surplus_wh`, …, per passare
> dati tra il main e il negoziatore). Non è uno stile sciatto: è **obbligatorio** in questo modello.

---

## 10. La Cloud App (Fase 3): comportamento, codice, `config.yaml`, `schema.sql`

> §10.1–10.6 descrivono il **comportamento e le decisioni** della control logic (quasi tutte
> implementate; resta solo il **bottone**; lo stato è indicato in ogni sottosezione).
> §10.7 è il **codice della Cloud App classe per classe**; §10.8–10.9 spiegano `config.yaml` e
> `schema.sql`. Il firmware del nodo è invece in §9.

### 10.1 La logica closed-loop (cos'è e perché)
Il bando chiede *"control logic closed-loop sugli attuatori"*. **Closed-loop (anello chiuso)** significa
che l'**uscita** (i comandi agli attuatori) dipende dall'**ingresso misurato** (i dati dei sensori), in un
ciclo continuo: l'attuazione cambia lo stato fisico, che alla misura successiva **rientra** nella decisione.
Mappato sul nostro sistema:

- **"Sensori"** = la **telemetria** che ogni nodo pubblica via MQTT (`gen, cons, net, soc, cls, seq`) →
  tabella `measurements`. È lo stato energetico letto dal campo.
- **"Attuatori"** = `/source` (sorgente attiva → **LED**) e l'allocazione `/allocate`; lo stato attuato è
  tracciato in `actuators`.
- **"Control logic"** = un **ciclo periodico** nella Cloud App (`ControlLogic`) che a ogni tick:

```
① LEGGI (sensori)   → query MySQL: ultima misura per nodo (net, surplus, soc); scarta i nodi "stale".
② CLASSIFICA        → surplus>+ε = DONATORE | deficit<−ε = RICHIEDENTE | else NEUTRO.
③ DECIDI (greedy)   → donatori ordinati per surplus DESC, richiedenti per deficit DESC;
                       per ogni richiedente R, finché ha deficit e ci sono donatori:
                         D = prossimo donatore;  q = min(surplus_residuo(D), deficit_residuo(R));
                         registra (D→R, q); scala i residui.
④ ATTUA (1+ attuatori)
      per ogni (D→R,q):  community/R/status = {get_from:D, get_from_addr:addr(D), amount:q}  +  PUT /source(R)="community" (LED verde)
      per ogni R scoperto: PUT /source(R)="grid"  (LED rosso, rete = backstop)
      aggiorna actuators.
⑤ RIPETI            → al tick dopo la NUOVA telemetria riflette lo stato attuato → torna a ①.
```

L'anello si chiude al passo ⑤: non è un comando "sparato una volta", è un controllo che **insegue** lo
stato della comunità. Un singolo tick può toccare **più attuatori** (più nodi messi VERDE/ROSSO insieme) →
è il *"modifica uno o più attuatori in base ai dati dei sensori"* del bando.

> **Stato: implementato ✅ (build OK).** Questo ciclo è il codice di `control/ControlLoop` (passi ①–⑤),
> che usa `Db.latestStates` (①, con filtro stale), `ControlLogic.match`+`decideSources` (②③), `Dispatcher`
> (④) e `Db.upsertActuator` (④). Schedulato in `App` ogni `control.loop_period_s`. Dettaglio in §10.7.

### 10.2 Architettura decisa: matching **solo nella cloud**, nodo **esecutore-client**
Convivono due livelli, con ruoli netti (decisi e **non** da re-litigare):

- **Nodo** — resta **semplice**. È **server CoAP** (`/surplus,/soc,/allocate,/source`) ed è **client CoAP**
  perché, su istruzione della cloud, esegue `GET /surplus` + `POST /allocate` verso il donatore indicato.
  Decide da solo chi contattare *solo* come **fallback** (watchdog) quando la cloud tace.
- **Cloud (`ControlLogic`)** — ha la **vista globale** (tutti i surplus/deficit in `measurements`) e fa il
  **matching greedy** (§10.1, passo ③). Poi **istruisce** il nodo richiedente via il topic
  **`community/<id>/status`** (che da "opzionale" diventa il **canale di comando** del matching): la cloud
  dice *chi* contattare e *quanto*, il nodo **esegue** la chiamata CoAP.

Flusso completo: telemetria (MQTT) → la cloud vede tutto → greedy → `community/R/status = {get_from:D,
amount:q}` → **il nodo R** fa `GET /surplus` su D + `POST /allocate` (← qui il nodo è **client CoAP**) →
`PUT /source` = `community` → LED verde.

**Conseguenza sul codice esistente:** il `negotiate_process` (2.3) è stato **mantenuto** e ora funziona in
**due modalità** (flag `g_have_target`): *cloud-directed* (contatta l'indirizzo del donatore indicato in
`community/<id>/status`) e *autonoma* (itera la *neighbor table* RPL — indirizzi reali dei vicini, §9.5 —
come **fallback P2P** se la cloud tace, §10.6). I due approcci sono compatibili.

> **Stato:** flusso ✅ **completo** (parsing validato su host; runtime end-to-end in Cooja da spuntare). Lato
> cloud: `RegistryResource` impara l'**indirizzo IPv6 reale** del nodo dal `POST /registry`
> (`NodeAddressRegistry`), `Dispatcher`/`publishStatus` lo mettono in `community/<id>/status` come
> `get_from_addr`. Lato nodo: `prosumer.c` si **sottoscrive** a `status`, fa il parse (`parse_status`) e
> contatta il donatore via CoAP; un **watchdog** riattiva la negoziazione autonoma se la cloud tace.

### 10.3 Cosa fa la Cloud Application (le 5 responsabilità)
1. **Ingest telemetria** (✅ fatto): `MqttIngest` → `measurements`. La "vista".
2. **Directory dispositivi** (✅ fatto): `RegistryResource` + registry MQTT → `devices`.
3. **Control logic closed-loop** (✅ build OK, 3.1–3.4/3.7): legge → matching greedy → attua → persiste (§10.1). Il cuore obbligatorio.
4. **CLI** (✅ fatto, 3.5): l'utente governa il sistema a runtime (§10.4).
5. **Metriche** (❌ Fase 4): durante gli stress test calcola latenza/PDR/import/self-consumption → `metrics`.

Sintesi: la cloud **osserva** (MQTT→MySQL), **decide** (matching), **comanda** (CoAP/MQTT→attuatori),
**si fa guidare** (CLI) e **si misura** (metrics). Il nodo è "stupido e autonomo"; la cloud è "intelligente
e globale".

### 10.4 Input utente via CLI (il minimo che soddisfa il bando) — ✅ fatto (3.5)
Il bando vuole che **un comando utente cambi la logica applicativa live**. Implementata in `cli/Cli.java`
(picocli), letta da **stdin** nel processo cloud (thread daemon, oggetti vivi → effetto immediato). I comandi:
- **`set-policy <fairness|soc|reciprocity>`** — cambia il **criterio di ordinamento** del matching
  (passo ③): stessi dati in ingresso, **allocazione diversa** in uscita. È il "vero" requisito input-utente.
- **`set-price <valore>`** — pubblica su `community/price` (`MqttIngest.publishPrice`): serve **doppio**, è
  input utente *e* innesca lo scenario di congestione della Fase 4 (i nodi reagiscono al prezzo).
- **`status`** — stampa la policy corrente + l'ultimo stato dei nodi attivi (`Db.latestStates`: net/soc),
  read-only, comodo per la demo.
- **`neighbors <id>`** — diagnostica di rete: la cloud risolve l'IPv6 reale del nodo
  (`NodeAddressRegistry`) e fa **GET CoAP `/neighbors`** verso di esso; il nodo serializza la propria
  neighbor table IPv6/RPL (una riga per vicino: `<indirizzo> <stato_NDP> <ruolo>`, con ruolo `parent`
  per il default router/uplink e `peer` per gli altri). L'**id** di ogni vicino lo annota la cloud via
  reverse-lookup per IID (`NodeAddressRegistry.idForAddress`) — il nodo conosce gli indirizzi, non gli
  id (li assegna la cloud per IID, Fase 3.9); `id=?` ⇒ vicino non registrato via CoAP (di solito il BR).
- *(non implementato, opzionale)* **`island <node> on|off`** — forzare un nodo a staccarsi (scenario "guasto").

### 10.5 Il bottone (override locale sul nodo) — ✅ (codice + verifica offline; runtime da spuntare)
Il **bottone** è sul *nodo* (Contiki **`button-hal`**, esempio del **Lab 2 Righetti**, slide 38) ed è un
**override locale**: fa *disobbedire* il nodo alla cloud, dimostrandone l'autonomia. Semantica scelta (una,
semplice, **visibile**):

> **Bottone = toggle "islanding".** Ogni **pressione** del tasto utente commuta il flag `g_override`
> (toggle a scatto, non va tenuto premuto): ON → il nodo si isola e gira su PV+batteria, **LED giallo**
> (o **spento** se la batteria è scarica = blackout); OFF → riconnesso (grid backstop → verde se la cloud
> lo serve). *(Dettaglio batteria/LED: §14.1–14.3.)*

**Isolamento completo dalla comunità** (altrimenti gli altri nodi continuerebbero a prendere energia dal
nodo islanded — bug osservato e corretto sul campo): la `§4.1` (telemetria) è **congelata**, quindi
l'override **non** è un campo del payload; invece il nodo **si presenta neutro** alla comunità e applica
l'isolamento localmente: (a) la telemetria riporta **`net=0`** → la cloud non lo abbina (né donatore né
richiedente); (b) **`/surplus`=0** → i peer non lo vedono come donatore; (c) **`/allocate` e `/source`
rifiutano con `5.03 Service Unavailable`** (`res-*.c` consultano `prosumer_override_active()`); (d) la
negoziazione P2P in uscita è sospesa (`!g_override`). Più robusto del flag e non tocca il contratto.

Implementazione: process dedicato `button_process` (eventi `button_hal_press/release/periodic_event`,
toggle su `press`, `unique_id == BUTTON_HAL_ID_USER_BUTTON`), `toggle_override()`. Perché questa scelta: è
**visiva** (il LED cambia subito → perfetta per la demo), è un **override reale** (il nodo disobbedisce →
autonomia edge), e si **collega** allo scenario "guasto" della Fase 4 (un nodo isolato = una forma di
intermittenza). Guida: `docs/guida_test_bottone.md`.

### 10.6 Il tradeoff e come l'abbiamo risolto (watchdog → fallback P2P)
Centralizzando la decisione nella cloud si **perderebbe resilienza**: se la cloud è giù (o la rete verso il
tun cade), un nodo che si limitasse ad aspettare `community/<id>/status` resterebbe bloccato e in deficit
finirebbe sulla rete (ROSSO). L'autonomia P2P è anche una bella storia per lo scenario "guasto" (Fase 4).

**Come l'abbiamo risolto (implementato):** il `negotiate_process` resta come **fallback autonomo**. Il nodo
conta gli slot dall'ultimo comando della cloud (`slots_since_status`, azzerato alla ricezione di `status` o
di un `PUT /source`); se supera `WATCHDOG_SLOTS` *e* il nodo è in deficit, riattiva la **logica 2.3** (itera
i vicini con la neighbor table RPL, best-effort a un salto). Si ottiene il **meglio dei due mondi** —
matching ottimo guidato dalla cloud quando c'è, sopravvivenza P2P quando non c'è — al costo di un contatore e
di un ramo `if` (~20 righe nel loop di slot di `prosumer.c`). È anche la base difendibile per lo scenario
"guasto" della Fase 4.

### 10.7 Il codice della Cloud App, classe per classe
Tutto in `cloud/src/main/java/com/comunita/` (package `com.comunita`, Maven, Java 17). Stack: **Paho**
(MQTT), **Californium** (CoAP), **Jackson** (JSON), **MySQL Connector/J + HikariCP** (DB), **SnakeYAML**
(config), **picocli** (CLI), **JUnit 5** (test).

**Entry point e configurazione**
- **`App.java`** — il `main`. In ordine: `Config.load()`; crea `Db` (pool HikariCP); avvia `MqttIngest`
  (`start()` → connette + sub `community/+/telemetry` e `community/registry`); avvia il `CoapServer`
  Californium su `coap.bind_address:port` con `RegistryResource` (`startCoapServer`); poi **cabla la
  Fase 3.7**: `ControlLogic` (con `setPolicy` da config), `Dispatcher(ingest, new CommandClient(), addresses)` (Fase 3.9: indirizzi dal `NodeAddressRegistry`),
  `ControlLoop(db, logic, dispatcher, stale_timeout_s)` e li **schedula** con uno
  `ScheduledExecutorService` ogni `control.loop_period_s` (`scheduleAtFixedRate`). **Avvia la CLI (3.5)**
  su un thread daemon (`Cli.loop` legge stdin, condivide `logic`/`ingest`/`db` vivi). Registra uno
  **shutdown hook** che ferma scheduler, ingest, CoAP server e pool; resta in attesa su un `CountDownLatch`
  (il processo vive finché non arriva Ctrl-C o `quit` dalla CLI).
- **`Config.java`** — wrapper minimale su `config.yaml`. `load()` legge `/config.yaml` dal classpath con
  SnakeYAML in una mappa annidata; `get(path…)` naviga la mappa chiave-per-chiave (errore chiaro se una
  chiave manca); `str(path…)` e `integer(path…)` sono gli accessor tipizzati (es. `cfg.str("mqtt","broker")`,
  `cfg.integer("control","loop_period_s")`). Niente POJO per sezione: navigazione per path.

**Ingest e directory (già Fase 1.6/2.6)**
- **`mqtt/MqttIngest.java`** (Paho `MqttCallback`) — `start()` connette al broker e si sottoscrive a
  telemetria + registry (QoS 0, auto-reconnect); `messageArrived()` smista per topic: `registry` →
  `Device` (Jackson) → `Db.upsertDevice`, altrimenti `Telemetry` → `Db.insertMeasurement` (un payload
  malformato viene **scartato** in `try/catch`, non abbatte l'ingest). **Novità 3.3 + flusso cloud-directed**:
  `publishStatus(node, getFrom, getFromAddr, amount)` pubblica `community/<node>/status`
  `{get_from,get_from_addr,amount,source:"community"}` (QoS 1) — il canale di comando del matching, con
  l'**indirizzo IPv6 reale** del donatore (da `NodeAddressRegistry`); riusa la stessa connessione. **Novità
  3.5**: `publishPrice(price)` pubblica `community/price` `{price,ts}` (QoS 1), azionato dalla CLI
  `set-price` e innesco dello scenario 1.
- **`coap/RegistryResource.java`** (Californium `CoapResource` su path `registry`) — `handlePOST()`
  deserializza il `Device`, **assegna l'id** dall'IID del *source address* (`IdAllocator`, Fase 3.9), lo
  scrive in `Device.node`, fa `Db.upsertDevice` → risponde `2.01 CREATED` **con l'id assegnato nel body**
  (text/plain; o `4.00` se il payload è invalido). È anche il **mirror CoAP** della registrazione MQTT
  (stessa riga `devices`, upsert idempotente) e impara l'**indirizzo IPv6 reale** del nodo dal source
  address (`getSourceAddress()`) salvandolo in `NodeAddressRegistry` — portabile (niente convenzione Cooja).
- **`coap/NodeAddressRegistry.java`** — directory in-memory `id-nodo → indirizzo IPv6` (`ConcurrentHashMap`),
  scritta dal thread CoAP e letta dal control loop. È il ponte che permette alla cloud di dire al richiedente
  l'indirizzo *vero* del donatore in `community/<id>/status` **e di mandare il `PUT /source` all'indirizzo reale** (3.9).
- **`coap/IdAllocator.java`** (Fase 3.9) — allocatore idempotente `IID→id`
  (`computeIfAbsent`+`AtomicInteger`, race-safe in una riga): assegna l'id logico ai nodi alla registrazione
  CoAP, idempotente per chip (riavvio del nodo → stesso id). Vedi §6bis.

**Control logic (Fase 3 — il cuore)**
- **`control/ControlLogic.java`** — la logica **pura** (nessun I/O), testabile:
  - `match(List<NodeState>) → List<Allocation>`: partiziona donatori (`net<-EPS_KWH`, surplus=`-net`) e
    richiedenti (`net>+EPS_KWH`, deficit=`net`); ordina i donatori per surplus DESC e i richiedenti con
    `requesterOrder()` (policy); per ogni richiedente attinge dai donatori (`min(surplus_residuo,
    deficit_residuo)`, **multi-donatore**) finché copre; importi via `round3()` (3 decimali). `EPS_KWH=0.05`.
  - `requesterOrder()`: il `Comparator` dipende dalla policy — `SOC` ordina per `soc` crescente, altrimenti
    (FAIRNESS/RECIPROCITY) per `net` (deficit) DESC.
  - `decideSources(nodes, allocations) → List<SourceCommand>`: per ogni richiedente, `community` se compare
    come `to` di un'allocazione, altrimenti `grid` (backstop). Donatori/neutri non comandati.
  - `setPolicy()/policy()`: la policy corrente (default `FAIRNESS`), il punto che la CLI (3.5) azionerà.
  - inner class `Donor`: holder **mutabile** del surplus residuo mentre si esauriscono i kWh di un donatore.
- **`control/Policy.java`** — enum `FAIRNESS | RECIPROCITY | SOC` (vedi §10.4; RECIPROCITY placeholder).
- **`coap/CommandClient.java`** (Californium `CoapClient`) — `putSource(ipv6, source)` fa `PUT /source`
  (CON, body `source=<…>`, content-format text) verso `coap://[<ipv6>]/source` → **LED**; ritorna `true`
  se la risposta è di successo, gestisce timeout/eccezioni con `false`. **Fase 3.9**: l'indirizzo è quello
  **reale** del nodo (dal `NodeAddressRegistry`, risolto dal `Dispatcher`), non più la convenzione Cooja
  `fd00::20N` — così funziona anche sui dongle nRF52840. Il **nodo**, per la negoziazione P2P, usa invece
  la *neighbor table* reale (§9.5), del tutto indipendente.
- **`control/Dispatcher.java`** — orchestrazione I/O: per ogni `Allocation` risolve l'indirizzo del donatore
  via `NodeAddressRegistry.get(from)` e chiama `MqttIngest.publishStatus(to, from, addr, amount)` (istruzione
  di scambio; se l'indirizzo è ignoto logga e il nodo userà il fallback); per ogni `SourceCommand` chiama
  `CommandClient.putSource` (LED). Solo invio: la decisione è già calcolata da `ControlLogic`.
- **`control/ControlLoop.java`** (`Runnable`, Fase 3.7) — un giro = `Db.latestStates` → `match` +
  `decideSources` → `Dispatcher.dispatch` → `Db.upsertActuator` per ogni sorgente. `run()` **cattura tutto**
  (un errore non deve fermare lo scheduler); `led(source)` mappa sorgente→colore (community=GREEN,
  battery=YELLOW, grid=RED) per la colonna `actuators.led`.

**CLI — input utente (Fase 3.5)**
- **`cli/Cli.java`** (picocli) — CLI interattiva su **stdin**, avviata da `App` su un thread daemon, che
  condivide gli oggetti **vivi** (`ControlLogic`, `MqttIngest`, `Db`) → effetto immediato. `loop()` legge
  riga per riga e dispatcha con `new CommandLine(this).execute(...)`; quattro sottocomandi: `set-policy
  <fairness|soc|reciprocity>` (→ `ControlLogic.setPolicy`, cambia l'ordinamento del matching live),
  `set-price <v>` (→ `MqttIngest.publishPrice` su `community/price`, è anche l'innesco dello scenario 1),
  `status` (→ `Db.latestStates`, stampa policy + net/soc dei nodi attivi) e `neighbors <id>`
  (→ `CommandClient.getNeighbors` GET CoAP `/neighbors` al nodo, stampa la neighbor table con id risolto
  per IID). `help`/`quit` gestiti nel loop. Soddisfa il requisito "input utente" del bando.

**Persistenza**
- **`db/Db.java`** (JDBC + HikariCP) — `insertMeasurement(Telemetry)` (telemetria, `ts=UTC_TIMESTAMP()`);
  `upsertDevice(Device)` (`devices`, upsert idempotente su `id`, `mapProtocol` fonde `proto[]`→both/mqtt/
  coap); **novità 3.4** `upsertActuator(node,source,led,last_cmd)` (`actuators`, upsert su `node`,
  `updated_at` UTC) e `latestStates(staleSeconds)` (ultima riga per nodo entro la finestra di stale →
  `List<NodeState>`); `close()` chiude il pool.

**Modelli** (`model/`) — i DTO/value object:
- **`Telemetry`** (POJO Jackson) — `node,ts,gen,cons,net,soc,cls,seq` (§4.1, dal JSON telemetria).
- **`Device`** (POJO Jackson) — `node,type,cap_kwp,res[],proto[]` (§4.1, dal JSON registry).
- **`NodeState`** (record) — `node,net,soc`: input del matching (+ costruttore 2-arg che default-a `soc=0.5`).
- **`Allocation`** (record) — `from,to,amount`: output del matching.
- **`SourceCommand`** (record) — `node,source`: sorgente decisa per un nodo (→ `PUT /source` + `actuators`).

### 10.8 `config.yaml` — la configurazione runtime (sezione per sezione)
`cloud/src/main/resources/config.yaml`, letto da `Config.java`. Cinque sezioni:
- **`mqtt`** — `broker` (`tcp://[::1]:1883`: da host si usa `::1`, **non** `localhost` che va su IPv4 e
  viene rifiutato, né `fd00::1` che è l'indirizzo lato-tun per il mote), `client_id`, e i `topics`
  (`registry`, `telemetry` con wildcard `+`, `price`).
- **`coap`** — `bind_address` (`fd00::1`, l'indirizzo lato-tun su cui il `CoapServer` ascolta `/registry`,
  raggiungibile dai nodi), `port` (5683), `registry_path`, e **`node_prefix`** (`fd00::`, **ora legacy/inutilizzato**
  dalla Fase 3.9: il `PUT /source` usa l'indirizzo **reale** del nodo dal `NodeAddressRegistry`, non più una convenzione).
- **`db`** — `jdbc_url`, `user`, `password`, `pool_size` (HikariCP).
- **`control`** — `policy` (`FAIRNESS|RECIPROCITY|SOC`, letta in `App` con `Policy.valueOf`),
  `loop_period_s` (cadenza del `ControlLoop`), `stale_timeout_s` (finestra oltre la quale un nodo è
  considerato spento → escluso dal matching, ~3× l'intervallo di telemetria atteso).
- **`codec`** — `JSON|CBOR`, la leva di encoding (sarà usata come meccanismo adattivo in Fase 4).

### 10.9 `schema.sql` — le 4 tabelle MySQL (tabella per tabella)
`db/schema.sql` (MySQL 8, §4.4). Quattro tabelle, una per "tipo di dato":
- **`devices`** (directory) — `id` PK, `type`, `protocol` (both/mqtt/coap), `resource` (CSV dei path/topic),
  `cap_kwp`, `registered_at`. La popola la **registrazione dinamica** (MQTT + CoAP, upsert idempotente).
- **`measurements`** (telemetria) — `id` auto, `node`, `ts` (DATETIME **UTC** = ora di arrivo lato cloud,
  per allineare Grafana), `gen,cons,net_load,soc,seq`, indice `(node,ts)`. La popola `MqttIngest`; la
  legge `Db.latestStates` (per il ciclo) e Grafana (pannello net-load).
- **`actuators`** (stato attuatori) — `node` PK, `source` (grid/community/battery), `led` (colore),
  `last_cmd`, `updated_at`. Una riga per nodo, aggiornata dal `ControlLoop` (3.4) a ogni ciclo.
- **`metrics`** (metriche stress) — `id` auto, `ts`, `scenario` (baseline/congestion/failure), `adaptive`
  (booleano), `latency_ms,pdr,msg_rate,self_cons,grid_import`, indice `(scenario,adaptive,ts)`. **Vuota
  finché non arriva la Fase 4**: le colonne `scenario`/`adaptive` servono alle query a due serie (con vs
  senza adattamento) in Grafana.

---

## 10bis. Il blocco ML in dettaglio: `train.ipynb`, `export_model.py`, `model.h`

> Il "cervello a bordo". Tre artefatti in `ml/` (+ la copia `firmware/prosumer/model.h`): il
> **notebook** Colab (consegna), lo **script** CLI equivalente, e l'**header C** generato. Tutto segue
> il workflow del **LAB 02 di Vallati** (*train in Python → assess → convert con emlearn → infer in C*).
> Il lato firmware che *usa* `model.h` è in §9.2bis.

### 10bis.1 Le feature e il target (condivisi)
Quattro feature, calcolabili a bordo dalla sola serie `net` (= `cons − gen`):
`lag1` (slot precedente), `lag48` (stesso slot di ieri, 48 slot semiorari fa), `roll6` (media dei 6
slot precedenti = 3 h), `hour` (ora del giorno). Target a 3 classi su `net` con soglia ε=0.05 kWh:
`net<−ε`→**surplus(0)**, `net>+ε`→**deficit(2)**, altrimenti **neutro(1)** — stessa convenzione di segno
del firmware (`EPS_WH=50`). **Split temporale** (mai casuale): train < 2012-07-01, test ≥.

### 10bis.2 `ml/export_model.py` — funzione per funzione
Script CLI riproducibile (`python3 ml/export_model.py --csv … --out-h ml/model.h --also firmware/prosumer/model.h`).
- **`label(net, eps)`** — applica la soglia ε e ritorna le classi 0/1/2 (vettorizzato su numpy).
- **`build_features(df, eps)`** — per **ciascun nodo** (`groupby('node')`, ordinato per timestamp) calcola
  `lag1=net.shift(1)`, `lag48=net.shift(48)`, `roll6=net.shift(1).rolling(6).mean()`, `hour` dal timestamp,
  e il `target`; concatena e fa `dropna` (le prime 48 righe per nodo). Il groupby evita che i lag
  "sconfinino" da un nodo all'altro.
- **`temporal_split(feat, split)`** — taglia in train/test sulla data (`< split` / `>= split`).
- **`train_tree(tr, max_depth=4, seed=42)`** — `DecisionTreeClassifier(max_depth=4, class_weight='balanced')`.
  `balanced` perché le classi sono sbilanciate (il deficit domina); `max_depth=4` = albero **interpretabile
  e portabile**.
- **`baseline_lag48(df)`** — baseline naïve: la classe di `lag48` (persistenza giornaliera) → la soglia che
  l'albero deve battere.
- **`export_header(clf, out_h, meta)`** — il **cuore del porting**: `emlearn.convert(clf, method='inline',
  dtype='float')` + `cmodel.save(file=out_h, name='energy_model')` genera l'header C; poi vi **antepone** un
  commento di metadati (modello, feature *in ordine*, accuratezza, semantica dell'output). `method='inline'`
  → header autocontenuto (solo `#include <stdint.h>`); `dtype='float'` → soglie/feature restano in `float`
  (i nostri kWh hanno decimali: la quantizzazione `int16` del metodo *loadable* li romperebbe).
- **`run(csv, …)`** — esegue la pipeline (load → features → split → train) e calcola le metriche
  (accuratezza albero vs baseline, matrice di confusione).
- **`main()`** — argparse (`--csv/--out-h/--also/--max-depth/--split`), invoca `run`, scrive `model.h` nei
  due path e stampa il riepilogo.

### 10bis.3 `ml/train.ipynb` — cella per cella (consegna Colab)
Il notebook è l'equivalente "narrato" dello script, **richiesto dal bando** (con dataset + licenza). Ordine:
1. **Markdown** — titolo, workflow LAB 02, **dataset Ausgrid + licenza CC BY 3.0 AU + link**.
2. `!pip install -q emlearn scikit-learn pandas matplotlib` (per Colab).
3. **Import** (`pandas`, `numpy`, `matplotlib`, `sklearn.tree`/`metrics`, `emlearn`).
4. **Load** `nodes.csv` (prova più path: locale, `/content`, ecc.) e mostra periodo/righe.
5. **Feature + target** (`label`/`build_features` come §10bis.1) + distribuzione delle classi.
6. **Split temporale** (train/test sulla data).
7. **Baseline** `lag48` (accuratezza di riferimento).
8. **Albero** + `classification_report` (precision/recall per classe).
9. **`ConfusionMatrixDisplay.from_predictions(...)`** (una riga, niente plot a mano).
10. **`feature_importances_`** (si vede che domina `lag1`) e **`export_text(clf)`** (l'albero in chiaro).
11. **Conversione**: `emlearn.convert(clf, method='inline', dtype='float').save('model.h', name='energy_model')`
    → stampa il `model.h` generato. In Colab: scarica `model.h` e copialo in `firmware/prosumer/`.
12. **Markdown** — nota sulla parità Python↔C.

### 10bis.4 `model.h` — cosa genera emlearn
Header **autocontenuto** (`#include <stdint.h>`), tre simboli:
- **`energy_model_tree_0(const float *features, int32_t n)`** (`static inline`) — l'albero come **cascata di
  `if/else`** sui valori `features[0..3]` = `{lag1, lag48, roll6, hour}` (le soglie sono i `float` imparati,
  es. `features[0] < -0.069500f`); ritorna l'indice di classe della foglia.
- **`energy_model_predict(const float *features, int32_t n)`** — l'API usata dal firmware: con un solo
  albero, raccoglie il "voto" e ritorna la classe (0/1/2). È ciò che `ml_class_next()` chiama (§9.2bis).
- **`energy_model_predict_proba(...)`** — variante con probabilità (non usata sul nodo).

> **Nota build (firmware):** col metodo `inline` **non** serve aggiungere emlearn ai `MODULES`/`-lm` del
> Makefile (header autocontenuto). Il codice generato ha un parametro non usato (`features_length`) → il
> `Makefile` aggiunge `CFLAGS += -Wno-unused-parameter` per non rompere la build se i warning sono errori.

### 10bis.5 Verifica di parità (perché ci fidiamo del porting)
Si compila `model.h` in un piccolo harness C, gli si danno le feature e si confrontano le
predizioni con `clf.predict()` di scikit-learn: **0 disallineamenti su 262.800 campioni** (tutte le righe
feature dei 5 nodi) + **0 su 3.360 slot embeddati** (5 nodi × 672, calcolando le feature come fa
`prosumer.c`). Quindi l'albero "a bordo" decide **esattamente** come quello addestrato in Python — la
conversione non introduce deriva. (Accuratezza test: **0.855**, baseline lag48 0.851.)

---

## 11. Le decisioni chiave (e il perché)

- **Mote `cooja` (nativo), non Sky/Z1:** MQTT client + CoAP server + CoAP client insieme non entrano
  nella ROM/RAM di Sky (48 KB). Il mote `cooja` gira come libreria sull'host → niente limiti.
- **Storage MySQL** (il bando lo impone; il lab usava InfluxDB — Grafana va con entrambi).
- **Cloud in Java** (Paho+Californium): scelta del gruppo; il lab mostrava Paho anche in Python.
- **Nodi con `printf` + `etimer`** (non le macro `LOG_*`): stile dei lab Righetti.
- **Dati embeddati nel firmware** (array C per nodo): simulazione autocontenuta e riproducibile.
- **ML → albero poco profondo, convertito con emlearn (LAB 02) → funzione C di soli confronti** (`model.h`): la decisione è a bordo, senza librerie ML pesanti a runtime.
- **JSON di default, CBOR come leva adattiva** sotto congestione (encoding motivato dal caso d'uso).
- **Latenza = RTT del CoAP CON lato cloud** (`System.nanoTime()` attorno alla richiesta Californium):
  un solo orologio, niente confronto ambiguo tra clock del mote e dell'host.

---

## 12. Mappa requisiti del bando → dove sono soddisfatti

| Requisito (bando) | Dove |
|---|---|
| MQTT **e** CoAP, scelta motivata | MQTT (Fase 1.4) ✅, CoAP (Fase 2) ✅; §3.5 |
| CoAP **server e client** | server `/surplus,/soc,/allocate,/source` ✅ (2.1/2.2) + client (interrogazione vicini ✅ 2.3 **neighbor table RPL**, `POST /registry` ✅ 2.5) + `/surplus` Observable ✅ (2.7) |
| Registrazione dinamica (MQTT **+** CoAP) | `community/registry` ✅ (2.4) + `POST /registry` ✅ (2.5) → cloud `MqttIngest`+`RegistryResource` → `devices` ✅ (2.6) |
| ML a bordo che decide | ✅ `model.h` sul nodo (albero), `cls` = output del modello in telemetria (3.6); parità Python↔C 0/262800 |
| Closed-loop control + input utente (CLI) | closed-loop ✅ (`ControlLogic` greedy+policy 3.1/3.2, `Dispatcher`+`CommandClient` 3.3, `actuators` 3.4, `ControlLoop` in `App` 3.7) + CLI ✅ `Cli` (3.5: set-policy/set-price/status); build Java + runtime da spuntare |
| 2 scenari di stress + 2 adattivi | ❌ congestione + guasto; rate/CBOR + degradazione (Fase 4) |
| Bottone **e** LED | LED ✅ (Fase 2.2, `/source`→`leds_set`); bottone/override ❌ (da fare) |
| Encoding motivato | JSON↔CBOR legato alla congestione (§3.6) |
| Web UI Grafana | pannello net-load ✅ (1.7), pannelli con/senza adattamento (Fase 4) |
| Notebook Colab + dataset | ✅ `ml/train.ipynb` (licenza CC BY 3.0 AU + link Ausgrid, esegue end-to-end, esporta `model.h`) + `ml/export_model.py` |
| Documento ≤10 pagine + zip, ≥4 gg prima | Fase 5 |

---

## 13. Glossario rapido

- **Prosumer:** utenza che produce e consuma energia.
- **net-load:** consumo − generazione; >0 deficit, <0 surplus.
- **WSN:** Wireless Sensor Network (la rete dei nodi).
- **Border Router (BR):** gateway tra la WSN e l'host.
- **tunslip6 / `tun0`:** ponte IP host↔WSN (`fd00::1`).
- **RPL / 6LoWPAN:** routing e IPv6 compresso per reti a basso consumo.
- **Broker (Mosquitto):** smista i messaggi MQTT tra publisher e subscriber.
- **Topic / QoS / retain:** canale, garanzia di consegna, ultimo messaggio conservato (MQTT).
- **CoAP CON/NON:** messaggio con/senza conferma; **Observe:** notifiche push su una risorsa.
- **JSON/CBOR:** encoding testuale / binario compatto.
- **PDR:** Packet Delivery Ratio (pacchetti consegnati / attesi), dai `seq`.
- **Self-consumption:** energia prodotta usata dentro la comunità.
- **Edge ML:** modello che decide sul dispositivo, non in cloud.
- **Closed-loop:** l'attuazione dipende dalla misura, in anello continuo.
- **M1…M5:** le milestone delle Fasi 1…5.

---

## 14. Aggiornamento 2026-06-24 — batteria, LED, bottone islanding, dataset PV-ricco

Questa sezione integra §9 (prosumer.c) e §3.9 (LED) con il lavoro più recente. **In sintesi**: ogni nodo ha ora una **batteria locale** che si frappone tra PV e rete/comunità; il **bottone** è diventato un toggle di **islanding**; il **LED giallo** è stato corretto per il dongle; il **dataset** è passato a un mix ricco di PV in finestra estiva.

### 14.1 Il modello batteria sul nodo (`prosumer.c`)

**Idea.** Prima il nodo poteva stare solo su *rete* (rosso) o *comunità* (verde): la batteria non esisteva, era una scritta. Ora la gerarchia di dispacciamento è quella reale di un prosumer:

```
PV → autoconsumo → batteria propria → comunità P2P → rete (backstop)
```

Il nodo **si auto-bilancia con la batteria PRIMA** di rivolgersi agli altri, e a tutti (telemetria, `/surplus`, matching cloud) riporta il **net residuo** *dopo* la batteria.

**`battery_dispatch(void)`** — chiamata **una volta per slot**, all'inizio del tick (prima di `publish_telemetry` e prima che una `GET /surplus` possa leggere lo stato). Costanti: `BATT_CAP_WH=8000` (8 kWh), `BATT_SHARE_SOC=0.50` (riserva del 50%). Stato: `g_soc` (carica `[0..1]`, init 0.50), `g_net_after_wh` (residuo), `g_discharge_wh` (Wh erogati nello slot), `g_blackout`.
- calcola `raw_wh = round((cons−gen)·1000)` (>0 deficit, <0 surplus) dello slot;
- **surplus** (`raw_wh<0`): carica la batteria **fino al 50%** (`reserve_wh=(0.50−g_soc)·CAP`, carica solo se la riserva non è piena); il surplus **oltre la riserva** diventa `g_net_after_wh<0` = offerta alla comunità → così il nodo **condivide solo con `soc≥0.50`** (più scambio P2P, batteria come sorgente primaria);
- **deficit** (`raw_wh>0`): scarica la batteria (`min(deficit, soc·CAP)`), `g_net_after_wh` = deficit **residuo** da chiedere a comunità/rete;
- clamp `g_soc∈[0,1]`; poi chiama `update_source_led()`.

**`update_source_led(void)`** — il LED in funzione dello stato, ricalcolato ogni slot (e a ogni toggle del bottone). Regole:
- **islanding** (`g_override`): **giallo** se la batteria regge (`g_net_after_wh≤0`), **spento** (`leds_off`) se è scarica e il deficit resta scoperto (blackout/load-shedding, con log una sola volta via `g_blackout`); mai verde/rosso (il nodo è isolato);
- **normale**: **giallo** se la batteria copre tutto da sola (`g_net_after_wh==0 && g_discharge_wh>0`, cloud silente); altrimenti **non tocca il LED** → ci pensa il `PUT /source` della cloud (verde=comunità / rosso=rete). Questo compone senza conflitti: "batteria copre tutto" coincide con "residuo≈0 → la cloud non manda comandi".

**`is_daytime(void)`** — `bool`: ricava l'ora dallo slot (`(slot%48)/2`, come la feature ML `hour`) e ritorna `hour∈[6,20)`. Va in telemetria come `"day":1|0`.

**Effetti sulle funzioni esistenti** (§9):
- **`publish_telemetry`**: `net` riportato = `g_net_after_wh` (residuo dopo batteria; `gen`/`cons` restano grezzi), `soc` = `g_soc` **reale** (non più `SOC_PLACEHOLDER`), + campo `"day"`; `last_net_wh = g_net_after_wh` (per i trigger).
- **`prosumer_surplus_str`** (risorsa `/surplus`): ritorna il **surplus residuo** = `−g_net_after_wh/1000` (offre ai peer solo ciò che resta dopo aver caricato la batteria).
- **`prosumer_soc_str`** (risorsa `/soc`): ritorna `g_soc` reale.
- **Trigger ML della negoziazione anticipata**: ora **gated dalla batteria** — scatta solo se `g_pred_cls==ML_DEFICIT` **e** `forecast_deficit_wh() > g_soc·BATT_CAP_WH`, e chiede solo il **residuo** (`forecast − batteria`). Se la batteria copre la previsione, non negozia.

> **Nota cloud:** nessuna modifica al codice Java. La cloud matcha su `measurements.net_load`, che ora è il residuo → abbina deficit/surplus *residui*, esattamente ciò che vogliamo. La `Policy.SOC` diventa **reale** (prima ordinava su un `soc` placeholder).

### 14.2 Il LED giallo sul dongle nRF52840 (fix hardware)

Sul mote `cooja` `LEDS_YELLOW` è definito (`LEDS_CONF_YELLOW=2`) e `leds_set` funziona. Sul **dongle** invece `LEDS_CONF_YELLOW` **non esiste** → `LEDS_YELLOW = LEDS_COLOUR_NONE = 0` → `leds_set(LEDS_YELLOW)` **non accende nulla** (era il bug "il giallo non si vede"). Il LED RGB del dongle è `negative_logic` (gestito da leds-arch) e il giallo = rosso+verde dello stesso RGB. Verificato sul campo (con l'app diagnostica throwaway `firmware/led-test/`) che la chiamata giusta è **`leds_single_on(LEDS_YELLOW)`**, da precedere con `leds_off(LEDS_ALL)` perché `leds_single_on` **non spegne** gli altri LED:

**`led_yellow(void)`** = `leds_off(LEDS_ALL); leds_single_on(LEDS_YELLOW);`. Usata nei 3 punti che prima facevano `leds_set(LEDS_YELLOW)` (`update_source_led` ×2 + `prosumer_set_source` caso `battery`). Rosso/verde restano `leds_set(LEDS_RED|LEDS_GREEN)`. Portabile: su cooja `LEDS_YELLOW` è un indice valido, quindi `leds_single_on(LEDS_YELLOW)` accende comunque il giallo.

### 14.3 Il bottone = islanding (`button_process` + `toggle_override`)

Il bottone non significa più "usa la batteria" (ora la batteria si usa da sola): significa **islanding** = isolarsi da comunità e rete. **`button_process`** (process dedicato, stile Lab 2 `button_hal`) ora commuta su **pressione** (`button_hal_press_event`) ed è un **toggle a scatto** (un click entra, il successivo esce; non va tenuto premuto; release/periodic sono solo log).

**`toggle_override(void)`**:
- **ON**: `g_override=true`; log `ISLANDING ON: scollegato da comunità e rete, autonomo su PV+batteria`; chiama `update_source_led()` → giallo se la batteria regge, spento se scarica. **Isolamento completo dalla comunità** (altrimenti gli altri nodi continuerebbero a prendere energia dal nodo islanded): (a) la P2P *in uscita* è sospesa (guard `!g_override` su ramo cloud-directed e watchdog); (b) la **telemetria** presenta `net=0` (neutro) → la cloud non lo abbina come donatore/richiedente (non c'è bisogno di un flag dedicato); (c) **`/surplus`** ritorna 0 → i peer non lo vedono come donatore; (d) **`res-allocate`** e **`res-source`** rifiutano con **5.03**. Internamente la batteria continua a girare e il LED usa il residuo *reale* (per il blackout): l'eventuale surplus PV oltre la riserva è curtailato, l'eventuale deficit oltre la batteria è load-shed.
- **OFF**: `g_override=false`; LED **rosso** (riconnesso, grid backstop → la cloud può servirlo dalla comunità = verde al prossimo ciclo); log `ISLANDING OFF`.

Tabella LED risultante: normale → giallo (batteria copre) / verde (comunità) / rosso (rete); islanding → giallo (batteria) / **spento** (batteria scarica). Verde/rosso non compaiono mai in islanding.

### 14.4 Le risorse CoAP del nodo, file per file (`firmware/prosumer/resources/`)

Tutte le risorse usano il modulo `coap-engine` di Contiki-NG e leggono/scrivono lo stato del nodo tramite l'interfaccia `prosumer-app.h` (le `prosumer_*` vivono in `prosumer.c`). Sono attivate da `prosumer.c` con `coap_activate_resource`.

- **`res-surplus.c`** — `GET /surplus`, **Observable** (`EVENT_RESOURCE` con attributo `obs`, Fase 2.7). `res_get_handler` scrive il valore di `prosumer_surplus_str` (surplus **residuo dopo batteria** in kWh "S.mmm", >0 offre / <0 chiede) con content-format `TEXT_PLAIN`. `res_event_handler` chiama `coap_notify_observers(&res_surplus)`: è innescato da `prosumer.c` (`notify_surplus_observers` → `res_surplus.trigger()`) **push-on-delta** quando il surplus varia oltre `SURPLUS_OBS_DELTA_WH`=50 Wh. È la risorsa che un peer interroga per sapere quanto può cedere.
- **`res-soc.c`** — `GET /soc` (RESOURCE normale). `res_get_handler` scrive `prosumer_soc_str` (stato di carica **reale** `[0..1]`, "0.mmm", `TEXT_PLAIN`). Usata diagnosticamente e dalla policy SOC (la cloud però legge il `soc` dalla telemetria, non da qui).
- **`res-allocate.c`** — `POST /allocate`, **CON**. `res_post_handler` legge i tre parametri form `from`, `to`, `amount` (`coap_get_post_variable`), li valida (lunghezze nei buffer), poi chiama `prosumer_on_allocate(from,to,amount)` (per ora **logga** lo scambio) → risponde `2.04 CHANGED` (o `4.00` se mancano i parametri). È l'endpoint che il *donatore* riceve quando il richiedente conferma uno scambio.
- **`res-source.c`** — `PUT /source`, **CON** → **LED**. `res_put_handler`: **se il nodo è in islanding** (`prosumer_override_active()`) risponde **5.03 Service Unavailable** (il comando della cloud non può cambiare la sorgente di un nodo isolato); altrimenti legge il parametro form `source` e chiama `prosumer_set_source(sb)` → accende il LED (grid=rosso `leds_set`, community=verde `leds_set`, battery=giallo `led_yellow`) → `2.04 CHANGED` (o `4.00`). È l'attuatore comandato dalla cloud (`CommandClient.putSource`).
- **`res-neighbors.c`** — `GET /neighbors` (diagnostica). `res_get_handler` itera la **neighbor table IPv6/RPL** (`uip_ds6_nbr_head/next`) e serializza una riga per vicino `"<indirizzo> <stato_NDP> <ruolo>"` dove `<ruolo>` è `parent` per il default router (BR/uplink, `uip_ds6_defrt_choose`) o `peer` per gli altri; `state_str` mappa lo stato NDP (REACHABLE/STALE/…). Sola lettura, self-contained (non tocca lo stato prosumer). La CLI `neighbors <id>` la interroga e annota l'id di ogni vicino per IID (`NodeAddressRegistry.idForAddress`).

### 14.5 Il dataset PV-ricco (`data/prepare.py`)

**Perché è cambiato.** Coi 5 Customer precedenti (1,3,299,300,6) in finestra **invernale** (2010-07), il PV generava solo **~14%** del consumo della comunità → il `net` era quasi sempre deficit → il LED restava ~80-95% sul **rosso** (rete), pochissimo verde/giallo. Misurato che **non era un problema di tuning** (batteria più grande spostava il grid dal 95% al 94%): mancava proprio il solare nella finestra.

**La modifica.** `PINNED_CUSTOMERS=[157,75,24,300,3]` — un **mix ricco di PV**: 3 donatori net-positivi a gennaio (157=PV 384% del consumo, 75=162%, 24=161%) + 2 richiedenti (300≈37%, 3≈41%). Nuovo argomento **`--start YYYY-MM-DD`** (default `DEFAULT_START="2012-01-05"`, **estate**) che filtra la finestra: in `export_header`, `window = common[common>=start][:n_slots]` (con `--start ''` si torna all'inizio dell'asse comune). Risultato: PV ≈ **164%** del consumo → batterie che si riempiono, surplus reale da scambiare.

**Il finding sullo scaglionamento.** Con i nodi **sincroni** (tutti allo stesso slot) il verde resta basso (~5%) perché hanno surplus e deficit *negli stessi istanti* → niente da scambiare, serve la batteria. Ma sui dongle reali i nodi si accendono **uno alla volta** (lo si fa già per evitare la congestione al join): ognuno parte a un punto diverso della propria serie di 14 giorni → i cicli giorno/notte si **desincronizzano** → quando un nodo è a "mezzogiorno" (surplus) un altro è a "notte" (deficit) → **scambio P2P reale**: misurato verde **40-45%** e grid **10-15%** (contro 5%/49% in lockstep). Quindi sull'hardware il verde è dominante. *(`node_data.h` è stato rigenerato e ricommittato; `model.h` è stato **ri-addestrato** sul nuovo dataset (`max_depth=4`, acc 0.855 vs baseline 0.851, parità Python↔C 0/262800 verificata).)*

### 14.6 Mappa rapida: cosa è cambiato dove

| File                                                     | Modifica                                                                                                                                                                                                                                                                                                                            |
| ----------------------------------------------------------| -------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| `firmware/prosumer/prosumer.c`                           | `battery_dispatch`, `update_source_led`, `is_daytime`, `led_yellow` (nuove); `toggle_override`/`button_process` (islanding su pressione); `publish_telemetry` (net=residuo, soc reale, `day`); `prosumer_surplus_str`/`prosumer_soc_str` (valori reali); trigger ML gated dalla batteria; `BATT_CAP_WH=8000`, `BATT_SHARE_SOC=0.50` |
| `firmware/prosumer/resources/res-surplus.c`, `res-soc.c` | ritornano i valori reali (surplus residuo, soc reale) — invariate nella forma                                                                                                                                                                                                                                                       |
| `data/prepare.py`                                        | `PINNED_CUSTOMERS=[157,75,24,300,3]`, `DEFAULT_START`, arg `--start`                                                                                                                                                                                                                                                                |
| `firmware/prosumer/node_data.h`                          | rigenerato (5 nodi PV-ricchi, finestra 2012-01-05→01-18)                                                                                                                                                                                                                                                                            |
| `scripts/demo_up.sh`, `demo_services.sh`                 | default `PREFIX=fd11::1/64` (evita collisione fd00)                                                                                                                                                                                                                                                                                 |
| **cloud Java**                                           | **nessuna modifica** (matcha sul residuo, `Policy.SOC` ora reale)                                                                                                                                                                                                                                                                   |
