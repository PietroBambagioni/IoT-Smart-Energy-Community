# Guida test su hardware reale — dongle nRF52840 (NO Cooja)

Procedura end-to-end per portare su l'intero stack (Fasi 1→3) sui **dongle fisici
nRF52840 (PCA10059)**, senza simulatore. È il gemello hardware di `docs/runbook_cooja.md`:
stessa logica, stesso cloud, stessi contratti §4 — cambia **solo** il livello fisico
(radio IEEE 802.15.4 reale, seriale su USB, flashing DFU, indirizzi IPv6 reali).

> **Metodo di build/flash = quello dei lab Righetti** (Lab 1/3/6): piattaforma
> **`TARGET=nrf52840 BOARD=dongle`**, flash con `make ... <prog>.dfu-upload PORT=...`
> (tool `nrfutil` + `nrf5sdk-tools`), seriale con `make login`, border router con
> `make ... connect-router`. Stessa toolchain dei lab: **ARM GNU 15.2.rel1**.

Setup d'esame: **5 prosumer + 1 border router = 6 dongle** (scalabile a qualsiasi N).
Il firmware del prosumer è **identico su tutti i dongle** — l'id logico è assegnato
dalla cloud alla registrazione (Fase 3.9, vedi `docs/design_id_dinamico.md`): è
proprio per questo che il deploy su hardware funziona senza un binario-per-nodo.

> Convenzioni: `<repo>` = radice del progetto; `<contiki>` = `~/contiki-ng`.
> macOS/zsh: gli URL CoAP vanno **tra apici** (`[...]` è un glob). I `coap-client`
> vogliono sempre **`-L 17`** (vedi guida 2.7). Su macOS le porte sono `/dev/cu.usbmodem*`
> (nei lab Righetti, su Linux, sono `/dev/ttyACM*`).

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
   è "occupata" da `tunslip6`/`connect-router`, quindi gli indirizzi dei nodi si
   leggono dai **prosumer** (`make login`) o dal **log cloud**, non dal BR.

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
- Contiki-NG in `<contiki>` con la toolchain ARM (**ARM GNU 15.2.rel1**, come nei lab).
- **`nrfutil`** installato (`/opt/homebrew/bin/nrfutil` su questa macchina ✓) + il
  plugin dei comandi DFU: `nrfutil install nrf5sdk-tools` (fornisce `pkg` e `dfu`).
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

## 1. Build dei firmware (`TARGET=nrf52840 BOARD=dongle`, metodo Righetti)

> 🚨 **CRITICO — border router e prosumer DEVONO stare sulla stessa piattaforma.** Usa
> **`TARGET=nrf52840 BOARD=dongle`** per *entrambi* (metodo Righetti). Contiki-NG ha due
> piattaforme per lo stesso chip: la legacy **`nrf52840`** (`arch/cpu/nrf52840`, USB
> "nRF52 USB CDC on Contiki-NG") e la nuova **`nrf`** (`arch/cpu/nrf`, tinyusb, USB
> "Contiki_NG USB"): usano **driver radio diversi** → se il BR è su una e i prosumer
> sull'altra, **i nodi non si vedono in radio e RPL non si forma** (nessuna
> registrazione, MQTT muto). Controllo: `ioreg -p IOUSB -l | grep "USB Product Name"` →
> tutti i nodi devono avere lo **stesso** product name.

A differenza di Cooja (`TARGET=cooja`), qui si compila per il dongle con la piattaforma
dei lab:

```bash
# Firmware prosumer
cd <repo>/firmware/prosumer
make TARGET=nrf52840 BOARD=dongle clean
make TARGET=nrf52840 BOARD=dongle prosumer
# → build/nrf52840/dongle/prosumer.nrf52840 (ELF); l'.hex lo genera il dfu-upload

# Border router stock (vedi nota RWX qui sotto: serve LDFLAGS_WERROR= )
cd <contiki>/examples/rpl-border-router
make TARGET=nrf52840 BOARD=dongle border-router LDFLAGS_WERROR=
```

> **Comodità (lab Righetti):** `make savetarget TARGET=nrf52840 BOARD=dongle` crea un
> `Makefile.target` così non devi ripetere `TARGET=`/`BOARD=` a ogni comando.

> Il `Makefile` del prosumer non cabla `TARGET` (solo `CONTIKI`), quindi gli stessi
> sorgenti che compilano per `cooja` compilano per `nrf52840`. I moduli `mqtt`+`coap` e
> le risorse `resources/` entrano largamente nella flash da 1 MB / RAM 256 KB del
> nRF52840 (nessun vincolo come su Sky).

> ⚠️ **Due gotcha della toolchain ARM 15.2 (binutils ≥ 2.39 + GCC 15)**, già gestiti:
> 1. **`-Werror=format-truncation` in `fmt_kwh`** — risolto nel codice (buffer dei
>    valori "S.mmm" portati a 16 byte in `prosumer.c`). Nessuna azione richiesta.
> 2. **`LOAD segment with RWX permissions` (linker)** — Contiki-NG lo rende fatale
>    (`-Wl,--fatal-warnings`) e la sua guardia aggiunge `--no-warn-rwx-segments` solo
>    per GCC 12/13. Per il **prosumer** il fix è già nel `firmware/prosumer/Makefile`
>    (flag aggiunto per i target `nrf`/`nrf52840`). Per il **border router** (esempio
>    stock di Contiki-NG, fuori dal nostro repo) passa `LDFLAGS_WERROR=` sulla riga di
>    `make` (disattiva `--fatal-warnings` per quel link), come sopra. Entrambi i
>    firmware sono stati verificati a build su questa toolchain.

---

## 2. Identifica le porte seriali dei dongle

Con i dongle collegati, su macOS:

```bash
ls /dev/cu.usbmodem*
# es. /dev/cu.usbmodemD3201043BAB41  /dev/cu.usbmodemDBED513611611  ...
```

Per sapere **quale porta è quale dongle**, scollegane uno alla volta e ri-elenca, oppure
flasha e poi leggi il log seriale (§7). Annota la porta del dongle che usi come **border
router** e quelle dei 5 **prosumer**.

> Verifica utile (chi sta girando cosa): `ioreg -p IOUSB -l | grep -i "USB Product Name"`.
> Un dongle col firmware applicativo compare come **`nRF52 USB CDC on Contiki_NG`**; in
> **bootloader DFU** compare invece come **`Open DFU Bootloader`** (Nordic). Serve per
> capire se sei pronto a flashare (§3).

---

## 3. Flash via DFU — **prima metti il dongle in bootloader** (causa #1 di errore)

Il PCA10059 si flasha via **Nordic Open DFU**, ma il bootloader risponde **solo se il
dongle è in modalità DFU**. Se il dongle sta già eseguendo il firmware Contiki (come
dopo un primo flash, o se ti arrivano già programmati), il `dfu-upload` fallisce con:

```
TypeError: cannot convert 'NoneType' object to bytearray   (in __get_mtu)
```

Non è un bug del comando: è il dongle **non in bootloader** → nessuna risposta DFU.

**Per ogni dongle:**

1. **Entra in DFU**: premi il pulsante **RESET** (`SW2`, il tastino laterale vicino al
   connettore USB). Il **LED rosso pulsa lentamente** = bootloader attivo. Il dongle si
   **ri-enumera** come `Open DFU Bootloader` con una porta `/dev/cu.usbmodem*`
   **possibilmente diversa** → ri-elenca `ls /dev/cu.usbmodem*` e usa quella.
2. **Flasha** (target Righetti: genera lo zip DFU + carica via seriale):

```bash
# Border router (sul dongle scelto come BR, in bootloader)
cd <contiki>/examples/rpl-border-router
make TARGET=nrf52840 BOARD=dongle border-router.dfu-upload PORT=/dev/cu.usbmodemXXXX

# Prosumer (ripeti per i 5 dongle, ognuno in bootloader, una porta diversa ogni volta)
cd <repo>/firmware/prosumer
make TARGET=nrf52840 BOARD=dongle prosumer.dfu-upload PORT=/dev/cu.usbmodemYYYY

make login TARGET=nrf52840 BOARD=dongle PORT=/dev/cu.usbmodemYYYY
```

Sotto il cofano: `nrfutil pkg generate ... && nrfutil dfu usb-serial -p <PORT>`. A fine
flash il dongle **riparte sul firmware applicativo** e si ri-enumera di nuovo (porta che
cambia ancora): ri-elenca prima di leggerne la seriale (§7).

> **Firmware identico su tutti i prosumer**: flasha lo **stesso** binario sui 5 dongle.
> Niente `-DMY_NODE=k`. L'id arriva dalla cloud (Fase 3.9).

### Flash di tutti i dongle con un comando — `scripts/flash_dongles.sh`

Lo script flasha in un colpo solo **tutti i dongle attualmente in bootloader DFU**, con
il ruolo scelto (rileva gli "Open DFU Bootloader", risolve la porta, lancia il
`dfu-upload` per ognuno). È ri-eseguibile: se un bootloader scade, ripremi RESET su quei
dongle e rilancia (flasha solo quelli tornati in DFU).

```bash
cd <repo>
# 1) metti in DFU il dongle del border router (RESET) e flashalo:
scripts/flash_dongles.sh border-router
# 2) metti in DFU i 5 prosumer (RESET su ciascuno) e flashali tutti:
scripts/flash_dongles.sh prosumer        # 'prosumer' e' anche il default
```

Opzioni: `--no-build` salta la compilazione; `CONTIKI=/path` override del path Contiki-NG.
Se non trova dongle in DFU, te lo dice e ti ricorda di premere RESET.

**Flash + monitor seriale in un colpo** — `scripts/flash_and_login.sh` flasha tutti i DFU
e poi apre una finestra Terminal.app con `make login` per ogni dongle programmato (comodo
per vedere il boot e il join RPL):

```bash
scripts/flash_and_login.sh prosumer          # flash + login (una finestra per dongle)
scripts/flash_and_login.sh prosumer --here   # login solo del 1° dongle, nel terminale corrente
scripts/flash_and_login.sh --no-login        # solo flash
```

> **Fallback se il `dfu usb-serial` legacy continua a fallire** (anche in bootloader, su
> alcune combinazioni `pc-nrfutil`/pyserial): usa il tool moderno
> `nrfutil install device` poi
> `nrfutil device program --firmware build/nrf52840/dongle/<prog>.hex --traits nordicDfu`
> (dongle sempre in bootloader). Il metodo dei lab resta il `dfu-upload` qui sopra.

---

## 4. Bring-up: broker, DB, build della cloud

> ⚠️ **La Cloud App si *avvia* dopo (§5), a tunnel su:** il suo server CoAP fa bind su
> `[fd00::1]:5683` e `fd00::1` esiste sull'host solo con `connect-router` attivo. Qui si
> preparano broker, DB e si **compila** soltanto.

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

### Build della cloud (il *run* è al §5, dopo il tunnel)

```bash
cd <repo>/cloud && mvn -q package        # → target/cloud-0.1.0.jar (test verdi)
```

---

## 5. Border router + tunnel — `make connect-router` (metodo Righetti)

Differenza chiave da Cooja: niente Serial Socket su porta 60001. Il border router gira
sul dongle e il tunnel si apre con il target del Lab 6, che wrappa `tunslip6` sulla
**porta USB** del BR:

```bash
cd <contiki>/examples/rpl-border-router
make TARGET=nrf52840 BOARD=dongle PORT=/dev/cu.usbmodemXXXX connect-router
# equivale a:  sudo tunslip6 -s /dev/cu.usbmodemXXXX fd00::1/64   (PREFIX di default)
```

Lascialo **in foreground**: all'avvio stampa il prefisso e l'indirizzo del BR.

> **macOS — unit `utun`.** `connect-router` non passa `-t`; se serve scegliere una unit
> (`Resource busy`, o per le host-route del gotcha sotto) usa il `tunslip6` a mano:
> ```bash
> sudo <contiki>/tools/serial-io/tunslip6 -s /dev/cu.usbmodemXXXX -t utun11 fd00::1/64
> ```
> (`-B 115200` opzionale: la CDC ACM lo ignora.)

> ⚠️ **Collisione prefisso `fd00::/64`** (lo stesso gotcha di Cooja): se la LAN
> dell'host usa già `fd00::/64` (router Thread/Matter, Fritz!Box…), i pacchetti verso
> i nodi escono su `en0` invece che nel tunnel → tutti i nodi irraggiungibili **da
> host**. Fix: host-route `/128` su `utun11` verso gli indirizzi reali dei nodi, o
> passa `fd11::1/64` come `PREFIX` (`make ... PREFIX=fd11::1/64 connect-router`) e
> aggiorna i define nel firmware (`MQTT_BROKER_IP_ADDR`, `COAP_CLOUD_EP`) + `config.yaml`.
> La negoziazione **nodo↔nodo** è interna alla mesh e non dipende da questa route.

### Ora avvia la Cloud App (a tunnel su — è anche la CLI)

Con `connect-router` attivo (`fd00::1` presente sull'host), in un altro terminale:

```bash
cd <repo>/cloud && java -jar target/cloud-0.1.0.jar
# atteso: ingest MQTT + CoAP server /registry su [fd00::1]:5683 + control loop + CLI
```

Se la lanci **senza** tunnel → `IllegalStateException: None of the server endpoints could
be started` (bind su `[fd00::1]:5683` fallito): avvia prima `connect-router` (§5).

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
3. **Routing table del BR**: i nodi figli compaiono come rotte (nei primi log di `connect-router`).

Poi il gate di raggiungibilità (sostituisci con gli indirizzi reali appresi):

```bash
ping6 -c3 fd00::f6ce:36xx:xxxx:xxxx     # un prosumer
```

Se fallisce per **tutti** → collisione prefisso (§5). Se fallisce per **uno** → quel
dongle è fuori portata radio o non ha ancora un indirizzo globale (dai a RPL 30–60 s).

---

## 7. Leggere la seriale di un prosumer — `make login` (metodo Righetti)

```bash
cd <repo>/firmware/prosumer
make login TARGET=nrf52840 BOARD=dongle PORT=/dev/cu.usbmodemYYYY
# alternativa: screen /dev/cu.usbmodemYYYY 115200   (esci con Ctrl-A K y)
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
> `/registry`. Verifica che il tunnel (`connect-router`) sia su, la Cloud App accesa e
> il `ping6` al nodo OK.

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

| # | Terminale | Comando chiave (hardware, metodo Righetti) |
|---|-----------|--------------------------------------------|
| — | build | `make TARGET=nrf52840 BOARD=dongle prosumer` ; BR: `... border-router LDFLAGS_WERROR=` ; `mvn -q package` |
| — | flash | dongle in **bootloader** (RESET) → `scripts/flash_dongles.sh prosumer` (tutti i DFU) o `make TARGET=nrf52840 BOARD=dongle <prog>.dfu-upload PORT=...` |
| T1 | MySQL | `mysql ... < db/schema.sql` (una volta) |
| T2 | broker | `mosquitto -v -c /tmp/mosq-iot.conf` |
| T3 | tunnel BR | `make TARGET=nrf52840 BOARD=dongle PORT=/dev/cu.usbmodemXXXX connect-router` |
| T4 | sanity | `ping6 <indirizzo reale prosumer>` (appreso dal log cloud) |
| T5 | cloud + CLI | `java -jar cloud/target/cloud-0.1.0.jar` |
| T6 | Grafana | `docker compose up -d` |
| + | osserva | `mosquitto_sub -h ::1 -t 'community/#' -v` ; `coap-client -m get -L 17 "coap://[$A]/surplus"` ; `make login ... PORT=...` |

**Ordine di avvio:** build → (RESET +) flash tutti i dongle → T1 → T2 → **T3 (collega il BR
e avvia `connect-router`: crea `fd00::1` sull'host)** → T5 (cloud — il suo server CoAP fa bind
su `[fd00::1]:5683`, quindi il tunnel dev'essere già su) → attendi RPL (30–60 s) → T4 (gate con
indirizzi reali) → smoke test.

> ⚠️ **La cloud va avviata DOPO il tunnel.** Se lanci `java -jar ...` senza `connect-router`
> attivo, il server CoAP non riesce a fare bind su `[fd00::1]:5683` →
> `IllegalStateException: None of the server endpoints could be started`. Prima il tunnel,
> poi la cloud.

---

## 10. Troubleshooting hardware

| Sintomo | Causa | Fix |
|---------|-------|-----|
| `dfu usb-serial` → `TypeError: ... NoneType ... __get_mtu` | dongle **non in bootloader** (sta girando il firmware Contiki) | premi **RESET** (`SW2`): LED rosso pulsa = DFU; ri-elenca le porte e usa la nuova |
| `dfu usb-serial` fallisce anche in bootloader | incompatibilità `pc-nrfutil`/pyserial | usa il moderno `nrfutil device program --firmware <hex> --traits nordicDfu` (§3) |
| Build firmware: `error: ... output may be truncated` (`format-truncation`) | toolchain ARM 15.x, `-Werror` | già risolto (buffer "S.mmm" a 16 byte in `prosumer.c`); ripull se vedi ancora l'errore |
| Link: `LOAD segment with RWX permissions` → `ld returned 1` | binutils ≥ 2.39 + `--fatal-warnings`; guardia Contiki solo GCC 12/13 | prosumer: già nel Makefile (`nrf`/`nrf52840`); **border router**: `make ... border-router LDFLAGS_WERROR=` |
| `nrfutil: command pkg/dfu not found` | manca il plugin DFU | `nrfutil install nrf5sdk-tools` |
| Dopo il flash la porta `usbmodem` "cambia/sparisce" | il dongle si ri-enumera (app ↔ bootloader) | ri-elenca `ls /dev/cu.usbmodem*` (porta nuova) |
| `tunslip6/connect-router: open <port>: Resource busy` | porta già aperta (`make login`/altro tunnel) | chiudi gli altri client seriali; o porta sbagliata |
| Tutti i nodi KO a `ping6` ma il tunnel è up | collisione prefisso `fd00::/64` LAN↔tun | host-route `/128` su `utun11` o `PREFIX=fd11::1/64` (§5) |
| **Nessun nodo aggancia RPL** (no rotte `fd00::<nodo>`, MQTT muto, `devices` vuota) | BR e prosumer su **piattaforme diverse** (`nrf` vs `nrf52840`) → radio incompatibile | flasha **tutto** con `TARGET=nrf52840 BOARD=dongle`; `ioreg ... "USB Product Name"` deve dare lo stesso nome per tutti |
| Un solo nodo KO | fuori portata radio / RPL non ancora formato | avvicinalo al BR; attendi 30–60 s |
| Indirizzo `coap-client` non risponde | hai usato `fd00::20N` (convenzione Cooja) | usa l'indirizzo **reale** dal log cloud `registry CoAP <- ... addr=` (§6) |
| Due `prosumer-K` flappano su MQTT | firmware vecchio (id da `% N_NODES`) | ribuilda/riflasha (Fase 3.9: id dalla cloud) |
| Cloud: `None of the server endpoints could be started` | il server CoAP fa bind su `[fd00::1]:5683` ma il tunnel non è su | avvia **prima** `connect-router` (crea `fd00::1`), **poi** la cloud |
| Cloud: `Configuration contains no definitions!` | (storico) moduli Californium non registrati | già risolto (`CoapConfig.register()`/`UdpConfig.register()` in `App.java`); rifai `mvn package` |
| Nodo bloccato su "in attesa di id" | cloud/`/registry` irraggiungibile | Cloud App accesa + tunnel up + `ping6` al nodo OK |
| `coap-client` → `4.00 Bad Request` | libcoap aggiunge `Request-Tag` | sempre **`-L 17`** |
| `zsh: no matches found: coap://[...]` | `[...]` glob di zsh | URL **tra apici** |
| Niente debug dal border router | su USB la seriale del BR è presa dal tunnel | leggi gli indirizzi dai prosumer (`make login`) o dal log cloud |

---

## 11. Note di consegna / esame

- **Bottone (override/islanding): ancora da implementare** nel firmware — su hardware il
  dongle ha il pulsante utente (`board-buttons.c`), ma la logica di override non è ancora
  cablata in `prosumer.c`. Documentarlo come pendente finché non c'è.
- I requisiti del bando (MQTT+CoAP, registrazione dinamica su entrambi, ML a bordo,
  closed-loop, CLI, **LED** e **bottone**, Grafana) vanno spuntati su hardware reale per
  la demo. Questa guida copre tutto tranne il **bottone** (vedi sopra).
- Per la demo a cronometro conviene pre-flashare i 6 dongle e pre-avviare DB/broker/cloud,
  lasciando in scena solo `connect-router` + i `mosquitto_sub`/`coap-client` di verifica.

---

## 12. Guide collegate

- **`docs/runbook_cooja.md`** — stesso stack in Cooja (gemello simulato di questa guida).
- **`docs/design_id_dinamico.md`** — perché l'id è assegnato dalla cloud (chiave per hardware).
- **`docs/guida_test_2.3_3.5_3.6.md`** — neighbor table RPL, CLI, ML a bordo, cloud-directed.
- **`docs/guida_test_2.7_observe.md`** — Observe su `/surplus`, gotcha `coap-client` (`-L 17`).
- **`docs/guida_test_1.7_grafana.md`** — datasource MySQL + gotcha fuso UTC.
- **Lab Righetti** (`file_prof/Righetti/`): Lab 1 (toolchain + `nrfutil`), Lab 3 (build/flash/`login`), Lab 6 (`connect-router`).
</content>
