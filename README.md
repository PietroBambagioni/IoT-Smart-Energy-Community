# Comunità Energetica Peer-to-Peer (IoT 2026)

Questo progetto realizza una **comunità energetica peer-to-peer**: un insieme di cinque
nodi *prosumer* che producono e consumano energia (pannelli fotovoltaici + carichi
domestici) e che, invece di appoggiarsi sempre alla rete elettrica, si scambiano
direttamente il surplus tra vicini. Ogni nodo prevede **a bordo** il proprio
surplus/deficit con un modello di machine learning, pubblica la propria telemetria via
**MQTT** e negozia gli scambi di energia con gli altri nodi via **CoAP**. Una **Cloud App
in Java** raccoglie i dati in **MySQL**, decide gli abbinamenti surplus↔deficit con una
logica closed-loop, espone una **CLI** per l'operatore e alimenta una **dashboard
Grafana**.

Il sistema è stato sviluppato e validato in simulazione con **Contiki-NG/Cooja** ed è poi
stato portato e provato end-to-end su **hardware reale**: cinque dongle **nRF52840** come
prosumer più un dongle che fa da *border router* IPv6.

## Come funziona

L'architettura è organizzata su tre piani che comunicano attraverso il tunnel IPv6 del
border router (`tunslip6`).

**I nodi.** Ogni nodo legge una serie storica di generazione e consumo a 30 minuti,
embeddata nel firmware come array C (`node_data.h`), e la fa scorrere in tempo accelerato.
Ad ogni *slot* il nodo applica la propria gerarchia di dispacciamento
**fotovoltaico → batteria → comunità → rete**: usa prima il sole, poi la batteria locale,
poi cerca energia dai vicini e solo in ultima istanza ricade sulla rete. La batteria ha
uno stato di carica (SoC) reale; condivide con la comunità solo l'eccesso oltre una
riserva interna. Il `net` che il nodo dichiara è quindi il residuo *dopo* la batteria, cioè
ciò che effettivamente offre o chiede alla comunità.

Sul nodo gira anche un piccolo **albero di decisione** che prevede la classe del net-load
dello slot successivo (surplus / neutro / deficit). Se il modello prevede un deficit che la batteria
non riuscirà a coprire, il nodo avvia la negoziazione in anticipo, prima che il deficit
si manifesti, cercando un donatore tra i vicini.

Ogni nodo è insieme **client MQTT** (telemetria + registrazione) ed insieme server e
client CoAP: espone le risorse `/surplus`, `/soc`, `/allocate`, `/source`, `/neighbors`
e, quando è in deficit, interroga i vicini per ottenere energia. Un **bottone** fisico
attiva l'*islanding* manuale (il nodo si isola e gira su fotovoltaico + batteria) e un
**LED** segnala la sorgente attiva (rosso = rete, verde = comunità, giallo = batteria).

**La Cloud App.** Scritta in Java (Maven), ingerisce la telemetria
MQTT con Eclipse Paho e la salva in MySQL. Fa da directory dei dispositivi raccogliendo le
registrazioni che arrivano sia via MQTT sia via CoAP (server `/registry` realizzato con
Eclipse Californium). Il cuore è la **control logic**: legge lo stato più recente dei nodi,
abbina i donatori ai richiedenti con un matching greedy multi-donatore (con politica di
priorità commutabile a runtime), e attua le decisioni su due canali — pubblica
un'istruzione di scambio su MQTT (`community/<id>/status`) e invia un `PUT /source` via CoAP
per pilotare il LED dell'attuatore. Tutto questo è incapsulato in un ciclo schedulato che
chiude l'anello di controllo. Una **CLI** (picocli) permette all'operatore di cambiare la
politica, ispezionare lo stato dei nodi e indurre gli scenari di stress senza riavviare il
sistema.

**Persistenza e visualizzazione.** MySQL ospita quattro tabelle (`devices`,
`measurements`, `actuators`, `metrics`); **Grafana** legge da MySQL e mostra il net-load
per nodo e le metriche degli scenari di stress.

## Scelte di progetto

- **Due protocolli, ciascuno per ciò in cui è più adatto.** MQTT (publish/subscribe) per
  la telemetria molti-a-uno verso la cloud e per i comandi broadcast; CoAP (request/response
  su UDP, con *Observe* e messaggi confermabili) per la negoziazione punto-punto tra nodi e
  per i comandi diretti agli attuatori. CoAP è usato sia lato server sia lato client.
- **Registrazione dinamica** dei dispositivi su entrambi i protocolli, con la directory
  persistita nel database. L'identità logica del nodo non è cablata nel firmware ma
  **assegnata dalla cloud** alla prima registrazione (e derivata in modo stabile dall'EUI-64
  del chip): così un unico firmware identico gira su tutti i dongle senza collisioni di id.
- **ML a bordo.** Il modello è addestrato in Colab (`ml/train.ipynb`) ed esportato con
  *emlearn* in una funzione C di soli confronti (`model.h`), così la decisione è presa sul
  dispositivo. La parità tra inferenza Python e C è verificata campione per campione.
- **Encoding.** JSON come default;
- **Storage in MySQL** e **cloud in Java** (stack Paho + Californium).

## Scenari di stress e meccanismi adattivi

Il sistema viene messo sotto pressione in due condizioni — **congestione** della rete e
**guasto/intermittenza** di un nodo — e risponde con due meccanismi adattivi, valutati
*con* e *senza* adattamento su latenza, *packet delivery ratio* e numero di messaggi (il
PDR è calcolato dai *gap* nei numeri di sequenza, cioè dalla consegna reale del canale).

- **Connessione scaglionata** allo *startup*: i nodi non si connettono tutti nello stesso
  istante (back-off esponenziale con jitter) e una watchdog sblocca le
  connessioni MQTT rimaste appese. Affronta la congestione del *join* simultaneo, che sul
  canale 802.15.4 condiviso è il punto più fragile.
-  **Adaptative rate**: Quando il sistema si accorge di essere in una situazione di congestione
  forza la frequenza di invio delle telemetrie a 2000 ms.
- **Filtraggio e aggregazione della telemetria a bordo**: invio *send-on-delta* (si salta
  lo slot se il net-load varia poco, con un cap di liveness), payload compatto e
  aggregazione di generazione/consumo, in modo da ridurre il traffico senza perdere energia
  nei conteggi. Sotto filtro la cloud resta la regista delle negoziazioni.

## Contratti di comunicazione

### Topic MQTT

| Topic | Direzione | Contenuto |
| --- | --- | --- |
| `community/registry` | nodo → cloud | registrazione (boot) |
| `community/<id>/telemetry` | nodo → cloud | telemetria periodica, con `seq` monotòno  |
| `community/<id>/status` | cloud → nodo | comando di matching: con chi scambiare, indirizzo e quantità |
| `community/slot`, `community/filter` | cloud → nodi | leve adattive |


### Risorse CoAP

Sul nodo (server): `/surplus` (GET, *Observable*, `>0` offre / `<0` chiede), `/soc` (GET),
`/allocate` (POST, CON), `/source` (PUT, CON → LED), `/neighbors` (GET, diagnostica). Sulla
cloud (server): `/registry` (POST → assegna e restituisce l'id del nodo). Il nodo è anche
client: in deficit fa `GET /surplus` di un vicino e poi `POST /allocate`.

**Tabelle MySQL** (`db/schema.sql`): `devices`, `measurements`, `actuators`, `metrics`, con
`measurements.net_load = GC + CL − GG`.

## Struttura del repository

```text
data/        pipeline dati offline (prepare.py) + csv generati
ml/          notebook Colab (train.ipynb) + export_model.py → model.h
prosumer/    codice nodi
cloud/       Cloud App Java/Maven (ingest MQTT, server/client CoAP, control logic, CLI)
db/          schema.sql (MySQL)
grafana/     docker-compose.yml + dashboard.json (export dei pannelli)
```

## Prerequisiti

- Contiki-NG con toolchain ARM e Cooja
- Mosquitto (broker MQTT)
- JDK 17+ e Maven
- MySQL 8
- Grafana
- Python 3.10+ con `pandas`, `pyarrow`, `scikit-learn`, `emlearn` (pipeline dati e training)

## Avvio

### 1. Dati

I tre CSV annuali Ausgrid sono in `data/raw/`. La pipeline genera due artefatti, il dataset
per il training e l'header C embeddato nel firmware:

```bash
pip install pandas pyarrow
python data/prepare.py --raw data/raw --out data/processed
```

I cinque nodi sono fissati su un sottoinsieme di clienti ricco di fotovoltaico (tre
donatori netti + due richiedenti) in una finestra estiva, così che ci sia surplus reale da
scambiare. `prepare.py` rileva automaticamente l'header dei CSV (che hanno una riga di
banner iniziale) e filtra i cinque clienti *prima* del *melt*, evitando l'esaurimento di
memoria. `node_data.h` è versionato (il firmware si compila senza rigenerarlo);

### 2. Modello ML

La classe del net-load è decisa a bordo da `prosumer/model.h`, un albero esportato
con *emlearn*. Si rigenera dal notebook Colab oppure da riga di comando:

```bash
pip install pandas scikit-learn emlearn
python ml/export_model.py --csv data/processed/nodes.csv --out-h ml/model.h --also firmware/prosumer/model.h
```

`model.h` è versionato; la parità tra inferenza Python e C è verificata su tutti i campioni.

### 3. Database

```bash
mysql -u <user> -p < db/schema.sql
```

### 4. Cloud App

```bash
cd cloud
mvn package                          # build + test JUnit
java -jar target/cloud-0.1.0.jar     # ingest MQTT→MySQL, server CoAP /registry, control loop, CLI
```

Va tenuta in esecuzione durante la simulazione: è lei a popolare `measurements` (quindi
Grafana) e ad attuare il controllo. Politica e cadenza del loop si configurano in
`cloud/src/main/resources/config.yaml`. In un terminale interattivo la CLI accetta, tra gli
altri, `set-policy <fairness|soc|reciprocity>`, `status` e i comandi per indurre gli
scenari di stress.

### 5. Nodi in Cooja

```bash
cd firmware/prosumer
make TARGET=cooja          
```

Si usano il border router stock `rpl-border-router` con `tunslip6` e Mosquitto avviato con
un listener IPv6 esplicito. Il nodo è server CoAP (risorse in `firmware/prosumer/resources/`)
e client CoAP, e si registra alla cloud al boot ricevendo da essa il proprio id. Le risorse
si provano da host con `coap-client` (libcoap), ricordando l'opzione `-L 17` e di mettere
l'URL tra apici:

```bash
coap-client -m get  -L 17 'coap://[<ip-nodo>]/surplus'
coap-client -m get  -L 17 -s 120 'coap://[<ip-nodo>]/surplus'             # Observe (push)
coap-client -m put  -L 17 -e 'source=community' 'coap://[<ip-nodo>]/source'
coap-client -m post -L 17 -e 'from=3&to=1&amount=0.2' 'coap://[<ip-nodo>]/allocate'
```

### 6. Hardware reale (dongle nRF52840)

I nodi girano su cinque dongle nRF52840 più un border router. Lo script di bring-up
orchestra l'intera catena (Mosquitto → flash del border router → tunnel → Cloud App → flash
dei prosumer), fermandosi ai prompt di RESET/DFU fisici:

```bash
scripts/demo_up.sh                  # prefisso fd11::1/64 di default
scripts/demo_services.sh            # solo i servizi host (dongle già programmati)
scripts/demo_up.sh stop             # spegne tutto
```

Conviene accendere i dongle **uno alla volta**: questo evita la congestione del join
simultaneo e desincronizza i cicli giorno/notte dei nodi, facendo emergere uno scambio P2P
reale tra i prosumer.

### 7. Grafana

La dashboard legge da MySQL, quindi richiede la Cloud App in esecuzione.

```bash
cd grafana
docker compose up -d   # → http://localhost:3000 (admin/admin)
```

Nel datasource MySQL va impostato **Session timezone = UTC** (gli istanti sono salvati in
UTC), altrimenti i pannelli non mostrano dati. Una nota importante sui fusi e sul resto del
setup è nelle guide in `docs/`.

## Dataset e licenza

Ausgrid — **Solar home electricity data**, licenza **CC BY 3.0 AU**. Il notebook
`ml/train.ipynb` riporta riferimento, link e licenza del dataset.

