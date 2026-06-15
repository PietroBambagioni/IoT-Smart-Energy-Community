# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Stato del repository

**Fase di pianificazione: non c'è ancora codice.** Il repo contiene solo:

- `Implementation_Plan_ComunitaP2P.md` — **fonte di verità**: piano operativo dettagliato (architettura, struttura cartelle, contratti, fasi con criteri di "Done").
- `Recap_Progetto_IoT_ComunitaP2P.pdf` / `IoT Project 2026.pdf` — bando e recap del dominio.

Prima di implementare qualsiasi cosa, leggi `Implementation_Plan_ComunitaP2P.md`: la struttura delle cartelle (§2), i contratti (§4) e le fasi (§6) lì definiti sono vincolanti. Quando crei un componente, segui i path esatti del piano (es. `cloud/`, `firmware/prosumer/`, `data/prepare.py`, `ml/train.ipynb`).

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
- **Trappole del dataset Ausgrid** (i file reali divergono dalle note ufficiali 2014): seleziona le colonne **per nome** (l'ordine `Generator Capacity`/`Postcode` è invertito); **NON** usare `skiprows` (i file partono dall'header); controlla `raw.shape` per l'eventuale colonna non etichettata "Row Quality"; costruisci il timestamp da `date` + **posizione** dell'intervallo (l'etichetta "0:00" causa il "bug della mezzanotte"), senza localizzazione del fuso.
- **ML**: classificazione a 3 classi (surplus/neutro/deficit) come target primario; **split temporale, mai casuale** (train < `2012-07-01`, test ≥). `export_model.py` genera `model.h`; va verificata la **parità Python↔C** su ≥100 campioni. Il notebook deve citare dataset Ausgrid + licenza CC BY 3.0 AU + link.

## Misurazione metriche (scelta non ovvia)

La **latenza** si misura come **RTT del CoAP CON lato cloud** (`System.nanoTime()` attorno a `CoapClient.advanced()` di Californium), per usare un orologio unico ed evitare il confronto tra clock del mote e dell'host. Per MQTT si riportano inter-arrivo e jitter, **non** una latenza one-way. PDR dai `seq` monotòni.

## Comandi (previsti dal piano, non ancora eseguibili)

Quando i componenti esisteranno, i comandi di riferimento sono:

- **Cloud Java**: `cd cloud && mvn -q compile` / `mvn package` (genera il jar).
- **Nodi**: build dei mote in Cooja sulla piattaforma `cooja`; border router stock `rpl-border-router` + `tunslip6`; gate di sanity `ping6 fd00::202`.
- **Broker/test manuali**: `mosquitto_sub` / `mosquitto_pub`; client `coap` CLI per GET/POST/PUT sulle risorse del nodo.
- **DB**: applicare `db/schema.sql` su MySQL 8.
- **Test cloud**: JUnit su `ControlLogic` (casi: solo donatori, solo richiedenti, bilanciato, nodo stale).

## Lingua

Documentazione e commenti del progetto sono in **italiano**. Mantieni l'italiano nei documenti/report; usa l'inglese solo dove lo impone il codice (identificatori, chiavi di protocollo, SQL).
