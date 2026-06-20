# Guida operativa — test 2.7 (CoAP **Observe** su `/surplus`, simulazione a 6 nodi)

Procedura passo-passo per validare la Fase **2.7**: la risorsa `/surplus` del nodo è
**Observable** (`EVENT_RESOURCE`, attributo `obs`) e invia **notifiche push** a un client
quando il surplus dello slot varia oltre soglia (`SURPLUS_OBS_DELTA_WH = 50 Wh`, push-on-delta).
La simulazione usa **6 nodi prosumer** + 1 border router; il client che osserva è
`coap-client` (libcoap) sull'host.

Ambiente: macOS, Contiki-NG in `~/contiki-ng`, repo del progetto, Mosquitto e **libcoap**
(`coap-client`) da Homebrew. Servono **4–5 terminali** + la GUI di Cooja.

> **Riferimento rapido — cosa si verifica.** Un `coap-client -s` registrato su
> `coap://[<nodo>]/surplus` riceve, dopo la risposta iniziale, una **notifica spontanea** ogni
> volta che il surplus del nodo cambia di oltre 0.05 kWh tra due slot — senza fare polling. È
> la prova del requisito "Observe (notifica al variare oltre soglia)".

---

## 0. Prerequisiti e nota sui 6 nodi

### Firmware già pronto (Fase 2.7)
`firmware/prosumer/resources/res-surplus.c` usa `EVENT_RESOURCE(... "obs" ..., res_event_handler)`
e `prosumer.c` chiama `res_surplus.trigger()` a ogni slot solo se il surplus supera la soglia.
Nessuna modifica al codice: si compila e si osserva.

### Perché i dati "si ripetono" con 6 nodi (importante)
`node_data.h` contiene **N_NODES = 4** serie reali (Customer 1, 3, 299, 300). `prosumer.c`
mappa l'id con `idx = (node_id - 1) % N_NODES`, quindi con 6 nodi gli ultimi due **riusano** i
dati dei primi due:

| Mote ID | `idx` | Dati (Customer) | Topic MQTT |
|---|---|---|---|
| 1 | 0 | Customer 1   | `community/1/telemetry` |
| 2 | 1 | Customer 3   | `community/2/telemetry` |
| 3 | 2 | Customer 299 | `community/3/telemetry` |
| 4 | 3 | Customer 300 | `community/4/telemetry` |
| 5 | 0 | Customer 1 (= nodo 1) | `community/5/telemetry` |
| 6 | 1 | Customer 3 (= nodo 2) | `community/6/telemetry` |

È voluto e va bene per il test di Observe (a noi serve un surplus che **vari nel tempo**, non
6 serie distinte). I nodi 1 e 5 (e 2 e 6) mostreranno lo stesso surplus: utile come controllo.

### Indirizzi IPv6 dei nodi
Con i prosumer creati **in ordine** (Mote ID 1…6) e il border router **per ultimo** (ID 7),
gli indirizzi globali seguono la convenzione Cooja `fd00::20<id>:<id>:<id>:<id>`:

| Nodo | Indirizzo IPv6 (atteso) |
|---|---|
| prosumer 1 | `fd00::201:1:1:1` |
| prosumer 2 | `fd00::202:2:2:2` |
| prosumer 3 | `fd00::203:3:3:3` |
| prosumer 4 | `fd00::204:4:4:4` |
| prosumer 5 | `fd00::205:5:5:5` |
| prosumer 6 | `fd00::206:6:6:6` |
| border router | `fd00::207:7:7:7` |

> ⚠️ **L'IID dipende dal link-layer (ordine di creazione), non dal solo numero mostrato.**
> Conferma l'indirizzo reale di ogni mote in Cooja: doppio click sul mote → pannello
> **IPv6** (oppure leggi la *routing table* del border router). Se un `ping6` o un
> `coap-client` non risponde, è quasi sempre l'indirizzo sbagliato — vedi Troubleshooting.

---

## 1. Build dei firmware

### Prosumer (mote `cooja`)
```bash
cd "<repo>/firmware/prosumer"
make TARGET=cooja clean
make TARGET=cooja prosumer.cooja
```
Compila `prosumer.c` + `resources/res-surplus.c` (ora `EVENT_RESOURCE`). Atteso in coda:
`CC ./resources/res-surplus.c` e `LD build/cooja/prosumer.cooja`.

### Border Router (stock Contiki-NG)
```bash
cd ~/contiki-ng/examples/rpl-border-router
make TARGET=cooja border-router.cooja
```

---

## 2. Costruisci la simulazione a 6 nodi e salvala come `.csc`

Aprire Cooja:
```bash
cd ~/contiki-ng/tools/cooja
./gradlew run
```

Poi nella GUI:

1. **File → New simulation** (radio medium di default, **UDGM**). Dai un nome (es. `community-6nodes`).
2. **Motes → Add motes → Create new mote type → Cooja mote**, sorgente
   `<repo>/firmware/prosumer/prosumer.c` → **Compile** → **Create**. Nella finestra "Add motes"
   imposta **Number of motes = 1** e **Mote ID start = 1** → **Add**. È il **prosumer 1**.
3. Riusa lo **stesso tipo** *prosumer* per gli altri 5 nodi: **Motes → Add motes → (tipo prosumer)**,
   uno alla volta, assegnando **Mote ID = 2, 3, 4, 5, 6** in ordine.
   *(In alternativa, in un colpo solo: Number of motes = 5, Mote ID start = 2 — ma verifica poi
   che gli ID risultino 2…6.)*
4. **Motes → Add motes → Create new mote type → Cooja mote**, sorgente
   `~/contiki-ng/examples/rpl-border-router/border-router.c` → Compile → Create → **Mote ID = 7**.
   È il **border router** (creato per ultimo).
5. **Disposizione radio:** metti il border router al centro e i 6 prosumer entro la sua portata
   (UDGM TX range ~50 m). Tutti devono "vedere" il BR (root RPL), altrimenti non ottengono
   l'indirizzo globale e Observe non parte. Trascina i mote ravvicinati (cerchio attorno al BR).
6. **Serial Socket per il tunnel:** seleziona il mote **border router**, poi
   **Tools → Serial Socket (SERVER)** → porta **60001** → **Start**. (È il plugin di
   simulazione, si salva nel `.csc`; non usare il tasto destro → "Mote tools".)
7. **File → Save simulation as…** → `<repo>/firmware/prosumer/community-6nodes.csc`.
8. **Simulation control → Start** (lascia girare; conviene **Speed limit = 100%** o "No limit"
   per accumulare slot in fretta).

Le volte successive: **File → Open simulation → community-6nodes.csc** (Cooja ricompila i
firmware e ricrea scena + Serial Socket).

> **Cosa vedere nei log dei mote (finestra "Mote output"):** per ognuno
> `avvio: node_id=K -> idx=.. node=K (N_NODES=4, N_SLOTS=672)`, poi la connessione MQTT e
> a regime righe `MQTT pub community/K/telemetry -> {...}` e
> `CoAP /surplus: notify observers (surplus=<Wh> Wh)`.

---

## 3. Collega l'host alla rete simulata — `tunslip6`

Da fare **dopo** lo Start della sim e con il Serial Socket SERVER aperto.

```bash
cd ~/contiki-ng/tools/serial-io
make tunslip6
sudo ./tunslip6 -a 127.0.0.1 -p 60001 -t utun11 fd00::1/64
```
Crea l'interfaccia `tun` (`fd00::1/64` lato host) e instrada `fd00::/64` verso la rete simulata.
Lascialo **in foreground**. `-t utun11` è specifico macOS: se `Resource busy`, scegli una unit
libera (`ifconfig | grep -E "^utun"`, poi `-t utun12`, …).

> ⚠️ **Gotcha — collisione di prefisso `fd00::/64` con la LAN (causa di "tutti i nodi KO").**
> Molte reti domestiche usano **già** `fd00::/64` come ULA (router con border router Thread/Matter,
> AVM Fritz!Box, ecc.). In quel caso l'host ha lo **stesso** prefisso su `en0` (LAN) **e** su
> `utun11` (tunnel): i pacchetti verso i nodi escono su `en0` invece che nel tunnel → ping/`coap-client`
> falliscono per **tutti** i nodi. Diagnosi:
> ```bash
> netstat -rn -f inet6 | grep fd00     # se fd00::20x:.. risultano via en0 → collisione
> ```
> **Fix rapido** (host-route /128 statiche verso il tunnel; adatta gli id ai tuoi mote —
> es. 4 prosumer + BR = 1..5):
> ```bash
> for a in 1 2 3 4 5; do
>   sudo route delete -inet6 fd00::20$a:$a:$a:$a 2>/dev/null
>   sudo route add    -inet6 fd00::20$a:$a:$a:$a -interface utun11
> done
> ```
> Le route statiche battono il clone su `en0` e reggono finché non riavvii `tunslip6`/reboot
> (allora ri-esegui il `for`). **Fix permanente:** sposta la sim su un prefisso non in LAN — passa
> `fd11::1/64` a `tunslip6` (il BR eredita il prefisso da qui → nodi `fd11::20x`) e aggiorna i due
> define hardcoded nel firmware (`MQTT_BROKER_IP_ADDR`, `COAP_CLOUD_EP` → `fd11::1`) + `config.yaml`
> (`coap.bind_address`), poi rebuild.

---

## 4. Broker MQTT — Mosquitto (necessario anche per Observe)

```bash
printf 'listener 1883 ::\nallow_anonymous true\n' > /tmp/mosq-iot.conf
mosquitto -v -c /tmp/mosq-iot.conf
```

> ⚠️ **Mosquitto serve anche al test CoAP, anche se Observe è CoAP.** Nel firmware il timer di
> slot (`pub_timer`) parte **solo** quando il nodo raggiunge lo stato `STATE_CONNECTED`
> (evento `MQTT_EVENT_CONNECTED`). È il loop di slot che chiama `notify_surplus_observers()`:
> senza broker il nodo resta in retry, gli slot non avanzano e **non escono notifiche**.
> Quindi: broker su, nodi connessi, *poi* le notifiche Observe scorrono.

(Opzionale, per il cross-check del §7) subscriber MQTT in un altro terminale:
```bash
mosquitto_sub -h ::1 -t 'community/#' -v
```

---

## 5. Sanity gate — raggiungibilità dei nodi

Verifica che i nodi abbiano l'indirizzo globale e rispondano:
```bash
for n in 1 2 3 4 5 6; do
  ping6 -c 1 fd00::20$n:$n:$n:$n >/dev/null 2>&1 && echo "nodo $n OK" || echo "nodo $n KO"
done
ping6 -c 2 fd00::207:7:7:7   # border router
```
Se qualche nodo è KO: dagli ~10–20 s (RPL deve formare il DODAG), controlla la portata radio in
Cooja e conferma l'indirizzo dal pannello **IPv6** del mote. **Se sono KO _tutti_**, sospetta la
**collisione di prefisso `fd00::/64`** con la LAN → applica le host-route di §3. Tutti OK = pronti
per Observe.

Controllo secco della risorsa (GET singola, non observe — nota `-L 17` e le **virgolette**):
```bash
coap-client -m get -L 17 'coap://[fd00::201:1:1:1]/surplus'
# atteso: response 2.05 + una riga "S.mmm" (es. -0.713 = surplus, qui il nodo offre 0.713 kWh)
```

---

## 6. **Il test 2.7 — Observe su `/surplus`**

> **Due gotcha obbligatori sui comandi `coap-client` (entrambi sbattuti durante il test):**
> 1. **`-L 17`** — libcoap (4.3.x) incapsula ogni richiesta nel suo layer blockwise e aggiunge
>    l'opzione `Request-Tag` (RFC 9175, opz. 292); il parser CoAP più vecchio di Contiki-NG la
>    rifiuta → risposta **`4.00` Bad Request** (sia su GET sia su Observe). `-L 17` = flag block
>    `1 (USE_LIBCOAP) + 16 (NO_PREEMPTIVE_RTAG)` → **disattiva il Request-Tag** e Contiki accetta.
> 2. **Virgolette sull'URL** — in **zsh** le `[...]` sono un glob: `coap://[fd00::...]` dà
>    `zsh: no matches found`. Metti l'URL **tra apici** (`'coap://[...]'`).

Registra un Observe (subscribe) sul nodo 1 per 120 s di tempo reale:
```bash
coap-client -m get -L 17 -s 120 'coap://[fd00::201:1:1:1]/surplus'
```
- `-s 120` = **subscribe/Observe** per 120 secondi (poi de-registra ed esce).
- Alla registrazione il nodo risponde subito col valore corrente (notifica #0), **poi** ogni
  notifica successiva arriva **spontaneamente** quando il surplus varia oltre soglia.

**Output atteso** (una riga per notifica, il valore cambia nel tempo seguendo la curva PV/consumo):
```
-0.713
-1.050
-0.150
0.088
0.350
...
```
Ogni riga è una **push** del nodo, non una tua richiesta: è la prova dell'Observe. Le notifiche
sono fitte di giorno (surplus che sale/scende) e rade di notte (surplus ~0, sotto soglia → niente
push: è il comportamento push-on-delta voluto).

**Correlazione coi log del mote (Cooja).** Per ogni notifica deve comparire, nel "Mote output"
del nodo 1, la riga:
```
CoAP /surplus: notify observers (surplus=<Wh> Wh)
```
con `<Wh>` ≈ valore osservato × 1000. Negli slot in cui il surplus **non** varia oltre 50 Wh, la
riga **non** compare e il client **non** riceve nulla: corretto.

### Osservare più nodi insieme (mostra lo scaling con 6 prosumer)
Apri più terminali, uno per nodo:
```bash
coap-client -m get -L 17 -s 120 'coap://[fd00::202:2:2:2]/surplus'   # nodo 2
coap-client -m get -L 17 -s 120 'coap://[fd00::205:5:5:5]/surplus'   # nodo 5 (= dati nodo 1)
```
I nodi **1 e 5** devono notificare gli **stessi** valori agli stessi slot (riusano Customer 1):
controllo di coerenza comodo.

> **Confirmable vs non-confirmable.** Di default `coap-client` registra l'Observe in CON. Per
> testare lo stile non-confirmable (rilevante per gli scenari adattivi di Fase 4) aggiungi `-N`.

---

## 7. Cross-check Observe ↔ telemetria MQTT (facoltativo ma convincente)

Per lo **stesso nodo e slot**: `surplus = gen − cons = −net`. Nel subscriber MQTT (§4) la
telemetria riporta `"net":X`; il valore osservato su `/surplus` deve essere **−X** (a meno
dell'arrotondamento ai 3 decimali).

Esempio: se `community/1/telemetry` mostra `"net":1.553` (deficit), `coap-client` su nodo 1 deve
restituire `-1.553`. È la stessa grandezza vista dai due protocolli (MQTT pull periodico vs CoAP
push-on-delta), e conferma che l'Observe espone lo stato reale del nodo.

---

## 8. Criteri di successo (checklist 2.7)

- ✅ `coap-client -s` riceve una **risposta iniziale** + almeno alcune **notifiche spontanee**
  senza ulteriori richieste.
- ✅ Ogni notifica ricevuta dal client corrisponde a una riga
  `CoAP /surplus: notify observers (...)` nel log del mote.
- ✅ Negli slot con variazione **sotto** soglia (es. notte, surplus piatto) **non** arrivano
  notifiche (push-on-delta funzionante).
- ✅ Nodi che condividono i dati (1≡5, 2≡6) notificano valori coerenti.
- ✅ (cross-check) il valore osservato `/surplus` = −`net` della telemetria MQTT dello stesso nodo.

Con questi punti la Fase 2.7 è **validata end-to-end**.

---

## Riepilogo per terminale

| # | Terminale | Comando chiave |
|---|-----------|----------------|
| — | build | `make TARGET=cooja prosumer.cooja` (+ border-router) |
| 1 | Cooja | `./gradlew run` → sim 6 prosumer + BR → Serial Socket SERVER (60001) |
| 2 | tunslip6 | `sudo ./tunslip6 -a 127.0.0.1 -p 60001 -t utun11 fd00::1/64` |
| 3 | broker | `mosquitto -v -c /tmp/mosq-iot.conf` |
| 4 | **observe** | `coap-client -m get -L 17 -s 120 'coap://[fd00::201:1:1:1]/surplus'` |
| 5 | cross-check | `mosquitto_sub -h ::1 -t 'community/#' -v` |

> Su `coap-client`: sempre **`-L 17`** (no Request-Tag) e URL **tra apici** (glob zsh). Vedi §6.

**Ordine di avvio:** build → Cooja+sim+SerialSocket → `tunslip6` → Mosquitto → (attendi i nodi
`CONNECTED`) → `coap-client -s`.

---

## Troubleshooting rapido

| Sintomo | Causa | Fix |
|---------|-------|-----|
| `coap-client` riceve solo la risposta iniziale, **nessuna** push | gli slot non avanzano: nodo non `CONNECTED` | avvia Mosquitto (§4) e attendi `MQTT: connesso al broker` nel mote |
| Nessuna push anche con broker up | surplus sotto soglia in quel periodo (notte) | osserva durante uno slot "di giorno", o abbassa temporaneamente `SURPLUS_OBS_DELTA_WH` |
| `coap-client` va in timeout sul GET iniziale | indirizzo del nodo sbagliato | leggi l'IPv6 reale dal pannello **IPv6** del mote in Cooja; `ping6` come gate (§5) |
| `ping6` fallisce per **tutti** i nodi, ma `tunslip6` è up | **collisione prefisso** `fd00::/64` LAN↔tunnel (nodi instradati su `en0`) | host-route /128 su `utun11` (§3); permanente: prefisso `fd11::/64` |
| `ping6 fd00::20N:N:N:N` fallisce per tutti, `tun` non su | `tun`/BR non pronti o nodi fuori portata | verifica `tunslip6` in foreground, il BR come root RPL, mote entro il TX range |
| `coap-client` risponde **`4.00`** (Bad Request) a GET/Observe | libcoap aggiunge `Request-Tag`, Contiki la rifiuta | aggiungi **`-L 17`** (disattiva il Request-Tag preventivo) |
| `zsh: no matches found: coap://[...]` | `[...]` interpretato come glob da zsh | metti l'URL **tra apici**: `'coap://[...]'` |
| Una 4ª/5ª subscribe sullo **stesso** nodo non riceve push | `COAP_MAX_OBSERVERS` (default 3) saturo | bump in `project-conf.h` (vedi Appendice) |
| `coap-client: illegal option` | flag errato | la subscribe è `-s <secondi>` (minuscola); `-B` è solo il break |

---

## Appendice — limite di observer per nodo

Il numero massimo di client che possono osservare **contemporaneamente lo stesso** nodo è
`COAP_MAX_OBSERVERS` (default Contiki-NG = `COAP_MAX_OPEN_TRANSACTIONS − 1` = **3**, dato
`COAP_MAX_OPEN_TRANSACTIONS = 4` in `project-conf.h`). Per il test 2.7 basta (1–2 observer per
nodo). Se servisse osservare più di 3 client sullo stesso nodo, aggiungi in
`firmware/prosumer/project-conf.h`:

```c
#undef COAP_MAX_OBSERVERS
#define COAP_MAX_OBSERVERS 8
```
e ricompila. Osservare **nodi diversi** non consuma lo stesso budget: ogni nodo ha la propria
lista di observer.
