# Comunità Energetica Peer-to-Peer (IoT 2026)

Comunità di 3–4 nodi *prosumer* simulati in **Cooja/Contiki-NG**: ogni nodo prevede a bordo
(ML) il proprio surplus/deficit, pubblica telemetria via **MQTT** e negozia scambi di energia
con i vicini via **CoAP**. Una **Cloud App Java** raccoglie i dati in **MySQL**, esegue il
matching surplus↔deficit closed-loop, espone una **CLI** e alimenta **Grafana**.

> Fonte di verità: [`Implementation_Plan_ComunitaP2P.md`](Implementation_Plan_ComunitaP2P.md)
> (architettura §1, struttura §2, contratti §4, fasi §6). I path e i contratti lì definiti sono vincolanti.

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
```

## Prerequisiti

- Contiki-NG + toolchain, Cooja
- Mosquitto (broker MQTT)
- JDK 17+ e Maven
- MySQL 8
- Grafana
- Python 3.10+ (solo per la pipeline dati offline e il notebook)

## Avvio rapido (work in progress — vedi Fasi nel piano)

### 1. Dati
Scaricare i 3 CSV annuali Ausgrid in `data/raw/`, poi:
```bash
python data/prepare.py --raw data/raw --out data/processed
# genera data/processed/nodes.parquet e firmware/prosumer/node_data.h
```

### 2. Database
```bash
mysql -u <user> -p < db/schema.sql
```

### 3. Cloud App
```bash
cd cloud
mvn -q compile        # build
mvn package           # genera il jar eseguibile
java -jar target/cloud-0.1.0.jar
```

### 4. Nodi Cooja
Build dei mote sulla piattaforma `cooja`; border router stock `rpl-border-router` + `tunslip6`
(prefisso `fd00::/64`); gate di sanity: `ping6 fd00::202`.

## Dataset & licenza

Ausgrid **Solar home electricity data** — licenza **CC BY 3.0 AU**.
Il notebook `ml/train.ipynb` riporta riferimento, link e licenza (requisito di consegna).

## Lingua

Documentazione e commenti in **italiano**; inglese solo dove imposto dal codice
(identificatori, chiavi di protocollo, SQL).
