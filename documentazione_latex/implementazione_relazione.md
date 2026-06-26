# Smart Energy Community — Fac-simile della relazione (3 capitoli)

> **Scopo di questo file.** Scaletta annotata (fac-simile) della relazione d'esame, organizzata sui **3 capitoli** del documento LaTeX (`main.tex` → `chapters/a.tex`, `b.tex`, `c.tex`). Per ogni capitolo: titolo, sezioni, **argomenti da trattare** (in punti), **requisiti del bando coperti**, e **figure/tabelle/listing** da inserire. La prosa completa già abbozzata è in `../docs/report.md`: qui si riorganizza quel materiale nei 3 capitoli e si segnano i buchi da riempire.
>
> **Vincolo di consegna (bando `IoT Project 2026.pdf`).** Documento **max 10 pagine** che descrive *implementazione* e *caso d'uso* + codice `.zip`, da consegnare **≥4 giorni** prima dell'esame. Gruppo da 2 → valgono i requisiti **[GROUP PROJECT]**.
>
> **Lingua.** Bozza in italiano (convenzione di progetto, `CLAUDE.md`). ⚠️ *Da decidere:* `main.tex` ha `babel=english` e frontespizio in inglese — scegliere se portare tutto in italiano o tradurre la relazione in inglese (coerenza con il frontespizio).

---

## Budget pagine (target ~9,5–10, frontespizio e indice esclusi)

| Capitolo | File | Contenuto | Pagine |
|---|---|---|---|
| **A** | `chapters/a.tex` | Introduzione, caso d'uso, architettura | ~2,5 |
| **B** | `chapters/b.tex` | Implementazione (nodi, protocolli, cloud) | ~5,0 |
| **C** | `chapters/c.tex` | Valutazione sperimentale + conclusioni | ~2,5 |

> Legenda stato argomento: ✅ scrivibile ora · 🟡 da completare dopo le run di stress (Fase 4) · 📷 richiede figura/screenshot.

---

# Capitolo A — `chapters/a.tex`
## Introduzione, caso d'uso e architettura del sistema  *(~2,5 pag)*

### A.1 Introduzione e caso d'uso ✅  *(~0,75 pag)*
**Argomenti:**
- Dominio scelto: **Distributed Energy Systems** (uno dei 3 ammessi dal bando) — dichiararlo esplicitamente: è valutato quanto è chiaro e sviluppato.
- Cos'è una **comunità energetica peer-to-peer**: nodi *prosumer* (consumano e producono PV) che si scambiano energia per **massimizzare l'autoconsumo** e ridurre il prelievo da rete.
- Cosa fa ogni nodo, in una frase: simula PV/consumo da dati reali → prevede a bordo (ML) surplus/deficit → pubblica telemetria (MQTT) → negozia scambi coi vicini (CoAP).
- Perché è un problema **IoT**: tanti nodi a risorse limitate, rete low-power, una cloud che aggrega e attua.
- Cenno al dataset reale (Ausgrid) e al deployment su **dongle nRF52840** (5 prosumer + 1 border router), validato in Cooja e su hardware.

**Requisiti coperti:** scelta del dominio chiara e identificabile (valutata).

### A.2 Mappa requisiti → soluzione ✅  *(~0,5 pag)*
**Argomenti:**
- Tabellina sintetica «requisito del bando → come l'abbiamo soddisfatto» (anticipazione; dettaglio nei capitoli B/C). Serve come "indice dei requisiti" per il valutatore.
- Voci: MQTT+CoAP; CoAP server *e* client; registrazione dinamica (MQTT+CoAP); ML on-device che decide; Cloud App + MySQL; control logic closed-loop; input utente (CLI); 2 scenari di stress; 2 meccanismi adattivi; bottone+LED; encoding motivato; Grafana; notebook Colab.

**Tabella da inserire:** vedi la *checklist di copertura* in fondo a questo file (riusarla qui in forma compatta).

### A.3 Architettura a 3 piani ✅ 📷  *(~1,25 pag)*
**Argomenti:**
- **Piano nodi** (`firmware/prosumer/`, C/Contiki-NG, piattaforme `cooja` e `nrf52840`): process cooperativi (slot/telemetria, `negotiate_process`, `register_process`, `button_process`); client MQTT + server/client CoAP; batteria locale; bottone+LED.
- **Piano cloud** (`cloud/`, Java/Maven, `com.comunita`): `MqttIngest` (Paho), `RegistryResource`/`IdAllocator` + `CommandClient` (Californium), `ControlLogic`+`Policy`+`Dispatcher`+`ControlLoop`, `Cli` (picocli).
- **Piano persistenza/UI:** MySQL (4 tabelle: `devices`, `measurements`, `actuators`, `metrics`) + Grafana.
- **Comunicazione:** tutto passa per il *tunnel* IPv6 del **border router** (`tunslip6`, prefisso `fd00::/64` o `fd11::/64`).
- **Flusso dati principale:** telemetria → `measurements` → control loop legge stato → matching → `community/<id>/status` (MQTT) + `PUT /source` (CoAP, LED) → i due nodi scambiano via CoAP → Grafana legge da MySQL.

**FIGURA (obbligatoria):** schema a 3 piani (riprodurre/adattare il "System scheme" del bando; TikZ è già incluso in `main.tex`). 📷

---

# Capitolo B — `chapters/b.tex`
## Implementazione  *(~5 pag)*

> È il cuore valutato del documento: descrive *come* sono realizzati i componenti obbligatori. Inserire **listing brevi** (chiavi MQTT, risorse CoAP, DDL tabelle) e mantenere le motivazioni dove il bando le pesa (protocolli, encoding).

### B.1 Nodi prosumer: dati embeddati e batteria ✅  *(~0,75 pag)*
**Argomenti:**
- Pipeline offline `data/prepare.py` → `node_data.h` (`N_NODES=5`, `N_SLOTS=672`, slot 30 min) + parquet per il training.
- Scelta delle 5 serie: mix ricco di PV (3 donatori net-positivi + 2 richiedenti) in finestra estiva, PV ≈ **164%** del consumo → surplus reale perché la P2P si attivi. Dati embeddati = simulazione **autocontenuta**.
- **Batteria locale** `battery_dispatch()` (1×/slot, prima della telemetria): gerarchia **PV → batteria → comunità → rete**, riserva al 50% del SoC; `soc` reale `[0,1]`; `net` riportato = **residuo dopo batteria**.

**Requisiti coperti:** sensori che simulano dati dal sistema fisico.

### B.2 Machine Learning a bordo e decisione autonoma ✅  *(~0,75 pag)*
**Argomenti:**
- Modello: **albero di decisione** `max_depth=4`; feature `lag1`, `lag48`, `roll6`, `hour`; target 3 classi **surplus/neutro/deficit** del prossimo slot.
- Training nel **notebook Colab** `ml/train.ipynb` con **split temporale** (train `<2012-07-01`, test ≥; mai casuale → no leakage); baseline lag-48.
- Porting a bordo con **emlearn** (LAB 02) → `model.h` (if/else). **Parità Python↔C 0/262800**; accuratezza albero 0,855 vs baseline 0,851 (margine piccolo perché il PV è periodico → spiegarlo).
- **La previsione DECIDE** (punto qualificante): `g_pred_cls==ML_DEFICIT` + batteria che non copre → `negotiate_process` **in anticipo**, non reagendo al deficit già avvenuto → soddisfa *"forecasting + making a decision directly on the IoT device"*.

**Requisiti coperti:** ML on-device con **decisione autonoma**; notebook Colab + dataset.

### B.3 Bottone e LED ✅  *(~0,5 pag)*
**Argomenti:**
- **Bottone** (`button_hal`, LAB 2) = **islanding manuale**: ogni pressione fa toggle dell'*override* → nodo isolato su PV+batteria; P2P sospesa; `PUT /source` rifiutato con **5.03**.
- **LED** = **sorgente attiva**: rosso=rete, verde=comunità, giallo=batteria. Gotcha dongle: giallo via `leds_single_on(LEDS_YELLOW)` + `leds_off(LEDS_ALL)`; in islanding giallo finché la batteria regge, spento al blackout.

**Requisiti coperti:** *"Button **and** LED interactions must be used"*.

### B.4 Protocolli applicativi: MQTT + CoAP (scelta motivata) ✅  *(~1,0 pag — PESATA)*
**Argomenti:**
- **MQTT per telemetria *many-to-one***: pub/sub con broker, disaccoppia produttori/consumatore, scala col n° di nodi; topic `community/<id>/telemetry` (con `seq` per il PDR), `community/<id>/status`, `community/price`.
- **CoAP per negoziazione *punto-punto* a domanda**: RESTful su UDP, **CON** per le operazioni critiche (`/allocate`, `/source`), **Observe** su `/surplus`; ogni nodo è **server *e* client** CoAP (requisito esplicito).
- Argomento di robustezza osservato: sotto congestione MQTT/TCP è fragile, **CoAP/UDP sopravvive** → complementarità.

**Listing/tabella da inserire:** topic MQTT + risorse CoAP del nodo (`/surplus` Obs, `/soc`, `/allocate` CON, `/source` CON→LED, `/neighbors`).

### B.5 Registrazione dinamica + id assegnato dalla cloud ✅  *(~0,5 pag)*
**Argomenti:**
- Directory `devices` popolata al boot su **entrambi** i canali: MQTT `community/registry` **+** CoAP `POST /registry` (cloud = CoAP server di registrazione); upsert idempotente (`ON DUPLICATE KEY`).
- **Id logico assegnato dalla cloud** dall'IID/EUI-64 (`IdAllocator`), ritornato nella `2.01` → **firmware identico su tutti i dongle**, niente collisioni/flapping; verificato sul campo (5 id distinti).

**Requisiti coperti:** registrazione dinamica MQTT **+** CoAP → directory nel DB.

### B.6 Encoding motivato (JSON / CBOR) ✅  *(~0,25 pag)*
**Argomenti:**
- Default **JSON**, chiavi corte e stabili (`net`,`gen`,`cons`,`soc`,`seq`): leggibile, ispezionabile con `mosquitto_sub`.
- **CBOR come leva adattiva** sotto congestione (Content-Format `50` JSON / `60` CBOR): meno byte, stesso schema chiavi → parser non riscritto. Scelta **use-case driven** → richiamata in C.2.

**Requisiti coperti:** *"Data should be encoded in a format that might depend on the use-case… selection motivated"*.

### B.7 Cloud Application: ingest, control logic closed-loop, CLI ✅  *(~1,25 pag)*
**Argomenti:**
- **Ingest + MySQL** (`MqttIngest` + `Db`/HikariCP): sub `community/+/telemetry` e `community/registry`; `Telemetry` POJO (Jackson) → `measurements`; `ts = UTC_TIMESTAMP()` (orologio unico UTC, serve a Grafana); payload invalido scartato.
- **Control logic closed-loop** (`ControlLoop` schedulato): `latestStates` (esclude i nodi *stale*) → `match()` greedy multi-donatore (pura, testata JUnit) → `decideSources()` → `Dispatcher` (status MQTT con **indirizzo IPv6 reale** del donatore + `PUT /source` CoAP→LED) → `upsertActuator`. **Policy** commutabile (`FAIRNESS/SOC/RECIPROCITY`). Controllo **centralizzato nella decisione, esecuzione P2P**.
- **Input utente (CLI)** `Cli` (picocli, stdin): `set-policy`, `set-price` (= innesco burst scenario 1), `status`, `neighbors <id>`.
- **Schema DB:** 4 tabelle; `measurements.net_load = GC + CL − GG`; `metrics` con colonne `scenario` e `adaptive` (per le query a 2 serie in Grafana).

**Listing/tabella da inserire:** DDL minimo delle 4 tabelle; pseudo-codice del ciclo `ControlLoop`.
**Requisiti coperti:** Cloud App + MySQL; control logic (closed-loop); input utente (CLI).

---

# Capitolo C — `chapters/c.tex`
## Valutazione sperimentale e conclusioni  *(~2,5 pag)*

> Capitolo dove il bando chiede l'**experimental evaluation**: comportamento in regime normale **e** sotto stress, con i 2 scenari obbligatori, i 2 meccanismi adattivi e il confronto **con/senza adattamento**. Le sottosezioni C.2–C.4 vanno **completate dopo le run della Fase 4**.

### C.1 Metriche e metodologia ✅  *(~0,5 pag)*
**Argomenti:**
- **Latenza** = RTT del **CoAP CON** misurato lato cloud (`System.nanoTime()` attorno a `CoapClient.advanced()`) → orologio unico, evita il confronto clock mote/host. Per MQTT: inter-arrivo/jitter (non one-way).
- **PDR** dai `seq` monotòni per nodo; **messaggi/sec** ricevuti dalla cloud; (extra: self-consumption, grid import).
- **Protocollo sperimentale:** per ogni meccanismo, **una run senza** e **una con** adattamento, stessa durata/seed; campioni in `metrics` (`scenario`,`adaptive`) → 2 serie sovrapposte in Grafana.

**Requisiti coperti:** metriche richieste per la congestione (**latenza, PDR, n° messaggi alla cloud**).

### C.2 Scenario 1 — Congestione di rete + meccanismo adattivo 1 🟡 📷  *(~0,75 pag)*
**Argomenti:**
- **Come si induce:** alto rate di telemetria + **burst sincronizzato** al cambio di `community/price` (tutti reagiscono insieme).
- **Cosa si osserva senza adattamento:** msg/sec esplode, PDR cala, latenza CoAP sale.
- **Meccanismo adattivo 1:** rate dinamico / send-on-delta (+ **backoff esponenziale + jitter + watchdog MQTT** già in firmware) (+ CBOR opzionale).
- **Atteso con adattamento:** congestione e msg/sec scendono, PDR recupera, qualità della decisione vicino alla baseline.
- 🟡 **DA INSERIRE:** tabella risultati + grafico Grafana **con/senza** (msg/s, PDR, latenza).

### C.3 Scenario 2 — Guasto / intermittenza + meccanismo adattivo 2 🟡 📷  *(~0,5 pag)*
**Argomenti:**
- **Come si induce:** spegnimento mote in Cooja / perdita radio (UDGM) / ritardo o drop dei messaggi.
- **Rilevamento guasto:** la cloud marca il nodo **stale** oltre timeout; `GET /surplus` in timeout.
- **Meccanismo adattivo 2:** degradazione della control logic (esclude i nodi stale, usa l'ultimo surplus **decaduto**, ri-prioritizza) + **CON** sui comandi critici.
- **Atteso:** self-consumption degrada con grazia e recupera; comandi verso nodi morti → ~0.
- 🟡 **DA INSERIRE:** tabella + grafico Grafana con/senza (self-consumption, comandi a nodi morti).

### C.4 Dashboard Grafana 🟡 📷  *(~0,5 pag)*
**Argomenti:**
- Datasource MySQL (Session timezone = **UTC**); variabili `$scenario` / `$adaptive`.
- Pannelli: net-load per nodo, self-consumption, grid import, latenza CoAP, PDR, msg/s, sorgente attiva per nodo (state timeline).
- 📷 **DA INSERIRE:** screenshot dei pannelli con le due curve (con/senza).

**Requisiti coperti:** **Web UI in Grafana** per le metriche degli stress test.

### C.5 Conclusioni 🟡  *(~0,25 pag)*
**Argomenti:**
- Sintesi dei requisiti soddisfatti (MQTT+CoAP, registrazione, ML che decide, cloud+MySQL+control loop, CLI, bottone+LED, encoding, Grafana), validati in Cooja e su hardware nRF52840.
- 🟡 **Risultato chiave quantitativo** dei due meccanismi adattivi (dalle run §C.2–C.3).
- Limiti e sviluppi futuri (es. CBOR pieno, policy RECIPROCITY, persistenza allocatore id).

### Riferimenti ✅
- **Ausgrid — Solar home electricity data**, licenza **CC BY 3.0 AU** (link + mirror GitHub).
- **Notebook Colab** `ml/train.ipynb` (incluso nella consegna, con riferimento al dataset).
- Eventuale **letteratura** su comunità energetiche / DSM citata nel testo (il bando incoraggia fonti scientifiche, da citare).

---

## Checklist di copertura dei requisiti (bando → capitolo)

| Requisito obbligatorio [GROUP] | Dove nel documento |
|---|---|
| Rete di dispositivi IoT (sensori simulati + attuatori) | A.3, B.1, B.3 |
| Sensori reali nRF52840 + border router | A.1, A.3 |
| **MQTT + CoAP**, scelta giustificata | B.4 |
| CoAP **server e client** sul dispositivo | B.4 (+ tabella risorse) |
| **Registrazione dinamica** (MQTT + CoAP) → directory nel DB | B.5 |
| **ML on-device** che prende decisioni autonome | B.2 |
| Notebook Colab scaricato + riferimento dataset | B.2, Riferimenti |
| **Cloud App** → dati in **MySQL** | B.7 |
| **Control logic** (closed-loop) sugli attuatori | B.7 |
| **Input utente** (CLI) | B.7 |
| Scenario stress 1: **Congestione** (latenza, PDR, n° msg) | C.1, C.2 |
| Scenario stress 2: **Guasto/intermittenza** (rilevamento) | C.3 |
| **2 meccanismi adattivi**, valutati con/senza | C.2, C.3 |
| **Bottone + LED** | B.3 |
| **Encoding motivato** | B.6 |
| **Web UI Grafana** per le metriche di stress | C.4 |
| App in Java o Python | B.7 (Java) |

> **Residui per la consegna** (oltre alla scrittura): completare C.2–C.4 con le run di Fase 4 (tabelle + screenshot Grafana); inserire la figura dello schema a 3 piani (A.3); esportare il PDF ≤10 pagine e impacchettare il `.zip` del codice + notebook.
