# Guida — Fase 4: stress test, meccanismi adattivi, metriche e Grafana

Valutazione sperimentale (bando): comportamento in condizioni **normali** e sotto
**stress**, misurando **latenza, PDR, n. messaggi**. Due scenari (congestione +
guasto) e **due meccanismi adattivi**, valutati **con/senza adattamento**.

## Cosa è stato implementato

**Nodo** (`firmware/prosumer/prosumer.c`):
- `SLOT_INTERVAL` di telemetria **runtime** (`g_slot_interval`, default 2 s),
  pilotato dal broadcast **`community/slot`** `{"slot_ms":N}` (data rate di tutti
  i nodi insieme → traffico sincronizzato).
- Negoziazione P2P **CON o NON** secondo il broadcast **`community/coapmode`**
  `{"non":0|1}` (adattivo #2).
- Contatori **`ntx`** (richieste CoAP di negoziazione inviate) e **`nok`**
  (allocazioni riuscite) cumulativi, riportati in telemetria.

**Cloud** (`cloud/`):
- CLI: `set-slot <ms>`, `set-scenario <baseline|congestion|failure>`,
  **`set-adaptive <rate|coap|all> <on|off>`**; `status` mostra policy + scenario
  + i due flag + slot comandato.
- `MetricsCollector`: ogni `metrics.period_s` (10 s) scrive una riga in `metrics`
  con `scenario`, `adaptive`, `latency_ms`, `pdr`, `msg_rate`, `self_cons`,
  `grid_import`, **`neg_tx`/`neg_ok`** (delta di finestra dei contatori del nodo).
- **Rilevamento guasto**: nodo silente da > `metrics.fail_timeout_s` → log
  `FAILURE: nodo X FAILED`; al ritorno `RECOVERED`.
- **Dati inconsistenti**: telemetria duplicata/fuori ordine → scartata.

## I due meccanismi adattivi (asse diverso ciascuno → distinti)

**#1 — Dynamic adjustment of data transmission rate** (`adaptiveRate`, asse MQTT):
quando la cloud rileva **saturazione SOSTENUTA** (`pdr < metrics.sat_pdr` o ≥1
nodo FAILED per `metrics.sat_windows` finestre consecutive), riporta lo slot al
default (2 s) via `community/slot`. Trigger = **degrado misurato**, non il valore
impostato.

> **Tempistica (importante per la demo / Grafana)**: l'adattamento NON scatta al
> primo campione, ma dopo `sat_windows × period_s`. Coi default (`period_s=10`,
> `sat_windows=3`) → la congestione resta visibile **~30 s** (≈3 punti di PDR
> basso su Grafana) prima dell'auto-revert, poi si vede il recupero. Per allungarla
> alza `sat_windows`; per più punti sul grafico abbassa `period_s` (es. 5 s).

**#2 — Switching CoAP confirmable/non-confirmable** (`adaptiveCoap`, asse CoAP):
sotto saturazione la cloud manda `community/coapmode {"non":1}` → i nodi
negoziano in **NON** (niente ACK/ritrasmissioni → meno traffico/latenza, minore
affidabilità); a regime torna a **CON**.

> I due flag sono **indipendenti** → ogni meccanismo si valuta con/senza da solo.

> Reflasha i dongle (firmware cambiato): `scripts/demo_up.sh`. Ricostruisci la
> cloud: `cd cloud && mvn package`. **DB già esistente**: aggiungi le colonne
> nuove una volta: `ALTER TABLE metrics ADD COLUMN neg_tx INT, ADD COLUMN neg_ok INT;`

## Scenario 1 — Congestione (aumento del data rate)

Baseline e stress (normale vs stress):
```
set-scenario congestion
set-adaptive all off    # niente adattamento: si vede il degrado puro
set-slot 500            # ~4x messaggi -> osserva metrics: pdr giù, msg_rate su, latency su
set-slot 2000           # ritorno a regime
```

**Valutare l'adattivo #1 (rate) con/senza** — tieni coap off per isolarlo:
```
set-adaptive coap off
set-adaptive rate off
set-slot 500            # congestione PERSISTE (nessun auto-revert) -> baseline "senza"
# ... ~1 min di campioni ...
set-adaptive rate on
set-slot 500            # la cloud rileva la saturazione e RIPRISTINA lo slot a 2000 -> "con"
```
(Nel log: `ADAPTIVE #1 (rate): saturazione ... -> slot ripristinato a 2000 ms`.)

**Valutare l'adattivo #2 (CON/NON) con/senza** — tieni rate off così la
congestione resta e il CoAP-mode fa la differenza:
```
set-adaptive rate off
set-adaptive coap off
set-slot 500            # negoziazione in CON sotto congestione -> guarda neg_tx/neg_ok
# ... ~1 min ...
set-adaptive coap on    # sotto saturazione passa a NON -> confronta neg_tx/neg_ok, latency
```
(Nel log: `ADAPTIVE #2 (coap): negoziazione -> NON`, e sul nodo `GET .../surplus (NON)`.)

## Scenario 2 — Guasto / intermittenza (guasto FISICO)

```
set-scenario failure
```
Poi provoca il guasto **fisicamente**: **scollega un dongle** (o premi il
**bottone** = islanding).

Cosa osservare:
- **Detect**: dopo ~15 s → `FAILURE: nodo X non risponde da >15s -> FAILED`.
- **Impact**: se era un donatore, il surplus sparisce → i richiedenti vanno su
  `grid`; `ciclo: nodi=N` cala.
- **Response (dati mancanti)**: il nodo morto **esce dal matching** (stale filter)
  → niente comandi verso di lui, niente surplus fantasma.
- **Recovery**: ricollega → `RECOVERED`, rientra nel matching.
- **Dati inconsistenti**: i `seq` duplicati/fuori ordine al riaggancio →
  `SCARTATO (dato inconsistente)`.

## Grafana — pannelli con/senza adattamento

Datasource MySQL (Session timezone = **UTC**). Format = **Time series**. Filtra per
scenario (variabile dashboard `scenario`); separa le serie per `adaptive` con
*Transform → Partition by values* (o due query `adaptive = true|false`).

```sql
-- PDR
SELECT ts AS "time", adaptive, pdr        FROM metrics WHERE scenario='$scenario' ORDER BY ts;
-- Latenza
SELECT ts AS "time", adaptive, latency_ms FROM metrics WHERE scenario='$scenario' ORDER BY ts;
-- Messaggi/s al cloud
SELECT ts AS "time", adaptive, msg_rate   FROM metrics WHERE scenario='$scenario' ORDER BY ts;
-- Traffico/esito negoziazione (adattivo #2)
SELECT ts AS "time", neg_tx, neg_ok       FROM metrics WHERE scenario='$scenario' ORDER BY ts;
```
Esporta la dashboard in `grafana/dashboard.json` (artefatto §2).

## Riferimento tabella `metrics`

Schema (`DESCRIBE metrics;` dopo l'`ALTER TABLE` delle colonne neg_*):

```
+-------------+-------------+------+-----+---------+----------------+
| Field       | Type        | Null | Key | Default | Extra          |
+-------------+-------------+------+-----+---------+----------------+
| id          | bigint      | NO   | PRI | NULL    | auto_increment |
| ts          | datetime    | YES  |     | NULL    |                |
| scenario    | varchar(32) | YES  | MUL | NULL    |                |
| adaptive    | tinyint(1)  | YES  |     | NULL    |                |
| latency_ms  | float       | YES  |     | NULL    |                |
| pdr         | float       | YES  |     | NULL    |                |
| msg_rate    | float       | YES  |     | NULL    |                |
| self_cons   | float       | YES  |     | NULL    |                |
| grid_import | float       | YES  |     | NULL    |                |
| neg_tx      | int         | YES  |     | NULL    |                |
| neg_ok      | int         | YES  |     | NULL    |                |
+-------------+-------------+------+-----+---------+----------------+
```

| colonna | significato |
|---|---|
| `ts` | UTC, fine finestra |
| `scenario` | baseline / congestion / failure (`set-scenario`) |
| `adaptive` | almeno un meccanismo attivo nella finestra |
| `latency_ms` | RTT medio dei CoAP CON (PUT /source) |
| `pdr` | ricevuti / (ricevuti+persi) dai `seq` |
| `msg_rate` | messaggi ricevuti / secondo |
| `self_cons` / `grid_import` | proxy Σ min(gen,cons) / Σ max(cons−gen,0) |
| `neg_tx` / `neg_ok` | messaggi CoAP di negoziazione / allocazioni riuscite (finestra) |
