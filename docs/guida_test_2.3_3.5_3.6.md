# Guida test runtime — 2.3 (neighbor table), 3.5 (CLI), 3.6 (ML a bordo), 3.8 (cloud-directed)

Procedura per validare a runtime le tre modifiche di questa iterazione. Presuppone
l'ambiente già funzionante delle guide precedenti (`guida_test_1.4_mqtt.md`,
`guida_test_2.7_observe.md`): Contiki-NG + Cooja, border router stock + `tunslip6`,
Mosquitto con listener IPv6, MySQL con lo schema applicato, Cloud App buildata.

Prerequisiti rapidi:

```bash
# broker
printf 'listener 1883 ::\nallow_anonymous true\n' > /tmp/mosq-iot.conf
mosquitto -v -c /tmp/mosq-iot.conf &
# cloud (ingest + /registry + control loop + CLI). Va RIGENERATO il model.h e ribuildato il firmware.
cd cloud && mvn -q package && java -jar target/cloud-0.1.0.jar
# nodi: prima rigenera model.h (vedi 3.6) poi build
cd firmware/prosumer && make TARGET=cooja
```

> Nota prefisso `fd00::/64`: se la LAN dell'host lo usa già, vale ancora la
> host-route `/128` su `utun11` (o il prefisso `fd11::/64`) della guida 2.7 per
> raggiungere i nodi **dall'host**. La negoziazione **nodo↔nodo** è interna alla
> mesh e non dipende da quella route.

---

## 3.6 — ML a bordo: la `cls` viene dal modello

**Cosa è cambiato.** `prosumer.c` non usa più la classe a soglia: calcola le feature
`lag1, lag48, roll6, hour` dagli array di `node_data.h` e chiama `energy_model_predict()`
di `model.h` (generato da **emlearn**, LAB 02; albero addestrato in `ml/train.ipynb`). La `cls` nella telemetria
(`community/<id>/telemetry`) è quindi l'**output del modello** per lo slot successivo.

**Rigenerazione del modello (riproducibile):**

```bash
# da CLI (equivalente al notebook):
python3 ml/export_model.py --csv data/processed/nodes.csv \
        --out-h ml/model.h --also firmware/prosumer/model.h
# oppure: apri ml/train.ipynb in Colab, esegui tutto, scarica model.h in firmware/prosumer/
```

**Parità Python↔C (già verificata, ripetibile):** compilare un harness che include
`model.h`, dargli in pasto le feature del test set e confrontare con `clf.predict()`.
Atteso: **0 disallineamenti** (verificato su 262.800 campioni + 3.360 slot
embeddati (5 nodi × 672), vedi sezione "validazione offline" in fondo).

**Test in Cooja:**

1. Avvia la sim (≥1 nodo) + BR + `tunslip6` + Mosquitto.
2. Sottoscrivi la telemetria:

   ```bash
   mosquitto_sub -h ::1 -t 'community/+/telemetry' -v
   ```
3. **Atteso:** ogni messaggio ha `"cls":"surplus|neutro|deficit"`. Di notte
   (gen≈0, slot con `lag1`>0.06 kWh) la classe è `deficit`; nelle ore centrali di
   bel tempo (`lag1` molto negativo) diventa `surplus`. La `cls` riflette
   `energy_model_predict([lag1,lag48,roll6,hour])`, **non** il semplice segno del `net`
   corrente (è una previsione dello slot successivo).
4. Sanity opzionale: l'albero usa di fatto `lag1` (import. 0.90), poi `lag48`/`hour`;
   `roll6` non è selezionato dall'albero (passato come `features[2]`, emlearn lo ignora).

---

## 2.3 — Negoziazione con la neighbor table RPL (no più IID Cooja)

**Cosa è cambiato.** Il `negotiate_process` non costruisce più l'indirizzo del
vicino con la convenzione Cooja `fd00::20p:p:p:p`. Ora:

1. fa uno **snapshot** della neighbor table IPv6/RPL (`uip_ds6_nbr_head/next`),
   saltando il default router (BR/parent);
2. per ogni vicino ricostruisce l'indirizzo **globale** = *mio prefisso /64* +
   *IID del vicino* (`peer_global_from_nbr`) — portabile, vale anche sui dongle
   nRF52840 (IID da EUI-64), nessuna assunzione sull'indirizzo;
3. interroga i peer con `GET /surplus` (CON) e, al primo donatore con surplus>0,
   invia `POST /allocate` (CON, `from&to&amount`).

Lo **snapshot prima** delle richieste bloccanti evita di tenere un puntatore alla
neighbor table vivo attraverso i `COAP_BLOCKING_REQUEST` (che cedono il controllo).

**Test in Cooja (≥2 nodi prosumer + BR):**

1. Usa una sim a 2+ nodi (es. estendi `firmware/prosumer/community-2nodes.csc`).
   Tutti i mote **in raggio** (UDGM) così sono vicini a 1 hop.
2. Avvia `tunslip6` + Mosquitto. **Per isolare il fallback autonomo**, tieni spento il
   control loop della cloud (non avviare la Cloud App, o fermala): così nessun
   `community/<id>/status` raggiunge i nodi e dopo `WATCHDOG_SLOTS` slot scatta la
   negoziazione autonoma. Lascia convergere RPL ~30–60 s.
3. Osserva i log seriali del nodo che va in **deficit** (telemetria con `net`>0):

   ```
   watchdog: nessun comando cloud da <N> slot -> fallback autonomo
   CoAP client (fallback autonomo): deficit <N> Wh -> neighbor table RPL
   CoAP client: <K> vicino/i candidato/i nella neighbor table
   CoAP client: GET coap://[fd00::...]/surplus
   CoAP client: GET /surplus -> <x.xxx> kWh
   CoAP client: POST coap://[fd00::...]/allocate  from=..&to=..&amount=..
   CoAP client: POST /allocate -> 2.04
   ```
   e sul **donatore**: `CoAP /allocate: from=.. to=.. amount=.. kWh`.
4. **Atteso:** `K ≥ 1` quando i vicini sono noti; l'indirizzo nei log è quello
   reale del peer (ricostruito), non un IID inventato. Il **flusso guidato dalla cloud**
   (con il control loop attivo) si testa nella sezione **3.8** qui sotto.

**Gotcha "0 vicini candidati".** La neighbor table contiene i vicini a 1 hop con
cui c'è stato traffico/ND. Se all'inizio è vuota verso i pari:
- assicurati che i mote siano **in raggio radio** reciproco (UDGM);
- lascia girare qualche slot: il traffico di rete (RPL, registrazione, e i
  `PUT /source` della cloud verso i nodi) popola le entry di vicinato;
- in `2.04`/timeout: un `GET /surplus` verso un non-prosumer (es. il BR, già
  saltato) o un nodo spento viene scartato e si prova il successivo.

Da host puoi ancora interrogare manualmente un nodo (libcoap, **sempre `-L 17`**,
URL tra apici):

```bash
coap-client -m get -L 17 'coap://[fd00::...]/surplus'
```

---

## 3.8 — Flusso cloud-directed: il nodo reagisce a `community/<id>/status` (+ watchdog)

**Cosa è cambiato.** Il nodo non decide più da solo chi contattare: la **cloud** fa il
matching globale e gli dice *chi* è il donatore e *qual è il suo indirizzo IPv6 reale*; il
nodo esegue `GET /surplus`+`POST /allocate` verso quell'indirizzo (resta client CoAP). Se la
cloud tace, un **watchdog** riattiva la negoziazione autonoma (§2.3).

Catena: nodo → `POST /registry` (CoAP) → la cloud impara l'IPv6 reale del nodo
(`RegistryResource` → `NodeAddressRegistry`) → il control loop abbina surplus/deficit →
`Dispatcher` risolve l'indirizzo del donatore → `community/<id>/status` con `get_from_addr`
→ il nodo richiedente fa il parse e contatta il donatore.

**Prerequisiti.** Catena completa attiva: Cooja (≥2 nodi, almeno uno in surplus e uno in
deficit nello stesso slot) + BR + `tunslip6` + Mosquitto + MySQL (schema applicato) +
**Cloud App in esecuzione** (ingest + CoAP `/registry` + control loop). Tieni
`control.loop_period_s` (`config.yaml`) **<** `WATCHDOG_SLOTS × 2 s` perché il comando della
cloud arrivi prima che scatti il watchdog.

### Test A — flusso guidato dalla cloud

1. Avvia tutto e lascia arrivare le registrazioni. Nel log della **cloud** verifica che
   abbia imparato gli indirizzi reali (dal `POST /registry`):

   ```
   registry CoAP <- node=1 type=prosumer addr=fd00::201:1:1:1
   registry CoAP <- node=2 type=prosumer addr=fd00::202:2:2:2
   ```
2. Quando il control loop trova un abbinamento, la cloud pubblica lo status (verifica anche
   da host con `mosquitto_sub -h ::1 -t 'community/+/status' -v`):

   ```
   status -> community/1/status {"get_from":2,"get_from_addr":"fd00::202:2:2:2","amount":0.200,"source":"community"}
   ```
3. Sul **nodo richiedente** (qui id 1) i log mostrano la reazione *cloud-directed*:

   ```
   MQTT: subscribe community/1/status
   MQTT status: contatta fd00::202:2:2:2 per <N> Wh
   CoAP client (cloud-directed): deficit <N> Wh -> contatto fd00::202:2:2:2
   CoAP client: GET coap://[fd00::202:2:2:2]/surplus
   CoAP client: GET /surplus -> <x.xxx> kWh
   CoAP client: POST coap://[fd00::202:2:2:2]/allocate  from=2&to=1&amount=<x.xxx>
   CoAP client: POST /allocate -> 2.04
   ```
   e sul **donatore** (id 2): `CoAP /allocate: from=2 to=1 amount=<x.xxx> kWh`, più il
   `PUT /source` della cloud che accende il LED **verde** (community).
4. **Atteso:** l'indirizzo in `get_from_addr` e nei log del nodo è quello **reale** del
   donatore (lo stesso del log `registry CoAP <- ... addr=...`), non una convenzione Cooja.
   Il nodo **non** entra nel ramo "fallback autonomo".

### Test B — watchdog (fallback se la cloud tace)

1. Con la sim in corso, **ferma la Cloud App** (Ctrl-C): i nodi smettono di ricevere
   `community/<id>/status`.
2. Su un nodo in deficit, dopo `WATCHDOG_SLOTS` slot senza comando:

   ```
   watchdog: nessun comando cloud da <N> slot -> fallback autonomo
   CoAP client (fallback autonomo): deficit <N> Wh -> neighbor table RPL
   ...
   ```
   (prosegue come nella §2.3 — itera i vicini reali).
3. **Atteso:** il sistema **sopravvive** alla caduta della cloud (matching P2P best-effort).
   Riavviando la cloud, alla prima `status` ricevuta il watchdog si azzera e il nodo torna
   in modalità cloud-directed.

**Gotcha.**
- **`get_from_addr` vuoto** → la cloud non ha (ancora) la registrazione CoAP del donatore
  (`addresses.get(from)==null`): logga `indirizzo del donatore N sconosciuto` e il nodo cade
  sul watchdog. Verifica che la registrazione CoAP (2.5) arrivi (tun up, cloud in ascolto su
  `coap.bind_address`).
- **Watchdog troppo aggressivo** → se `WATCHDOG_SLOTS × 2 s` < `control.loop_period_s`, il
  nodo rinegozia da solo prima che la cloud comandi: alza `WATCHDOG_SLOTS` o abbassa il
  periodo del loop.
- La negoziazione **nodo↔nodo** è interna alla mesh; la host-route `/128` (guida 2.7) serve
  solo per i test manuali *da host*, non per il traffico fra i nodi.

---

## 3.5 — CLI di runtime (set-policy / set-price / status / neighbors)

**Cosa è cambiato.** La Cloud App avvia una CLI interattiva su **stdin** (thread
daemon) che condivide gli oggetti vivi (`ControlLogic`, `MqttIngest`, `Db`,
`NodeAddressRegistry`, `CommandClient`): i comandi hanno effetto **immediato**.

Avvia la cloud in un terminale interattivo (non in background) e digita i comandi:

```text
$ java -jar cloud/target/cloud-0.1.0.jar
CLI comandi: set-policy <fairness|soc|reciprocity> | set-price <v> | status | neighbors <id> | help | quit

status
policy: FAIRNESS
  nodo 1: net=0.420 kWh  soc=0.50
  nodo 2: net=-0.310 kWh  soc=0.50

set-policy soc
policy -> SOC

set-price 0.18
price -> community/price {"price":0.180,"ts":...}

neighbors 1
neighbors node 1 (fd00::201:1:1:1):
  [0] fe80::202:2:2:2 REACHABLE peer  id=2
  [1] fe80::203:3:3:3 STALE parent  id=?
  count=2
```

**Verifiche attese:**

- `status` → stampa la policy corrente e l'ultimo stato dei nodi attivi
  (`Db.latestStates`); se non arriva telemetria fresca: "nessun nodo attivo".
- `set-policy soc` → il ciclo successivo (log `ciclo: ... policy=SOC`) ordina i
  richiedenti per SoC crescente invece che per deficit (cambia l'abbinamento se il
  surplus è scarso). `set-policy pippo` → messaggio d'errore, nessun cambk.
- `set-price 0.18` → pubblica su `community/price`. Verifica con:

  ```bash
  mosquitto_sub -h ::1 -t 'community/price' -v
  # community/price {"price":0.180,"ts":...}
  ```
  È anche l'innesco del **burst** dello scenario 1 (Fase 4).
- `neighbors <id>` → la cloud risolve l'IPv6 reale del nodo (`NodeAddressRegistry`,
  appreso al `POST /registry`) e fa **GET CoAP `/neighbors`** verso di esso: il nodo
  serializza la propria neighbor table IPv6/RPL, una riga per vicino
  `<indirizzo> <stato_NDP> <ruolo>` (ruolo = `parent` per il default router/uplink,
  `peer` per gli altri). L'**id** di ogni vicino è aggiunto dalla cloud via
  reverse-lookup per IID (`NodeAddressRegistry.idForAddress`): `id=?` se il vicino
  non si è registrato via CoAP (tipicamente il **border router** → di solito proprio
  il `parent`). Richiede il tunnel su (gli stessi prerequisiti del `PUT /source`);
  se l'id non è ancora registrato → "nodo N non registrato"; se il nodo non risponde
  → "nessuna risposta dal nodo N".
- `quit` (o Ctrl-C) → shutdown pulito (scheduler + ingest + CoAP + DB chiusi).

> Se lanci la cloud con stdin non interattivo (pipe/`&`), la CLI termina subito a
> EOF: per i comandi serve un terminale.

---

## Validazione offline già eseguita (riproducibile)

Senza Cooja/MySQL, queste verifiche girano su host e sono già passate:

- **ML — parità Python↔C:** `model.h` compilato con `gcc -Wall -Wextra` (pulito) e
  confrontato con `clf.predict()` su **262.800** campioni (tutte le righe feature) → **0** mismatch.
- **Firmware — feature di bordo:** harness che include `node_data.h` + `model.h` e
  replica `net_at`/feature di `prosumer.c` su tutti i **3.360** slot embeddati
  (5 nodi × 672): **0** mismatch di classe vs scikit-learn → l'indicizzazione
  `lag1/lag48/roll6/hour` del firmware è corretta.
- **Decisione ML-driven:** la previsione di deficit (`g_pred_cls==ML_DEFICIT`) innesca la
  negoziazione anticipata; simulazione su `node_data.h`: i nodi richiedenti (300, 3) prevedono
  deficit nella maggior parte degli slot, i donatori (157/75/24) molto di rado → comportamento coerente per nodo.
- **Notebook:** `ml/train.ipynb` eseguito end-to-end (nbconvert) senza errori,
  rigenera lo stesso `model.h` (accuratezza test 0.855 vs baseline 0.851).

La build Java (`mvn package`, 9/9 test) va eseguita sulla macchina con JDK 17 +
Maven: la sandbox di sviluppo ha solo un JRE 11 e niente accesso a Maven Central.
```
