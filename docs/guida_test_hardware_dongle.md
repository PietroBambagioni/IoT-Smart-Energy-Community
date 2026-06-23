# Guida test su hardware reale — dongle nRF52840 (NO Cooja)

Procedura end-to-end per portare su l'intero stack (Fasi 1→3) sui **dongle fisici
nRF52840 (PCA10059)**, senza simulatore. È il gemello hardware di `docs/runbook_cooja.md`:
stessa logica, stesso cloud, stessi contratti §4 — cambia **solo** il livello fisico
(radio IEEE 802.15.4 reale, seriale su USB, flashing DFU, indirizzi IPv6 reali).

Setup d'esame: **5 prosumer + 1 border router = 6 dongle** (scalabile a qualsiasi N).
Il firmware del prosumer è **identico su tutti i dongle** — l'id logico è assegnato
dalla cloud alla registrazione (Fase 3.9, vedi `docs/design_id_dinamico.md`): è
proprio per questo che il deploy su hardware funziona senza un binario-per-nodo.

> Convenzioni: `<repo>` = radice del progetto; `<contiki>` = `~/contiki-ng`.
> macOS/zsh: gli URL CoAP vanno **tra apici** (`[...]` è un glob). I `coap-client`
> vogliono sempre **`-L 17`** (vedi guida 2.7). Su Linux le porte sono `/dev/ttyACM*`,
> su macOS `/dev/cu.usbmodem*`.

---

## ⚠️ Le 4 differenze che contano rispetto a Cooja (leggi PRIMA)

1. **Niente convenzione `fd00::20N:N:N:N`.** In Cooja l'IID derivava dall'ordine di
   creazione dei mote. Sui dongle l'IID viene dall'**EUI-64 di fabbrica**
   (`FICR->DEVICEID`) → indirizzi **arbitrari e diversi per chip**. **Non indovinare
   gli indirizzi**: leggili dal log della Cloud App (`registry CoAP <- node=K ...
   addr=<IPv6 reale>`) o dal log seriale di ogni prosumer. Tutto il sistema (matching,
   `PUT /source`, negoziazione P2P) usa gli **indirizzi reali** appresi a runtime —
   non c'è più nessun indirizzo cablato (questa è la Fase 3.9).

2. **Seriale + SLIP su USB CDC.** Il dongle non ha UART: debug e SLIP passano sulla
   stessa porta USB (`NRF_NATIVE_USB=1`). Conseguenza: sul **border router** la porta
   è "occupata" da `tunslip6`, quindi gli indirizzi dei nodi si leggono dai
   **prosumer** o dal **log cloud**, non dal BR.

3. **Radio reale.** La topologia non è più disegnata col mouse (UDGM): dipende dalla
   **distanza fisica** e dagli ostacoli. RPL impiega qualche decina di secondi a
   formare il DODAG; tieni i dongle a portata del BR. Niente "Speed limit 100%": il
   tempo scorre in **tempo reale** (gli slot avanzano alla cadenza vera del firmware).

4. **Id dinamico = niente flapping.** Su hardware il vecchio `idx=(node_id-1)%N_NODES`
   collideva (~96% con 5 dongle) → `client_id` MQTT duplicati → disconnessioni. Ora
   l'id lo assegna la cloud: ogni dongle ottiene un id univoco e stabile per chip. Se
   vedi due `prosumer-K` flappare, stai girando un firmware vecchio: ribuilda.

---

## 0. Prerequisiti

- **6 dongle nRF52840 (PCA10059)** + porte USB (un hub alimentato aiuta).
- Contiki-NG in `<contiki>` con la toolchain ARM (`arm-none-eabi-gcc`).
- **`nrfutil`** installato (`/opt/homebrew/bin/nrfutil` su questa macchina ✓). Per la
  DFU serve il plugin legacy: `nrfutil install nrf5sdk-tools` (vedi Gotcha §9 se
  `pkg generate`/`dfu` non esistono).
- Mosquitto, MySQL 8, JDK 17 + Maven, libcoap (`coap-client`), Docker (per Grafana).
- `firmware/prosumer/node_data.h` e `model.h` sono **committati** (rigenerabili con
  `data/prepare.py` e `ml/export_model.py`).

> **Dati (aggiornato).** Ora i nodi embeddati sono **5** (`N_NODES=5`): i primi 4
> (1,3,299,300) sono richiedenti netti, il **5° = Customer 6 è un donatore** netto nella
> finestra invernale → c'è surplus reale e le negoziazioni P2P si attivano (analisi in
> `docs/scelta_nodi_dataset.md`). La demo di scambio è quindi viva anche su hardware
> (telemetria, registrazione, LED, CoAP, **scambio P2P**). Opzionale: una finestra estiva
> per avere più donatori.

---

## 1. Build dei firmware (target `nrf`, board `nrf52840/dongle`)

A differenza di Cooja (`TARGET=cooja`), qui si compila per il dongle:

```bash
# Firmware prosumer
cd <repo>/firmware/prosumer
make TARGET=nrf BOARD=nrf52840/dongle clean
make TARGET=nrf BOARD=nrf52840/dongle prosumer
# → build/nrf/nrf52840/dongle/prosumer.hex (+ .elf)

# Border router stock (vedi nota RWX qui sotto: serve LDFLAGS_WERROR= )
cd <contiki>/examples/rpl-border-router
make TARGET=nrf BOARD=nrf52840/dongle border-router LDFLAGS_WERROR=
```

> Il `Makefile` del prosumer non cabla `TARGET` (solo `CONTIKI`), quindi gli stessi
> sorgenti che compilano per `cooja` compilano per `nrf`. I moduli `mqtt`+`coap` e le
> risorse `resources/` entrano largamente nella flash da 1 MB / RAM 256 KB del
> nRF52840 (nessun vincolo come su Sky).

> ⚠️ **Due gotcha di toolchain ARM (binutils/GCC recenti, ≥ 14/15)**, già gestiti:
> 1. **`-Werror=format-truncation` in `fmt_kwh`** — risolto nel codice (buffer dei
>    valori "S.mmm" portati a 16 byte in `prosumer.c`). Nessuna azione richiesta.
> 2. **`LOAD segment with RWX permissions` (linker)** — Contiki-NG lo rende fatale
>    (`-Wl,--fatal-warnings`) e la sua guardia aggiunge `--no-warn-rwx-segments` solo
>    per GCC 12/13. Per il **prosumer** il fix è già nel `firmware/prosumer/Makefile`
>    (flag aggiunto per il solo `TARGET=nrf`). Per il **border router** (esempio stock
>    di Contiki-NG, fuori dal nostro repo) passa `LDFLAGS_WERROR=` sulla riga di
>    `make` (disattiva `--fatal-warnings` per quel link), come sopra. Entrambi i
>    firmware sono stati verificati a build su questa toolchain (ARM GNU 15.2).

---

## 2. Identifica le porte seriali dei dongle

Con i 6 dongle collegati, su macOS:

```bash
ls /dev/cu.usbmodem*
# es. /dev/cu.usbmodemD3201043BAB41  /dev/cu.usbmodemDBED513611611  ...
```

Per sapere **quale porta è quale dongle**, scollegane uno alla volta e ri-elenca, oppure
flasha e poi leggi il log seriale (§5). Annotati la porta che userai come **border
router** (una qualsiasi) e quelle dei 5 **prosumer**.

---

## 3. Flash via DFU (bootloader del dongle)

Il PCA10059 ha il **bootloader Nordic Open DFU**. Per ogni dongle:

1. **Entra in DFU**: premi il pulsante **RESET** laterale (quello piccolo, perpendicolare
   alla scheda); il LED rosso pulsa lento = bootloader attivo. (Al primo uso può già
   essere in DFU appena inserito.)
2. **Flasha** il `.hex` con il target Contiki-NG (genera lo zip DFU + carica via seriale):

```bash
# Border router (sul dongle scelto come BR)
cd <contiki>/examples/rpl-border-router
make TARGET=nrf BOARD=nrf52840/dongle border-router.dfu-upload PORT=/dev/cu.usbmodemXXXXBR

# Prosumer (ripeti per i 5 dongle prosumer, una porta diversa ogni volta)
cd <repo>/firmware/prosumer
make TARGET=nrf BOARD=nrf52840/dongle prosumer.dfu-upload PORT=/dev/cu.usbmodemYYYY
```

Sotto il cofano fa `nrfutil pkg generate ... && nrfutil dfu usb-serial -p <PORT>`.
Dopo il flash il dongle si **ri-enumera** con una **nuova** porta `usbmodem` (è il
firmware applicativo, non più il bootloader): ri-elenca `/dev/cu.usbmodem*` prima di
leggerne la seriale.

> **Firmware identico su tutti i prosumer**: flasha lo **stesso** `prosumer.hex` sui 5
> dongle. Niente `-DMY_NODE=k`. L'id arriva dalla cloud.

---

## 4. Bring-up: broker, DB, cloud (uguale alle guide precedenti)

### MySQL (una volta)
```bash
cd <repo>
mysql -u root -p -e "CREATE DATABASE IF NOT EXISTS comunita; \
  CREATE USER IF NOT EXISTS 'comunita'@'localhost' IDENTIFIED BY 'comunita'; \
  GRANT ALL ON comunita.* TO 'comunita'@'localhost'; FLUSH PRIVILEGES;"
mysql -u comunita -pcomunita comunita < db/schema.sql
```

### Broker Mosquitto (listener IPv6 esplicito)
```bash
printf 'listener 1883 ::\nallow_anonymous true\n' > /tmp/mosq-iot.conf
mosquitto -v -c /tmp/mosq-iot.conf
```

### Cloud App (build + run — tienila accesa, è anche la CLI)
```bash
cd <repo>/cloud && mvn -q package        # → target/cloud-0.1.0.jar (test verdi)
java -jar target/cloud-0.1.0.jar
# atteso: ingest MQTT + CoAP server /registry su [fd00::1]:5683 + control loop + CLI
```

---

## 5. Border router + tunslip6 **su USB** (non socket)

Differenza chiave da Cooja: niente Serial Socket su porta 60001. Il border router gira
sul dongle e `tunslip6` parla con la sua **porta USB**:

```bash
cd <contiki>/examples/rpl-border-router    # (o dove tieni tunslip6)
sudo ./tunslip6 -s /dev/cu.usbmodemXXXXBR -B 115200 -t utun11 fd00::1/64
```

- `-s <PORT>` = seriale del dongle BR (al posto di `-a 127.0.0.1 -p 60001`).
- `-B 115200` = baud (CDC ACM lo ignora di fatto, ma `tunslip6` lo richiede).
- `-t utun11` (macOS): se `Resource busy`, scegli una unit libera (`ifconfig | grep utun`).
- Lascialo **in foreground**. All'avvio stampa il prefisso e l'indirizzo del BR.

> ⚠️ **Collisione prefisso `fd00::/64`** (lo stesso gotcha di Cooja): se la LAN
> dell'host usa già `fd00::/64` (router Thread/Matter, Fritz!Box…), i pacchetti verso
> i nodi escono su `en0` invece che nel tunnel → tutti i nodi irraggiungibili **da
> host**. Fix: host-route `/128` su `utun11` verso gli indirizzi reali dei nodi, o
> passa `fd11::1/64` a `tunslip6` e aggiorna i define nel firmware
> (`MQTT_BROKER_IP_ADDR`, `COAP_CLOUD_EP`) + `config.yaml`. La negoziazione **nodo↔nodo**
> è interna alla mesh e non dipende da questa route.

---

## 6. Sanity gate — scopri gli indirizzi reali e verifica la raggiungibilità

Gli indirizzi **non** seguono più `fd00::20N`. Tre modi per scoprirli (in ordine di comodità):

1. **Log della Cloud App** (il più affidabile): a ogni `POST /registry`
   ```
   registry CoAP <- node=1 type=prosumer addr=fd00::f6ce:36xx:xxxx:xxxx
   registry CoAP <- node=2 type=prosumer addr=fd00::f6ce:36yy:yyyy:yyyy
   ```
   Qui vedi sia l'**id assegnato** sia l'**indirizzo IPv6 reale**.
2. **Log seriale del prosumer** (vedi §7): ogni nodo stampa il proprio indirizzo globale.
3. **Routing table del BR**: i nodi figli compaiono come rotte (visibile nei primi log di `tunslip6`).

Poi il gate di raggiungibilità (sostituisci con gli indirizzi reali appresi):
```bash
ping6 -c3 fd00::f6ce:36xx:xxxx:xxxx     # un prosumer
```
Se fallisce per **tutti** → collisione prefisso (§5). Se fallisce per **uno** → quel
dongle è fuori portata radio o non ha ancora un indirizzo globale (dai a RPL 30–60 s).

---

## 7. Leggere la seriale di un prosumer

La porta USB del prosumer porta il debug `printf`. Leggila con `screen` o pyserial:

```bash
screen /dev/cu.usbmodemYYYY 115200
#  (esci con  Ctrl-A  K  y)
# oppure:  python3 -m serial.tools.miniterm /dev/cu.usbmodemYYYY 115200
```

Sequenza di boot attesa (Fase 3.9, boot riordinato):
```
avvio: node_id(hw)=.... in attesa di id dalla cloud
rete pronta: chiedo l'id alla cloud (coap://[fd00::1]:5683)
CoAP register: POST coap://[fd00::1]:5683/registry  {"node":..,"type":"prosumer",...}
id assegnato dalla cloud: node=K -> idx=.. (N_NODES=4, N_SLOTS=672)
MQTT: connesso al broker
MQTT: subscribe community/K/status
MQTT pub community/K/telemetry -> {...,"cls":"...","seq":N}
```
> Se un prosumer resta su "in attesa di id" e ritenta: la cloud non risponde al
> `/registry`. Verifica che `tunslip6` sia su, la Cloud App accesa e il `ping6` al nodo OK.

---

## 8. Smoke test per feature (con i nodi `CONNECTED`)

Usa gli **indirizzi reali** (§6) al posto di `fd00::20N`. Da host usa `-h ::1` per MQTT.

### 1.4 / 1.6 — Telemetria MQTT → MySQL
```bash
mosquitto_sub -h ::1 -t 'community/+/telemetry' -v
# atteso: {"node":K,...,"net":..,"cls":"surplus|neutro|deficit","seq":N}  seq crescente per nodo
mysql -u comunita -pcomunita comunita -e \
  "SELECT node,ts,net_load,seq FROM measurements ORDER BY node,seq DESC LIMIT 10;"
```

### 3.9 / 2.4 / 2.6 — Registrazione dinamica + id assegnato → `devices`
```bash
mosquitto_sub -h ::1 -t 'community/registry' -v          # secondo canale (MQTT) al boot
mysql -u comunita -pcomunita comunita -e "SELECT id,type,protocol,resource FROM devices;"
# atteso: una riga per dongle, protocol=both, id univoci (no collisioni → no flapping)
```
**Verifica chiave hardware:** i 5 prosumer ottengono **5 id distinti** e stabili tra i
riavvii (idempotenza per IID/EUI-64). Spegni e riaccendi un dongle: riprende lo **stesso** id.

### 3.6 — ML a bordo: `cls` dal modello
```bash
mosquitto_sub -h ::1 -t 'community/+/telemetry' -v
# atteso: "cls":"surplus|neutro|deficit" = output di energy_model_predict (non il segno di net)
```

### 2.1 / 2.2 — CoAP server sul nodo + LED (primo uso del LED)
```bash
A=fd00::f6ce:36xx:xxxx:xxxx     # indirizzo reale del prosumer
coap-client -m get -L 17 "coap://[$A]/surplus"     # gen-cons ("S.mmm" kWh)
coap-client -m get -L 17 "coap://[$A]/soc"
coap-client -m put -L 17 -e 'source=community' "coap://[$A]/source"   # → LED VERDE
coap-client -m put -L 17 -e 'source=grid'      "coap://[$A]/source"   # → LED ROSSO
coap-client -m put -L 17 -e 'source=battery'   "coap://[$A]/source"   # → LED GIALLO
```
**Verifica visiva:** il LED RGB del dongle cambia colore fisicamente (grid=ROSSO,
community=VERDE, battery=GIALLO). È il riscontro hardware diretto dell'attuazione.

### 2.7 — `/surplus` Observable (push)
```bash
coap-client -m get -L 17 -s 120 "coap://[$A]/surplus"
# atteso: 2.05 iniziale + notifiche push quando il surplus varia oltre soglia (50 Wh)
```

### 2.3 / 3.8 — Negoziazione P2P e flusso cloud-directed
- **Cloud-directed** (Cloud App accesa): quando il control loop abbina deficit↔surplus,
  ```bash
  mosquitto_sub -h ::1 -t 'community/+/status' -v
  # community/K/status {"get_from":J,"get_from_addr":"<IPv6 reale di J>","amount":..,"source":"community"}
  ```
  Nel log del nodo richiedente: `CoAP client (cloud-directed): ... contatto <addr reale>`
  → `GET /surplus` + `POST /allocate` → `2.04`; sul donatore `CoAP /allocate: from=.. to=..`.
- **Fallback autonomo** (ferma la Cloud App): dopo `WATCHDOG_SLOTS` slot di silenzio, il
  nodo in deficit itera la **neighbor table RPL reale** e negozia da solo
  (`fallback autonomo ... neighbor table RPL`). Riaccesa la cloud, alla prima `status`
  il watchdog si azzera. (Su hardware servono ≥2 dongle a portata, di cui uno in surplus.)

### 3.5 — CLI (nel terminale della Cloud App)
```text
status                 # policy + net/soc dei nodi attivi (Db.latestStates)
set-policy soc         # cambia l'ordinamento del matching (effetto al ciclo dopo)
set-price 0.18         # pubblica community/price (innesco scenario 1, Fase 4)
neighbors <id>         # GET CoAP /neighbors al nodo → neighbor table reale (addr, NDP, ruolo)
```
```bash
mosquitto_sub -h ::1 -t 'community/price' -v     # verifica set-price
```
> `neighbors <id>` è particolarmente utile su hardware: mostra la **topologia radio
> reale** appresa da RPL (quali dongle si "vedono", chi è parent/peer), che dipende
> dalla disposizione fisica.

### 3.4 — Attuatori persistiti
```bash
mysql -u comunita -pcomunita comunita -e "SELECT node,source,led,updated_at FROM actuators;"
# atteso: una riga per nodo comandato (community=GREEN / grid=RED), aggiornata a ogni ciclo
```

### 1.7 — Grafana
```bash
cd <repo>/grafana && docker compose up -d        # → http://localhost:3000 (admin/admin)
```
Datasource MySQL su `host.docker.internal:3306`, **Session timezone = UTC** (guida 1.7).

---

## 9. Riepilogo per terminale

| # | Terminale | Comando chiave (hardware) |
|---|-----------|---------------------------|
| — | build | `make TARGET=nrf BOARD=nrf52840/dongle prosumer` ; BR: `... border-router LDFLAGS_WERROR=` ; `mvn -q package` |
| — | flash | `make ... prosumer.dfu-upload PORT=/dev/cu.usbmodemYYYY` (×5) + BR (×1) |
| T1 | MySQL | `mysql ... < db/schema.sql` (una volta) |
| T2 | broker | `mosquitto -v -c /tmp/mosq-iot.conf` |
| T3 | tunslip6 | `sudo ./tunslip6 -s /dev/cu.usbmodemXXXXBR -B 115200 -t utun11 fd00::1/64` |
| T4 | sanity | `ping6 <indirizzo reale prosumer>` (appreso dal log cloud) |
| T5 | cloud + CLI | `java -jar cloud/target/cloud-0.1.0.jar` |
| T6 | Grafana | `docker compose up -d` |
| + | osserva | `mosquitto_sub -h ::1 -t 'community/#' -v` ; `coap-client -m get -L 17 "coap://[$A]/surplus"` ; `screen /dev/cu.usbmodemYYYY 115200` |

**Ordine di avvio:** build → flash tutti i dongle → T1 → T2 → T5 (cloud su) → collega il
BR e avvia T3 → attendi RPL (30–60 s) → T4 (gate con indirizzi reali) → smoke test.

---

## 10. Troubleshooting hardware

| Sintomo | Causa | Fix |
|---------|-------|-----|
| Build firmware: `error: ... output may be truncated` (`format-truncation`) | toolchain ARM recente, `-Werror` | già risolto (buffer "S.mmm" a 16 byte in `prosumer.c`); ripull se vedi ancora l'errore |
| Link: `LOAD segment with RWX permissions` → `ld returned 1` | binutils ≥ 2.39 + `--fatal-warnings`; guardia Contiki solo GCC 12/13 | prosumer: già nel Makefile; **border router**: `make ... border-router LDFLAGS_WERROR=` |
| `nrfutil: error ... pkg/dfu unknown` | il nuovo `nrfutil` (Rust) non ha i comandi DFU | `nrfutil install nrf5sdk-tools` (plugin legacy) |
| `dfu usb-serial` non trova il dongle | non è in bootloader | premi **RESET**; LED rosso pulsa = DFU; ricontrolla `PORT` |
| Dopo il flash la porta `usbmodem` "sparisce" | il dongle si ri-enumera (app ≠ bootloader) | ri-elenca `ls /dev/cu.usbmodem*` (porta nuova) |
| `tunslip6: open <port>: Resource busy` | porta già aperta (screen/altro tunslip6) | chiudi gli altri client seriali; o porta sbagliata |
| Tutti i nodi KO a `ping6` ma `tunslip6` up | collisione prefisso `fd00::/64` LAN↔tun | host-route `/128` su `utun11` o prefisso `fd11::/64` (§5) |
| Un solo nodo KO | fuori portata radio / RPL non ancora formato | avvicinalo al BR; attendi 30–60 s |
| Indirizzo `coap-client` non risponde | hai usato `fd00::20N` (convenzione Cooja) | usa l'indirizzo **reale** dal log cloud `registry CoAP <- ... addr=` (§6) |
| Due `prosumer-K` flappano su MQTT | firmware vecchio (id da `% N_NODES`) | ribuilda/riflasha (Fase 3.9: id dalla cloud) |
| Nodo bloccato su "in attesa di id" | cloud/`/registry` irraggiungibile | Cloud App accesa + tun up + `ping6` al nodo OK |
| `coap-client` → `4.00 Bad Request` | libcoap aggiunge `Request-Tag` | sempre **`-L 17`** |
| `zsh: no matches found: coap://[...]` | `[...]` glob di zsh | URL **tra apici** |
| Niente debug dal border router | su USB la seriale del BR è presa da SLIP | leggi gli indirizzi dai prosumer o dal log cloud |

---

## 11. Note di consegna / esame

- **Bottone (override/islanding): ancora da implementare** nel firmware — su hardware il
  dongle ha il pulsante utente (`board-buttons.c`), ma la logica di override non è ancora
  cablata in `prosumer.c`. Documentarlo come pendente finché non c'è.
- I requisiti del bando (MQTT+CoAP, registrazione dinamica su entrambi, ML a bordo,
  closed-loop, CLI, **LED** e **bottone**, Grafana) vanno spuntati su hardware reale per
  la demo. Questa guida copre tutto tranne il **bottone** (vedi sopra).
- Per la demo a cronometro conviene pre-flashare i 6 dongle e pre-avviare DB/broker/cloud,
  lasciando in scena solo `tunslip6` + i `mosquitto_sub`/`coap-client` di verifica.

---

## 12. Guide collegate

- **`docs/runbook_cooja.md`** — stesso stack in Cooja (gemello simulato di questa guida).
- **`docs/design_id_dinamico.md`** — perché l'id è assegnato dalla cloud (chiave per hardware).
- **`docs/guida_test_2.3_3.5_3.6.md`** — neighbor table RPL, CLI, ML a bordo, cloud-directed.
- **`docs/guida_test_2.7_observe.md`** — Observe su `/surplus`, gotcha `coap-client` (`-L 17`).
- **`docs/guida_test_1.7_grafana.md`** — datasource MySQL + gotcha fuso UTC.
</content>
</invoke>
