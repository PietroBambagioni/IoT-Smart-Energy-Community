# Guida operativa — test fino al punto 1.6 (telemetria MQTT 1/2 nodi + ingest cloud→MySQL)

Procedura **verificata** per far girare la catena completa Nodo Cooja → Border Router →
Mosquitto → subscriber, fino alla validazione del punto **1.5** (telemetria MQTT del nodo
su `community/<id>/telemetry`, prima con **1 prosumer** poi con la simulazione a **2 nodi
+ border router** salvata in `firmware/prosumer/community-2nodes.csc`).

Ambiente di riferimento: macOS, Contiki-NG in `~/contiki-ng`, repo del progetto, Mosquitto
da Homebrew. Servono **4 terminali** + la GUI di Cooja.

> Valori reali di questa simulazione (derivati dal link-layer address dei mote, DIPENDONO DALL'ORDINE DI CREAZIONE DELLE MOTE):
> - Border Router: `fd00::202:2:2:2`
> - prosumer-1: `fd00::201:1:1:1`
> - Indirizzo del broker visto dal nodo (lato `tun` dell'host): `fd00::1`

---

## 0. Build dei firmware

### Prosumer (mote `cooja`)
```bash
cd "<repo>/firmware/prosumer"
make TARGET=cooja clean
make TARGET=cooja prosumer.cooja
```
Compila `prosumer.c` (client MQTT) sulla piattaforma nativa `cooja`. Produce
`build/cooja/prosumer.cooja`, la libreria caricata da Cooja come mote.

### Border Router (stock Contiki-NG)
```bash
cd ~/contiki-ng/examples/rpl-border-router
make TARGET=cooja border-router.cooja
```
Compila il border router RPL. **`LD … border-router.cooja` = solo link**: non avvia niente,
crea solo il binario. Il tunnel SLIP è un processo separato (passo 2).

---

## 1. Avvia Cooja e la simulazione

```bash
cd ~/contiki-ng/tools/cooja
./gradlew run
```

### Costruisci la simulazione e salvala come `.csc` (1.5)

La simulazione a 2 nodi va **creata una volta nella GUI e salvata**: il file `.csc` è il
formato di salvataggio di Cooja (è il deliverable del punto 1.5 — riproducibilità).

1. **File → New simulation** (lascia il radio medium di default, UDGM).
2. **Motes → Add motes → Create new mote type → Cooja mote**, sorgente
   `firmware/prosumer/prosumer.c` → compila → aggiungi il mote, **Mote ID = 1**.
3. Ripeti lo stesso tipo *prosumer* per un secondo mote, **Mote ID = 2**.
4. **Add motes → Create new mote type → Cooja mote**, sorgente
   `~/contiki-ng/examples/rpl-border-router/border-router.c` → aggiungi il mote, **Mote ID = 3**.
5. Disponi i 3 mote entro la portata radio (~50 m: il border router al centro).
6. Sul mote border router: **Tools → Serial Socket (SERVER)**, porta `60001`.
7. **File → Save simulation as…** → `firmware/prosumer/community-2nodes.csc`.
8. **Start**.

| Mote (indice) | id | Firmware | Ruolo |
|---|---|---|---|
| 0 | 1 | `prosumer.c` | **nodo 1** (Customer 1) → `community/1/telemetry` |
| 1 | 2 | `prosumer.c` | **nodo 2** (Customer 3) → `community/2/telemetry` |
| 2 | 3 | `border-router.c` | border router (root RPL + SLIP) |

> Numerazione: `prosumer.c` mappa `idx = (node_id-1) % N_NODES`, quindi i mote id 1 e 2
> diventano i nodi logici 1 e 2 (Customer 1 e 3 di `node_data.h`). Il border router
> esegue `border-router.c`, non `prosumer.c`: il suo id (3) non entra nei dati.

Una volta salvato, le volte successive basta **File → Open simulation** →
`community-2nodes.csc`: Cooja ricompila i firmware e ricrea la scena (incluso il Serial
Socket). Il `.csc` salva i *path sorgente* + i comandi `make`, non i binari (i `build/`
restano gitignorati).

---

## 2. Collega l'host alla rete simulata — `tunslip6`

Da fare **dopo** che la simulazione è in esecuzione e il Serial Socket SERVER è aperto.

```bash
cd ~/contiki-ng/tools/serial-io
make tunslip6
sudo ./tunslip6 -a 127.0.0.1 -p 60001 -t utun11 fd00::1/64
```
Crea l'interfaccia `tun` sull'host, le assegna `fd00::1/64` e attiva l'IPv6 forwarding.
È ciò che dà al broker l'indirizzo `fd00::1` raggiungibile dai mote. Lascialo **in
foreground** (non chiuderlo): se cade, cade la rete.

**`-t utun11` è specifico di macOS.** Il default di `tunslip6` è `utun10`, ma su macOS le
unit `utun0..utun10` sono spesso già occupate (VPN, iCloud Private Relay) → errore
`open /dev/tun: Resource busy`. Scegli la prima unit libera:
```bash
ifconfig | grep -E "^utun"   # vedi quali sono occupate, usa la prima libera (es. utun11)
```
Se anche quella è busy, sali (`-t utun12`, `-t utun13`, …).

### Sanity gate (opzionale)
```bash
ping6 -c 3 fd00::202:2:2:2     # border router
ping6 -c 3 fd00::201:1:1:1     # prosumer-1
```
Diagnostica comoda, **non** è la prova finale: quella è la telemetria che arriva al broker.

---

## 3. Broker MQTT — Mosquitto

```bash
printf 'listener 1883 ::\nallow_anonymous true\n' > /tmp/mosq-iot.conf
mosquitto -v -c /tmp/mosq-iot.conf
```
Mette Mosquitto in ascolto su **tutte** le interfacce IPv6 (`::`), quindi anche su `fd00::1`,
che è dove il nodo si connette.

Se mosquitto è rimasto acceso da un altra sessione, può essere fermato con:
```bash
pkill -x mosquitto
```
> ⚠️ **Non** usare `mosquitto -v -p 1883` (config di default): parte in *local-only mode*
> (ascolta solo `127.0.0.1` e `::1`) e il mote, arrivando dal `tun`, **non** lo raggiunge →
> loop `MQTT: disconnesso dal broker → riprovo`. In Mosquitto 2.x un listener esplicito
> nega l'anonimo di default, perciò serve `allow_anonymous true` (siamo in lab).

---

## 4. Subscriber — osserva la telemetria

```bash
mosquitto_sub -h ::1 -t 'community/#' -v
```
Sottoscrive tutti i topic `community/...` e stampa topic + payload.

> ⚠️ **Da host usa `::1` (loopback), non `fd00::1`.** Il broker ascolta su tutte le
> interfacce, quindi dall'host conviene il loopback; connettersi via `fd00::1` (indirizzo del
> `tun`) da host è un quirk di routing di macOS e può non agganciarsi. Il nodo invece **deve**
> usare `fd00::1` perché è l'unico indirizzo del broker che sa raggiungere.

---

## 5. Cosa devi vedere (criteri di successo 1.4)

**Mote output del prosumer in Cooja:**
```
avvio: node_id=1 -> idx=0 node=1 (N_NODES=4, N_SLOTS=672)
MQTT: client_id=prosumer-1 topic=community/1/telemetry broker=[fd00::1]:1883
MQTT: rete pronta, mi connetto a [fd00::1]:1883
MQTT: connesso al broker
MQTT pub community/1/telemetry -> {"node":1,"ts":97,"gen":0.000,"cons":1.553,"net":1.553,"soc":0.500,"cls":"deficit","seq":0}
```

**Log del broker (`mosquitto -v`):**
```
New client connected from fd00::201:1:1:1 as prosumer-1 (p3, c1, k60).
Received PUBLISH from prosumer-1 (... 'community/1/telemetry', ...)
```

**Subscriber (`mosquitto_sub`):**
```
community/1/telemetry {"node":1,"ts":...,"gen":...,"cons":...,"net":...,"soc":0.500,"cls":"...","seq":N}
```

> **Con la simulazione a 2 nodi (1.5)** il subscriber riceve in parallelo **entrambi** i
> topic, con `seq` che cresce indipendentemente per nodo:
> ```
> community/1/telemetry {"node":1,...,"seq":N}
> community/2/telemetry {"node":2,...,"seq":M}
> ```
> Il border router è il terzo mote (id 3): non pubblica telemetria, instrada soltanto.

Checklist:
- ✅ Connessione MQTT stabile (`connesso al broker`, niente loop di retry).
- ✅ Topic `community/<id>/telemetry` (contratto §4.1).
- ✅ JSON con chiavi `node, ts, gen, cons, net, soc, cls, seq`.
- ✅ `seq` monotòno crescente (base del PDR).
- ✅ kWh a 3 decimali (aritmetica intera, niente float in `printf`).
- ✅ `soc=0.500` placeholder (batteria in Fase 3).

---

## 6. Cloud ingest → MySQL (1.6)

La Cloud App Java (`cloud/`) si sottoscrive a `community/+/telemetry` (Paho), deserializza il
JSON (Jackson) e inserisce in `measurements` via JDBC + HikariCP. Gira **sull'host**, accanto a
Mosquitto e MySQL.

**Prerequisiti:** Mosquitto attivo (§3) e MySQL up con lo schema applicato.

```bash
# 1. DB + utente + schema (task 0.4) — il primo comando chiede la password di root
mysql -u root -p -e "CREATE DATABASE IF NOT EXISTS comunita; \
  CREATE USER IF NOT EXISTS 'comunita'@'localhost' IDENTIFIED BY 'comunita'; \
  GRANT ALL ON comunita.* TO 'comunita'@'localhost'; FLUSH PRIVILEGES;"
mysql -u comunita -pcomunita comunita < db/schema.sql

# 2. build + avvio cloud
cd cloud && mvn -q package && java -jar target/cloud-0.1.0.jar
#   atteso: "MqttIngest: connesso, sub community/+/telemetry"

# 3. inietta telemetria di prova (senza Cooja) — da un altro terminale
mosquitto_pub -h ::1 -t community/1/telemetry \
  -m '{"node":1,"ts":42,"gen":0.42,"cons":0.31,"net":-0.11,"soc":0.50,"cls":"surplus","seq":0}'

# 4. verifica le righe
mysql -u comunita -pcomunita comunita -e "SELECT node,ts,net_load,seq FROM measurements ORDER BY node,seq;"
```

In alternativa al passo 3, apri la simulazione a 2 nodi (`community-2nodes.csc`, §1) con `tunslip6`:
le righe per `node=1,2` compaiono da sole.

Checklist 1.6:
- ✅ `MqttIngest` logga `ingest community/<id>/telemetry -> node=.. seq=.. net=..` per ogni messaggio.
- ✅ Una riga in `measurements` per telemetria (`net_load = net`, `ts = NOW()` lato DB).
- ✅ Payload malformato → `messaggio scartato`, l'ingest **non** si interrompe.

> **Gotcha broker (host):** il client cloud usa `tcp://[::1]:1883` (`config.yaml`). Mosquitto ha il
> listener IPv6 (`::`); `localhost` risolve a IPv4 e viene **rifiutato**, `fd00::1` è l'indirizzo
> lato-tunnel (per il mote, non per l'host).

Chiusura: **Ctrl-C** (lo shutdown hook chiude ingest + pool DB; un kill esterno fa uscire la JVM con
codice `128+segnale`, è normale per un servizio che gira all'infinito).

---

## Riepilogo per terminale

| # | Terminale | Comando chiave |
|---|-----------|----------------|
| — | build | `make TARGET=cooja prosumer.cooja` (+ border-router) |
| 1 | Cooja | `./gradlew run` → New simulation → Serial Socket SERVER |
| 2 | tunslip6 | `sudo ./tunslip6 -a 127.0.0.1 -p 60001 -t utun11 fd00::1/64` |
| 3 | broker | `mosquitto -v -c /tmp/mosq-iot.conf` |
| 4 | subscriber | `mosquitto_sub -h ::1 -t 'community/#' -v` |
| 5 | cloud (1.6) | `java -jar cloud/target/cloud-0.1.0.jar` → righe in `measurements` |

**Ordine di avvio:** build → Cooja+sim+SerialSocket → `tunslip6` → Mosquitto → `mosquitto_sub` (e/o cloud jar per l'ingest in MySQL).

---

## Troubleshooting rapido

| Sintomo | Causa | Fix |
|---------|-------|-----|
| `tunslip6: open /dev/tun: Resource busy` | unit `utun` occupata | `-t utunN` con una libera (`ifconfig \| grep utun`) |
| Loop `MQTT: disconnesso → riprovo` sul nodo | broker in local-only mode | avvia Mosquitto con `-c /tmp/mosq-iot.conf` (`listener ::`) |
| `mosquitto_sub` non riceve nulla ma il broker logga i PUBLISH | sub connesso all'indirizzo sbagliato | usa `-h ::1` invece di `fd00::1` (vedi Appendice A) |
| `ping6 fd00::202` fallisce | indirizzo errato | è `fd00::202:2:2:2` (vedi log `Server IPv6 addresses` del BR) |

---

## Appendice A — perché da host `fd00::1` non funziona (causa radice)

Sintomo: il broker riceve la telemetria dal mote, ma `mosquitto_sub -h fd00::1` non si
iscrive e nel log del broker **non compare nessuna connessione** dal subscriber.

### Diagnosi

Il broker ascolta sul wildcard `::` (`lsof -nP -iTCP:1883 -sTCP:LISTEN` → `*:1883`), quindi
accetta su qualsiasi indirizzo locale, loopback compreso. Test TCP secco con `nc`:

```bash
nc -z -v -G 3 ::1 1883      # -> succeeded
nc -z -v -G 3 fd00::1 1883  # -> Operation timed out
```

`timed out` (non `Connection refused`) è già la firma: il SYN **lascia** lo stack locale e
non riceve risposta, invece di trovare un socket lì.

### Prova a livello di pacchetto

`route get` etichetta `fd00::1` come locale (`lo0`, flag `LOCAL`) — control-plane. Ma il
datapath fa altro. Con `sudo tcpdump -n -i utun11 'tcp port 1883'` attivo, lanciando
`nc -z fd00::1 1883` si vede:

```
IP6 fd00::1.57359 > fd00::1.1883: Flags [S], seq ..., length 0      <- SYN su utun11
IP6 fd00::1.57359 > fd00::1.1883: Flags [S], ...   (ritrasmissione)
IP6 fd00::1.57359 > fd00::1.1883: Flags [S], ...   (ritrasmissione)   -> poi timeout
```

Il SYN è **catturato su `utun11`**: il kernel, vedendo `fd00::/64` instradato su quell'interfaccia
point-to-point, sceglie `utun11` come uscita e immette il pacchetto **nel tunnel** anziché in
loopback. Lato `tunslip6`/rete simulata nessuno risponde a una connessione TCP verso `fd00::1`
→ ritrasmissioni e timeout. (Nello stesso dump, il traffico `fd00::201:1:1:1 ↔ fd00::1` del
mote scorre con PUSH/ACK regolari: quella direzione funziona.)

### Conclusione

`fd00::1` è un indirizzo **lato tunnel**: esiste per essere raggiunto **dal mote** attraverso
il SLIP, ed è esattamente il suo peer. Dall'host invece il traffico verso quell'indirizzo viene
spinto dentro il tunnel, non riportato al listener locale. Stesso broker, due prospettive:

- **Host → broker**: `::1` / `127.0.0.1` (loopback vero, accettato dal wildcard `*:1883`).
- **Mote → broker**: `fd00::1` (peer raggiungibile via tunnel).
