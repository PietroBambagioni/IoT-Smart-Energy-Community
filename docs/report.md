# Comunità Energetica Peer-to-Peer — Relazione di progetto IoT 2026

> **Gruppo da 2** — caso d'uso: *Distributed Energy Systems*.
> Vincolo di consegna: documento **max 10 pagine**. Budget per sezione indicato nei commenti `<!-- ... -->` (da rimuovere in fase di impaginazione).

<!-- ============================================================
BUDGET PAGINE (target finale, 10 pagine):
  §1 Introduzione + caso d'uso ............ 0,75
  §2 Architettura ......................... 1,5
  §3 Nodi (firmware/ML/batteria/bottone) .. 2,0
  §4 Protocolli + registrazione + encoding  1,5
  §5 Cloud App (ingest/control/CLI) ....... 1,5
  §6 Stress test + adattivi + risultati ... 2,0
  §7 Conclusioni .......................... 0,25
Lo scheletro tiene tutte le voci obbligatorie del bando (§13 del piano).
============================================================ -->

---

## 1 · Introduzione e caso d'uso

<!-- 0,75 pag — scrivibile ora -->

Il progetto implementa e valuta sperimentalmente una **comunità energetica peer-to-peer (P2P)** nel dominio *Distributed Energy Systems*: un insieme di nodi *prosumer* (consumatori che producono anche energia, tramite fotovoltaico) che coordinano fra loro lo scambio di energia per **massimizzare l'autoconsumo della comunità** e ridurre il prelievo dalla rete.

Ogni nodo (a) simula la propria generazione fotovoltaica e il consumo a partire da dati reali del dataset Ausgrid *Solar home electricity data*, campionati a 30 minuti ed embeddati nel firmware (`node_data.h`, 5 nodi × 672 slot); (b) **prevede a bordo, con un albero di decisione addestrato in Colab e portato a codice C con emlearn**, la classe (surplus/neutro/deficit) del net-load del prossimo intervallo, e **usa tale previsione per decidere** se avviare *in anticipo* una negoziazione di scambio (`g_pred_cls == ML_DEFICIT` → `negotiate_process`), gated dallo stato della batteria; (c) pubblica la telemetria su `community/<id>/telemetry` via **MQTT** (campo `seq` monotòno per il calcolo del PDR); (d) negozia gli scambi con i vicini via **CoAP**, in cui agisce sia da **server** (espone `/surplus`, `/soc`, `/allocate`, `/source`, `/neighbors`) sia da **client** (`GET /surplus` + `POST /allocate` confirmable verso il donatore). Una **Cloud Application** in Java (Eclipse Paho + Eclipse Californium) raccoglie i dati in **MySQL**, esegue una *control logic* closed-loop che abbina surplus e deficit e attua sugli attuatori, espone una **CLI** (picocli) per l'input utente e alimenta i pannelli **Grafana**.

Il sistema è progettato per il deployment su **dongle nRF52840** reali (5 prosumer + 1 border router, accesso esterno via *border router* + `tunslip6`) ed è stato validato sia in **Cooja/Contiki-NG** sia **su hardware fisico**. Coerentemente con la natura del caso d'uso — molti nodi che riportano periodicamente lo stato a un collettore (pattern *many-to-one*) e pochi scambi punto-punto attivati a domanda (pattern *request/response*) — si adottano **entrambi** i protocolli applicativi richiesti dal bando, con i ruoli motivati in §4.

L'evaluation (§6) dimostra non solo il corretto funzionamento, ma anche il comportamento del sistema **sotto stress**: due scenari (congestione di rete e guasto/intermittenza dei nodi) e due **meccanismi adattivi**, confrontati con e senza adattamento.

---

## 2 · Architettura del sistema

<!-- 1,5 pag — scrivibile ora. Includere lo schema a 3 piani (figura). -->

Il sistema è organizzato in **tre piani** che comunicano attraverso il *tunnel* IPv6 del border router (`tunslip6`, prefisso `fd00::/64` o `fd11::/64` per evitare collisioni con la LAN host):

**1. Piano dei nodi (`firmware/prosumer/`, C su Contiki-NG, piattaforme `cooja` e `nrf52840`).** Il firmware è organizzato in più `process` Contiki cooperativi (telemetria/slot, `negotiate_process`, `register_process`, `button_process`). Ogni nodo legge i dati PV/consumo **embeddati** in `node_data.h`, prevede a bordo con `model.h` la classe del prossimo net-load e dispone di una **batteria locale** (`battery_dispatch()`, gerarchia PV → batteria → comunità → rete, riserva al 50% del SoC). È **client MQTT** (telemetria + registrazione) e contemporaneamente **server e client CoAP** (espone `/surplus` *Observable*, `/soc`, `/allocate`, `/source`, `/neighbors`; in deficit itera la *neighbor table* IPv6/RPL e interroga i vicini). Interagisce con l'utente fisico tramite **bottone** (islanding manuale, `button_hal`) e **LED** (sorgente attiva: rosso=rete, verde=comunità, giallo=batteria).

**2. Piano cloud (`cloud/`, Java/Maven, package `com.comunita`).** `MqttIngest` (Eclipse Paho) sottoscrive `community/+/telemetry` e `community/registry` e persiste in MySQL via `Db` (pool HikariCP); `RegistryResource` (Eclipse Californium) è il server CoAP `POST /registry` che **assegna dinamicamente l'id** del nodo sull'IID/EUI-64 del *source address* (`IdAllocator` idempotente); `CommandClient` (Californium) è il client verso gli attuatori (`PUT /source` confirmable). La *control logic* (`ControlLogic.match()` greedy + `Policy` commutabile) abbina surplus e deficit, `Dispatcher` invia i comandi sui due canali e `ControlLoop` (Runnable) orchestra il ciclo closed-loop su `ScheduledExecutorService`. La `Cli` (picocli, thread su stdin) fornisce l'input utente a runtime.

**3. Piano persistenza/UI.** MySQL con 4 tabelle (`devices`, `measurements`, `actuators`, `metrics`; `measurements.net_load = GC + CL − GG`) e Grafana con datasource MySQL (Session timezone = UTC) per i pannelli di metriche, parametrizzati per `$scenario` e `$adaptive` (confronto con/senza adattamento).

<!-- FIGURA: inserire lo schema a 3 piani (cfr. §4 "System scheme" del bando). -->

**Flusso dati principale.** I nodi pubblicano telemetria su `community/<id>/telemetry` → la cloud la persiste in `measurements` → il control loop legge lo stato più recente, calcola il matching e attua via `community/<id>/status` (MQTT, istruzione di scambio) + `PUT /source` (CoAP, LED) → il nodo richiedente negozia direttamente con il donatore (CoAP `GET /surplus` + `POST /allocate`). Grafana legge da MySQL.

---

## 3 · Nodi prosumer (firmware)

<!-- 2 pag — scrivibile ora. -->

### 3.1 Dati embeddati e modello batteria
I dati di generazione e consumo provengono dal dataset Ausgrid (§Riferimenti) e sono pre-elaborati offline dalla pipeline `data/prepare.py`, che produce sia il parquet per il training sia l'header C `node_data.h` (`N_NODES = 5`, `N_SLOTS = 672`, slot da 30 min). Per avere energia fotovoltaica realmente eccedentaria — condizione necessaria perché la negoziazione P2P si attivi — i 5 *Customer* sono fissati su un mix ricco di PV (3 donatori net-positivi + 2 richiedenti) in una finestra estiva, con generazione pari a circa il **164% del consumo** aggregato. I dati sono embeddati come array C per nodo, così la simulazione è **autocontenuta** e riproducibile.

Ogni nodo dispone di una **batteria locale** (`battery_dispatch()`, eseguita una volta per slot prima della telemetria). La gerarchia di dispatch è **PV → batteria → comunità → rete**: in surplus il nodo carica la batteria fino a una **riserva del 50%** del SoC e offre alla comunità solo l'eccesso; in deficit scarica la batteria e chiede ai vicini solo il **residuo** non coperto. Il SoC (`/soc`) è quindi uno stato reale `[0,1]` e il `net` riportato in telemetria è il **residuo dopo la batteria**, cioè il carico netto effettivamente presentato a comunità e rete.

### 3.2 Machine Learning a bordo e decisione autonoma
Il modello è un **albero di decisione** (`max_depth = 4`) addestrato nel notebook Colab `ml/train.ipynb` con uno **split temporale** (train < `2012-07-01`, test ≥, mai casuale, per non avere *leakage* sul tempo). Le feature sono il net-load a *lag* 1 e 48 slot (slot precedente e stesso slot del giorno prima), una media mobile a 6 slot e l'ora del giorno; il target è la classe a 3 valori **surplus / neutro / deficit** del prossimo slot. Il modello è portato a bordo con **emlearn** (metodo del LAB 02), che genera `model.h` come funzione C di soli confronti `if/else`. La **parità Python↔C è verificata su 0/262800 campioni**; l'albero a bordo ottiene accuratezza 0,855 contro la baseline *lag-48* a 0,851. Il margine è contenuto perché, con tre impianti PV fortemente periodici, la persistenza giornaliera (lag-48) è già molto accurata: l'albero la supera mantenendo una **parità bit-esatta** col codice C generato — condizione necessaria per un'inferenza affidabile a bordo.

Il punto qualificante è che la previsione **muove un comportamento**, non è solo un campo di telemetria: quando il modello prevede deficit per il prossimo slot (`g_pred_cls == ML_DEFICIT`) e la batteria non è in grado di coprirlo, il nodo avvia *in anticipo* la ricerca di un donatore (`negotiate_process`), invece di reagire al deficit già manifestato. Questo realizza il requisito di bando *"forecasting some metrics and making a decision directly on the IoT device"*: la decisione è presa **sul nodo**, in autonomia dalla cloud.

### 3.3 Bottone e LED
Il **bottone** (modulo `button_hal`, stile LAB 2) implementa l'**islanding manuale**: a ogni pressione commuta (`toggle`) lo stato di *override*. In islanding il nodo si scollega da rete e comunità e gira su **PV + batteria**: la negoziazione P2P è sospesa e il server CoAP rifiuta i comandi della cloud (`PUT /source` → `5.03 Service Unavailable`). Il **LED** segnala la **sorgente attiva** — rosso = rete, verde = comunità, giallo = batteria. Sul dongle nRF52840 il giallo non è un colore predefinito e si ottiene con `leds_single_on(LEDS_YELLOW)` preceduto da `leds_off(LEDS_ALL)`; in islanding il LED è giallo finché la batteria regge e si spegne in caso di *blackout* (batteria scarica). Bottone e LED soddisfano il requisito di bando *"Button **and** LED interactions must be used"*.

---

## 4 · Protocolli, registrazione dinamica ed encoding

<!-- 1,5 pag — scrivibile ora. SEZIONE PESATA NELLA VALUTAZIONE (scelte motivate). -->

### 4.1 Scelta motivata MQTT + CoAP
Il bando impone, per il *group project*, di adottare **entrambi** i protocolli con scelta motivata. La motivazione segue i due pattern di traffico del caso d'uso:

- **MQTT per la telemetria *many-to-one*.** Tutti i nodi pubblicano periodicamente il proprio stato verso un unico collettore (la cloud); il modello **publish/subscribe** con broker disaccoppia i produttori dal consumatore, scala con il numero di nodi e tollera la natura *fan-in* del flusso. I nodi pubblicano su `community/<id>/telemetry`; la cloud riceve l'innesco dei comandi e i prezzi tramite gli stessi topic (`community/<id>/status`, `community/price`).
- **CoAP per la negoziazione *punto-punto* a domanda.** Lo scambio di energia è un'interazione **request/response** fra due nodi specifici, attivata solo quando serve. CoAP, RESTful e su UDP, è adatto a risorse vincolate e fornisce i messaggi **confirmable (CON)** per le operazioni critiche (`/allocate`, `/source`) e l'**Observe** per il monitoraggio push di `/surplus`. Come richiesto, ogni nodo implementa **sia il server CoAP** (espone sensori/attuatori come risorse) **sia il client CoAP** (interroga e alloca verso i vicini).

Un effetto collaterale osservato sull'hardware conferma la scelta: sotto congestione al *join*, MQTT-su-TCP è la parte fragile (handshake/ACK affidabili sulla mesh multi-hop si perdono), mentre **CoAP-su-UDP sopravvive** — i nodi temporaneamente senza MQTT rispondono comunque alle `GET /surplus`. La complementarità dei due protocolli è quindi anche una proprietà di robustezza.

### 4.2 Registrazione dinamica dei dispositivi
La directory dei dispositivi (`devices`) si popola dinamicamente al boot su **entrambi** i canali, come richiesto dal bando: via MQTT con il topic di registrazione `community/registry` e via CoAP con `POST /registry` verso la cloud, che agisce da **CoAP server di registrazione**. L'upsert è idempotente (`INSERT ... ON DUPLICATE KEY`), così i due canali colpiscono la stessa riga senza duplicati.

L'**id logico del nodo è assegnato dalla cloud**, non cablato nel firmware: al `POST /registry` la cloud lo deriva dall'IID/EUI-64 del *source address* (stabile per chip) tramite `IdAllocator` e lo restituisce nella risposta `2.01`. Questo consente di flashare un **firmware identico su tutti i dongle** evitando collisioni di id (e il conseguente *flapping* dei `client_id` MQTT) — proprietà verificata sul campo con 5 prosumer registrati con id distinti e stabili.

### 4.3 Encoding motivato
L'encoding di default è **JSON**, con chiavi corte e stabili (`net`, `gen`, `cons`, `soc`, `seq`): leggibile in fase di sviluppo/debug e direttamente ispezionabile con `mosquitto_sub`. Per il caso d'uso — nodi vincolati e, sotto stress, canale radio congestionato — si prevede **CBOR** come **leva adattiva** (Content-Format CoAP `50` JSON / `60` CBOR): la rappresentazione binaria riduce i byte per messaggio mantenendo lo stesso schema di chiavi, così il parser non va riscritto passando da un encoding all'altro. La scelta è quindi *use-case driven*: JSON per la chiarezza in regime normale, CBOR per ridurre l'occupazione di banda durante la congestione (§6.2).

---

## 5 · Cloud Application

<!-- 1,5 pag — scrivibile ora. -->

### 5.1 Ingest e persistenza MySQL
`MqttIngest` registra un `MqttCallback` Paho sottoscritto a `community/+/telemetry` e `community/registry`, instradando per topic: la telemetria è deserializzata nel POJO `Telemetry` (Jackson) e inserita in `measurements`; i messaggi di registrazione aggiornano `devices`. La persistenza passa da `Db` (pool **HikariCP**). La colonna `measurements.ts` è valorizzata con l'`UTC_TIMESTAMP()` del server DB, così tutti gli istanti condividono **un unico orologio in UTC** (scelta necessaria perché Grafana filtra i range in UTC); il `net_load` salvato è il `net` già calcolato a bordo dopo la batteria. Un payload non valido viene scartato senza abbattere l'ingest.

### 5.2 Control logic closed-loop
Il cuore della cloud è un anello **closed-loop** schedulato (`ControlLoop` su `ScheduledExecutorService`, periodo `control.loop_period_s`). A ogni ciclo: (1) `Db.latestStates()` legge l'ultimo stato per nodo entro una finestra di *staleness* (i nodi silenti escono dal matching); (2) `ControlLogic.match()` — funzione **pura**, testata con JUnit — partiziona donatori e richiedenti, li ordina e alloca `min(surplus, deficit)` con strategia **greedy multi-donatore**, lasciando il deficit residuo al *backstop* di rete; (3) `decideSources()` determina la sorgente per nodo (servito → comunità, scoperto → rete); (4) `Dispatcher` attua sui due canali — pubblica l'istruzione di scambio su `community/<id>/status` (con l'**indirizzo IPv6 reale** del donatore, risolto da `NodeAddressRegistry`) e invia `PUT /source` confirmable per pilotare il **LED**; (5) `Db.upsertActuator()` persiste sorgente/LED in `actuators`. La priorità dei richiedenti è governata da una `Policy` commutabile a runtime (`FAIRNESS` per deficit decrescente, `SOC` per batteria più scarica prima, `RECIPROCITY`). Il controllo è quindi **centralizzato nella decisione** ma con **esecuzione P2P**: è la cloud a stabilire chi-contatta-chi, ma lo scambio avviene direttamente fra i due nodi via CoAP.

### 5.3 Input utente (CLI)
L'input utente richiesto dal bando è una **CLI** (`Cli`, picocli) eseguita su un thread daemon su stdin, con accesso diretto agli oggetti vivi del processo cloud: `set-policy <fairness|soc|reciprocity>` cambia la politica di matching a caldo, `set-price <v>` pubblica su `community/price` (ed è anche l'**innesco del burst** dello scenario di congestione, §6.2), `status` stampa l'ultimo stato dei nodi, `neighbors <id>` interroga via CoAP la *neighbor table* del nodo indicato.

---

## 6 · Valutazione sperimentale: stress test e meccanismi adattivi

<!-- 2 pag — DA COMPLETARE DOPO LE RUN DELLA FASE 4. Placeholder con la metodologia già fissata. -->

### 6.1 Metriche e metodologia
<!-- Latenza = RTT CoAP CON lato cloud; PDR dai seq; msg/sec; self-consumption; grid import.
     Per ogni meccanismo: stessa durata/seed, una run SENZA e una CON adattamento. -->

### 6.2 Scenario 1 — Congestione di rete
<!-- Burst sincronizzato al cambio di community/price + rate alto.
     Meccanismo adattivo 1: rate dinamico / send-on-delta (+ backoff+jitter+watchdog MQTT
     già in firmware) (+ CBOR opzionale). -->
<!-- RISULTATI: tabella + grafico Grafana con/senza (msg/s, PDR, latenza). DA INSERIRE. -->

### 6.3 Scenario 2 — Guasto / intermittenza
<!-- Spegnimento mote / perdita radio. Cloud marca il nodo stale.
     Meccanismo adattivo 2: degradazione control logic (esclude stale, surplus decaduto)
     + CON sui critici. -->
<!-- RISULTATI: tabella + grafico Grafana con/senza (self-consumption, comandi a nodi morti). DA INSERIRE. -->

### 6.4 Dashboard Grafana
<!-- Pannelli: net-load per nodo, self-consumption, grid import, latenza, PDR, msg/s,
     sorgente attiva per nodo. Variabili $scenario / $adaptive. SCREENSHOT DA INSERIRE. -->

---

## 7 · Conclusioni

<!-- 0,25 pag — rifinire alla fine, dopo i risultati §6. -->
Il progetto realizza una comunità energetica P2P completa che soddisfa i requisiti del bando: doppio protocollo applicativo **MQTT + CoAP** con ruoli motivati e CoAP server *e* client sul nodo; **registrazione dinamica** su entrambi i canali con id assegnato dalla cloud; **ML a bordo** che prende una decisione autonoma (negoziazione anticipata); **Cloud App** Java con persistenza MySQL e control logic closed-loop; **input utente** via CLI; **bottone e LED**; encoding motivato JSON/CBOR; dashboard **Grafana**. Il sistema è stato validato sia in Cooja sia su **hardware nRF52840** reale (5 prosumer + 1 border router), con il closed-loop osservato end-to-end.
<!-- Completare con il risultato chiave quantitativo dei due meccanismi adattivi (da §6) e con limiti / sviluppi futuri. -->

---

## Riferimenti

1. **Ausgrid — Solar home electricity data.** Dataset di generazione fotovoltaica e consumo a intervalli di 30 minuti di abitazioni con impianto solare. Licenza **CC BY 3.0 AU**. <https://www.ausgrid.com.au/Industry/Our-Research/Data-to-share/Solar-home-electricity-data>
Dopo l'aggiornamento del loro sito il dataset è trovabile pubblicamnete nella repo git hub <https://github.com/pierre-haessig/ausgrid-solar-data>
2. **Notebook Colab di training:** `ml/train.ipynb` (incluso nella consegna, con riferimento al dataset).
<!-- Aggiungere eventuale letteratura scientifica sul caso d'uso (comunità energetiche / DSM) citata nel testo. -->
