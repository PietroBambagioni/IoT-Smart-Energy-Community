# Design — Assegnazione dinamica dell'id dei nodi (firmware unico, qualsiasi N)

> Documento di **decisioni di progetto** (ADR). Scope: come ogni dongle prosumer
> ottiene il suo **id logico** (1..N) e la **serie dati**, con **un solo firmware
> identico** per tutti i dispositivi, scalabile a qualsiasi numero di nodi (4, 5, 9…).
> Aggiornato al 2026-06-21. Implementazione: vedi §7.

## 1. Contesto e problema

Ogni nodo prosumer ha bisogno di un **id logico** (1..N) che determina **due cose**:
- il **topic MQTT** (`community/<id>/telemetry`, `community/<id>/status`, `client_id=prosumer-<id>`);
- la **serie dati** Ausgrid che replica: `idx = (id-1) % N_NODES` su `node_data.h`.

Il firmware originale ricavava l'id dall'**id hardware**: `idx = (node_id - 1) % N_NODES`.

- In **Cooja** `node_id` è 1,2,3… assegnato dal simulatore → funziona.
- Sui **dongle nRF52840 reali** `node_id` è un `uint16` derivato dagli **ultimi 2 byte
  del link-layer address** (che a sua volta viene da `FICR->DEVICEID`, vedi
  `arch/cpu/nrf/sys/linkaddr-arch.c`). Sono valori **arbitrari per chip**.

**Il bug.** `(node_id) % N_NODES` schiaccia valori arbitrari in N secchielli. Con 5
dongle i cui id sono casuali mod 5, la probabilità che cadano tutti in secchielli
distinti è `5!/5^5 ≈ 3.8%` → **~96% di collisione**: due dongle ottengono lo stesso id
logico → stesso `client_id` MQTT → il broker ne **espelle** uno (client_id unici) →
loop di disconnessione/riconnessione (il "flapping" osservato a runtime, in cui mote 2
e mote 6 si contendevano `prosumer-2`). E anche senza collisione, l'assegnazione è
**non controllabile** (permutazione casuale dei posti).

> Nota: il MAC/EUI-64 **è** unico per chip, ma `node_id` ne usa solo 16 bit e il
> `% N_NODES` annulla comunque l'unicità. Il problema non è "due MAC uguali": è che il
> mapping non è né deterministico né controllabile.

## 2. Vincolo di progetto

> **Il firmware `prosumer.c` deve essere identico per tutti i dongle, qualunque sia N.**

Questo **esclude**:
- **A — `-DMY_NODE=k` (compile-time)**: un binario diverso per nodo → viola "identico per tutti".
- **C — `NODE_ID=k` in flash**: un solo `.hex`, ma comunque un parametro per-dispositivo da
  scrivere su ogni chiave, e supporto nRF incerto (il `node_id` di default viene dall'EUI-64).
- **B — tabella `EUI-64 → id` nel firmware**: enumeri i dongle e mantieni la tabella nel
  binario condiviso → ogni sostituzione richiede riedit + riflash di tutti.

L'unica via che soddisfa "una sola immagine, zero config per-dispositivo, scalabile a
qualsiasi N" è l'**assegnazione dinamica dell'id da parte della Cloud App** alla
registrazione. È anche **registrazione dinamica vera** (in linea col bando).

## 3. Decisione

**L'id logico è assegnato dalla cloud alla registrazione CoAP.** Chiave di bootstrap:
l'**indirizzo IPv6 reale** del nodo (IID = EUI-64, unico per chip), che il nodo possiede
già al boot senza bisogno di un id.

### Disaccoppiamento chiave
La grandezza fusa nel vecchio codice viene **separata in due**:
- **`N_NODES`** = quante **serie dati** sono *embeddate* in `node_data.h` (livello dati).
  Un solo firmware le contiene tutte; ogni nodo ne sceglie una.
- **id logico** = **identità a runtime**, assegnata dalla cloud. `idx = (id-1) % N_NODES`.

Così lo **stesso binario** va su 4 o 9 dongle: la cloud assegna 1,2,3,… in ordine; ogni
nodo usa la serie `idx` corrispondente.

## 4. Il flusso

```
boot → linkaddr (EUI-64, unico, c'è da subito) → attende RPL (have_connectivity)
     → POST /registry (CoAP CON) alla cloud   [identità di bootstrap = source address]
     → la cloud assegna l'id (idempotente per chip) e lo RITORNA nella risposta 2.01
     → il nodo: my_node=id ; idx=(id-1)%N_NODES ; client_id/topic ; SOLO ORA connette MQTT
     → MQTT: publish_registry (secondo canale) + subscribe community/<id>/status
```

- **L'id vive in RAM** sul nodo (`static unsigned node_num`), per tutta l'accensione. Allo
  spegnimento/riavvio si perde → al boot il nodo si **ri-registra** e la cloud (idempotente)
  gli **ridà lo stesso id**. Niente flash sul nodo.
- **Registrazione su entrambi i protocolli** (requisito bando): l'id arriva via **CoAP**
  (request/response); dopo, il nodo annuncia anche via **MQTT** (`community/registry`, ora
  con l'id assegnato). Entrambi fanno upsert idempotente in `devices`.
- **Bonus**: coniando lei l'id dal `POST /registry` (di cui vede il *source address*), la
  cloud ottiene `id ↔ indirizzo reale` → risolve il `PUT /source` su hardware (prima usava
  la convenzione Cooja `fd00::20N`, rotta sui dongle).

## 5. I tre default fissati (con motivazione)

### (1) Allocatore **in-memory**, NON persistito
Mappa `EUI-64(IID) → id` in `ConcurrentHashMap` + `AtomicInteger` (race-safe in una riga,
`computeIfAbsent`). **Niente** colonna `devices.eui64`, niente `SELECT … FOR UPDATE`.

*Perché non persistito:* l'id è un **"posto"**, i dongle sono **attori intercambiabili**; la
serie dati segue il **posto** (`id→idx`), quindi "nodo 3 = sempre la stessa serie" qualunque
dongle ci sieda → Grafana/`measurements`/matching restano coerenti comunque. Il caso comune
(riavvio di un **nodo**) è già coperto dall'idempotenza in-memory (la cloud è su, ha ancora
la mappa). La persistenza servirebbe solo al riavvio della **cloud** (raro, effetto solo
cosmetico: cambia *quale scatola* fa il posto 3). → non vale la complessità. *(Si potrà
aggiungere dopo, solo per la demo con dongle etichettati.)*

### (2) `idx = (id-1) % N_NODES` — **guardia di sicurezza**
Gli id dalla cloud sono **contigui** (1,2,3,…), quindi `idx = id-1` finché `id ≤ N_NODES`,
**zero wrap** nel caso reale. Il modulo serve come **rete anti out-of-bounds**: se un giorno
si registrassero più nodi delle serie embeddate (es. 9 nodi, N_NODES=8), `id=9 → idx=0`
riusa una serie invece di leggere `gen_data[8]` fuori-bounds (crash/UB). Effetto accettato
del wrap: due nodi replicano la stessa serie (`client_id`/topic restano **distinti** → niente
flapping). Pratica: embeddare abbastanza serie (≥ max nodi) così il wrap quasi non scatti.

### (3) Nodo **in silenzio + retry** finché non ha l'id — ora **obbligatorio**
Prima di avere l'id il nodo **non conosce** né topic, né `client_id`, né `idx` → non ha
**nulla** da pubblicare o calcolare (niente serie = niente net/surplus/ML). Quindi "silenzio
+ retry con backoff" non è una policy: è **l'unico comportamento possibile**. Niente id
provvisorio (reintrodurrebbe collisioni e migrazioni di topic). Le **uniche libertà**: il
**backoff** dei retry e un eventuale **LED "non registrato"** (demo). Si incastra con (1): se
un nodo si riavvia, ri-registra → stesso id → riprende identico.

### Ri-registrazione legata al silenzio della cloud
L'id vive solo nella RAM del nodo e il nodo non si ri-registra da solo: se è la **cloud** a
riavviarsi, perde la mappa `id→indirizzo` (per il `PUT /source`). → quando il nodo nota
silenzio dalla cloud (`RE_REGISTER_SLOTS`), **ri-registra** (refresh dell'indirizzo,
stesso id).

## 6. Dati: le 8 serie e la finestra (storico — DECISIONE CHIUSA)

> ✅ **Risolto e superato (2026-06-24):** adottato il **mix estivo PV-ricco**
> `PINNED_CUSTOMERS=[157,75,24,300,3]` (finestra 2012-01-05→01-18), `N_NODES=5` con **3 donatori**
> netti → PV ≈164% del consumo, `node_data.h` **rigenerato e ricommittato**. La sezione sotto
> (Customer 6 in finestra invernale, finestra "aperta") è **storica**, conservata per tracciabilità;
> lo stato attuale è in **`docs/scelta_nodi_dataset.md`**.

Scoperte dallo scan del dataset (`data/raw/Solar home 2010-2011.csv`, finestra embeddata
2010-07-01→14):

1. **I 4 Customer attuali (1,3,299,300) sono tutti richiedenti netti** (net 14gg:
   +413, +255, +698, +409 kWh) → nessun donatore → a runtime tutti cadevano sulla rete.
2. **La finestra è luglio = inverno australiano (Sydney)** → PV bassissimo, consumi alti →
   quasi tutti in deficit **per struttura**. I donatori più forti (191, 81) lo sono solo
   perché **case quasi vuote** (consumo ~0), non per grande PV invernale.

> **Risolto (giugno 2026):** aggiunto **Customer 6 come 5° nodo** (`N_NODES=5`) — è il donatore
> netto invernale **più realistico** (consuma ~27 e genera ~50 kWh in 14 gg, ha anche il carico
> controllato CL), non una casa vuota. Ora c'è surplus reale e la negoziazione/closed-loop si
> attiva (scambi sulla finestra: 123→174 slot, 44→71 kWh). Analisi completa e confronto candidati
> in **`docs/scelta_nodi_dataset.md`**. Resta opzionale la finestra estiva per più donatori.

→ Conseguenza: scegliere i Customer è **necessario ma non sufficiente**. La leva maggiore per
una demo viva è **spostare la finestra all'estate** (Dic–Gen: PV alto → surplus reale).

**Proposta 8 serie** (l'ordine conta: i primi 5 = esame), 2 donatori inclusi:
`--customers 191,6,1,3,299,300,296,168`
| pos | Customer | net 14gg | ruolo |
|---|---|---|---|
| 1 | 191 | −80.7 | donatore puro (gen 85 / cons 5) |
| 2 | 6 | −23.0 | donatore realistico (gen 50 / cons 27) |
| 3 | 1 | +413 | richiedente |
| 4 | 3 | +255 | richiedente |
| 5 | 299 | +698 | richiedente forte |
| 6–8 | 300,296,168 | +409,−2,+790 | riserva |

> **`node_data.h` NON è ancora rigenerato**: si decide prima la **finestra** (inverno attuale
> vs estate). Con finestra estiva si ri-scelgono gli 8 su quella. Comando di rigenerazione:
> `python data/prepare.py --customers 191,6,1,3,299,300,296,168` (più `--n-slots` e
> l'eventuale parametro di finestra quando aggiunto a `prepare.py`).

## 7. Mappa implementazione (cosa cambia nel codice)

**Cloud (`cloud/src/main/java/com/comunita/`)** — implementato:
- `coap/IdAllocator.java` (**nuovo**): allocatore idempotente `IID → id` (in-memory).
- `coap/RegistryResource.java`: assegna l'id dall'IID del *source address*, lo scrive in
  `Device.node`, fa `upsertDevice` + `addresses.put(id, src)`, e **ritorna l'id** nel body
  della risposta `2.01` (text/plain decimale).
- `coap/CommandClient.java`: `putSource(String ipv6, String source)` usa l'**indirizzo reale**
  (niente più convenzione Cooja `fd00::20N`).
- `control/Dispatcher.java`: risolve l'indirizzo del nodo da `NodeAddressRegistry` prima del
  `PUT /source` (skip+log se ignoto).
- `App.java`: crea `IdAllocator`, lo passa al `CoapServer`/`RegistryResource`; `new CommandClient()`.

**Firmware (`firmware/prosumer/prosumer.c`)** — implementato:
- Boot **riordinato**: niente più `idx=(node_id-1)%N_NODES`; `node_num=0` (= non assegnato)
  finché la cloud non risponde. CoAP server attivo subito; **MQTT solo dopo** l'id.
- `register_process`: **loop** (non più one-shot) — `POST /registry` con backoff finché non
  arriva l'id; alla risposta adotta l'identità (`adopt_identity`) e sblocca il main; ri-poll
  per la **ri-registrazione** su silenzio.
- `client_register_handler`: **parsa l'id** dalla risposta (`g_assigned_id`).
- Macchina a stati: `STATE_REGISTERING` tra connettività e MQTT; `mqtt_register` spostato a
  dopo l'assegnazione; reconnect (node_num≠0) salta la registrazione.
- Re-registrazione ogni `RE_REGISTER_SLOTS` slot di silenzio della cloud.

**Contratto §4.1 (evoluto, deliberato):** il `POST /registry` in *richiesta* non porta più un
`node` significativo (la cloud assegna per source-IID; il campo resta, ignorato, per
compat/debug); l'id assegnato torna nella **risposta**.

**Schema MySQL:** invariato (allocatore in-memory; `devices.id` resta l'id logico 1..N).
**ControlLogic / Grafana / `measurements`:** invariati (gli id restano 1..N).

## 8. Cosa resta aperto
- ~~**Finestra dati** (inverno vs estate)~~ ✅ **chiuso (2026-06-24)**: adottato il mix estivo PV-ricco `[157,75,24,300,3]`, `node_data.h` rigenerato (vedi `docs/scelta_nodi_dataset.md`).
- **Persistenza allocatore** (opzionale, solo per demo con dongle etichettati).
- **LED "non registrato"** (opzionale, polish demo).
- **Test runtime** in Cooja a ≥2 nodi: assegnazione id, niente flapping, `devices` popolata,
  `PUT /source` con indirizzo reale.
