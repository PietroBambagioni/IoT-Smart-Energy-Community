# Comunità Energetica Peer-to-Peer (IoT 2026)

Comunità di 3–4 nodi *prosumer* simulati in **Cooja/Contiki-NG**: ogni nodo prevede a bordo
(ML) il proprio surplus/deficit, pubblica telemetria via **MQTT** e negozia scambi di energia
con i vicini via **CoAP**. Una **Cloud App Java** raccoglie i dati in **MySQL**, esegue il
matching surplus↔deficit closed-loop, espone una **CLI** e alimenta **Grafana**.

> Fonte di verità: [`Implementation_Plan_ComunitaP2P.md`](Implementation_Plan_ComunitaP2P.md)
> (architettura §1, struttura §2, contratti §4, fasi §6). I path e i contratti lì definiti sono vincolanti.
> Lo **stato di avanzamento** (✅/❌ per fase) è nella sezione dedicata del piano.

## Stato (al 2026-06-18)

- ✅ Scaffolding del repo (struttura §2) + `cloud/` Maven che compila (stub).
- ✅ `db/schema.sql` con le 4 tabelle.
- ✅ **Fase 1.1–1.2** — pipeline dati eseguita: `data/processed/nodes.parquet` + `firmware/prosumer/node_data.h` generati e verificati (nodi = Customer 1/3/299/300).
- ✅ **Fase 1.3** — nodo minimo `firmware/prosumer/prosumer.c` (legge `node_data.h`, calcola e logga `net`) + `Makefile`/`project-conf.h`; logica verificata su host.
- ❌ Fase 1.4–1.7 (MQTT end-to-end → milestone **M1**), Fasi 2–5, ML (§5).

## Codice dei prof (`file_prof/`)

`file_prof/` contiene i **lab dei docenti** (Righetti: Contiki-NG/Cooja/CoAP; Vallati: MQTT/ML/CoAP/Data). **Prima di implementare ogni fase, leggi il lab corrispondente e usalo come *base*** (senza inventare soluzioni strane o complicate; codice difendibile all'esame). Es.: sui nodi si usa `printf` (non `LOG_*`) ed `etimer`, come nei lab Righetti. Scelte decise: storage **MySQL**, cloud **Java**.

## Struttura del repository

```
data/        pipeline dati offline (prepare.py) + parquet/header generati
ml/          notebook Colab (train.ipynb) + export_model.py → model.h
firmware/    nodi Cooja (prosumer/) + border router
cloud/       Cloud App Java/Maven (MQTT ingest, CoAP server/client, control logic, CLI)
db/          schema.sql (MySQL)
grafana/     dashboard.json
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
- Python 3.10+ con `pandas` e `pyarrow` (solo per la pipeline dati offline e il notebook)

## Avvio rapido (work in progress — vedi Fasi nel piano)

### 1. Dati ✅
I 3 CSV annuali Ausgrid sono in `data/raw/`. Genera gli artefatti con:
```bash
pip install pandas pyarrow
python data/prepare.py --raw data/raw --out data/processed
# genera data/processed/nodes.parquet e firmware/prosumer/node_data.h
```
Note:
- `prepare.py` **auto-rileva l'header** dei CSV (i file reali hanno una riga di banner prima dell'header).
- I nodi sono i 4 Customer più completi. `node_data.h` è **committato** (il compagno lo ha senza rigenerarlo); `nodes.parquet` resta **gitignorato**. Entrambi si rigenerano con questo comando.
- Il melt sull'intero dataset (~39M righe) è pesante in RAM: su macchine piccole conviene filtrare i 4 nodi prima del melt.

### 2. Database
```bash
mysql -u <user> -p < db/schema.sql
```

### 3. Cloud App
```bash
cd cloud
mvn -q compile        # build
mvn package           # genera il jar eseguibile
java -jar target/cloud-0.1.0.jar   # per ora stub di Fase 0
```

### 4. Nodi Cooja
Nodo minimo in `firmware/prosumer/` (Fase 1.3): legge `node_data.h`, calcola `net` e lo logga su serial.
Build per Cooja (richiede Contiki-NG):
```bash
cd firmware/prosumer
make TARGET=cooja      # override percorso: make TARGET=cooja CONTIKI=/path/contiki-ng
```
Border router stock `rpl-border-router` + `tunslip6` (prefisso `fd00::/64`);
gate di sanity: `ping6 fd00::202`.

## Dataset & licenza

Ausgrid **Solar home electricity data** — licenza **CC BY 3.0 AU**.
Il notebook `ml/train.ipynb` riporta riferimento, link e licenza (requisito di consegna).

## Lingua

Documentazione e commenti in **italiano**; inglese solo dove imposto dal codice
(identificatori, chiavi di protocollo, SQL).
