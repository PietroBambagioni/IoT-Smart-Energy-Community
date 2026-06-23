# DEBUG — i prosumer sui dongle nRF52840 non si registrano (handoff)

> File di passaggio per riprendere il debug in una chat pulita. Contiene: obiettivo,
> cosa funziona, il problema aperto, **tutte le modifiche già fatte** (non rifarle) e i
> prossimi passi. Progetto: comunità energetica P2P (vedi `CLAUDE.md`,
> `docs/guida_test_hardware_dongle.md`). Deploy su **hardware reale**, NO Cooja.

## Obiettivo
Far girare lo stack su **6 dongle nRF52840 (PCA10059)**: 1 border router + 5 prosumer.
I prosumer devono registrarsi sulla cloud (CoAP `POST /registry` → id assegnato),
connettersi a MQTT e pubblicare telemetria → tabelle `devices`/`measurements` popolate.
Metodo build/flash = lab Righetti: **`TARGET=nrf52840 BOARD=dongle`**, toolchain ARM GNU 15.2.

## Stato runtime attuale (al momento dell'handoff)
- **Border router**: dongle su porta `/dev/cu.usbmodemD3201043BAB41`, indirizzo globale
  **`fd00::f6ce:3620:b4ba:4310`**. Fa da root RPL, **`ping6` dall'host = 0% loss** ✅.
- **Tunnel**: `connect-router` (tunslip6) attivo, `fd00::1/64` su `utun10` ✅.
- **Cloud**: `java -jar cloud/target/cloud-0.1.0.jar` in esecuzione ✅ (ingest MQTT +
  CoAP `/registry` su `[fd00::1]:5683` + control loop + CLI).
- **Prosumer**: 5 dongle flashati con firmware prosumer **`nrf52840`** (riflashati con il
  fix `REST_MAX_CHUNK_SIZE=256`, vedi sotto). Tutti enumerano (`Contiki_NG` / `nRF52 USB CDC`).
- **PROBLEMA**: `devices` **vuota**, nessuna `measurements` recente, MQTT muto su
  `community/#`. I prosumer non risultano registrati.

## Cosa FUNZIONA (accertato)
- BR sano e raggiungibile (ping OK), DODAG attivo, tunnel su, cloud su.
- **La radio/RPL funziona**: prima del fix sul payload, la cloud ha ricevuto un
  `POST /registry` da un nodo (vedi sotto) → i nodi *raggiungono* la cloud.
- BR e prosumer sono sulla **stessa piattaforma** `nrf52840` (stesso MAC CSMA, stesso
  canale 802.15.4). [Gotcha già risolto: prima il BR era su piattaforma `nrf` (USB
  "Contiki_NG USB") e i prosumer su `nrf52840` (USB "nRF52 USB CDC on Contiki-NG") →
  driver radio diversi → nessun aggancio. Ora entrambi `nrf52840`.]

## Indizio chiave e fix applicato
Nel terminale della cloud era comparso:
```
RegistryResource: payload scartato: Unexpected end-of-input in VALUE_STRING
 at [Source: REDACTED; line: 1, column: 65] (through reference chain:
 com.comunita.model.Device["res"]->java.util.ArrayList[1])
```
→ Il payload `POST /registry` (~114 byte, §4.1:
`{"node":..,"type":"prosumer","cap_kwp":"1.68","res":["/surplus","/soc","/allocate","/source"],"proto":["mqtt","coap"]}`)
veniva **troncato a 64 byte** (colonna 65 ≈ `REST_MAX_CHUNK_SIZE 64`): il client CoAP
del nodo inviava solo il primo blocco → JSON spezzato a metà di `res` → cloud scarta →
nessun id → il nodo resta in `STATE_REGISTERING`, non passa a MQTT.

**Fix fatto**: `firmware/prosumer/project-conf.h` → `REST_MAX_CHUNK_SIZE` **64 → 256**.
Firmware ricompilato (`make TARGET=nrf52840 BOARD=dongle prosumer`, build OK) e i 5
prosumer **riflashati** (`scripts/flash_dongles.sh prosumer`, 5/5 ok).

**MA**: dopo il reflash, dopo ~2-3 min, `devices` è ancora vuota. Da qui il debug aperto.

## PROSSIMI PASSI (da fare nella chat pulita)
1. **Leggere il terminale della cloud** (`java -jar ...`) — è il segnale di verità. Casi:
   - `registry CoAP <- node=K ... addr=fd00::...` → fix OK, id assegnato (attendere che
     `devices`/`measurements` si popolino, poi proseguire con gli smoke test).
   - `payload scartato: Unexpected end-of-input ...` **ancora** → il payload arriva ancora
     tagliato. Verificare: (a) che i dongle abbiano davvero il binario nuovo (rebuild
     pulito `make clean && make`, riflash); (b) se il troncamento è a 64 il fix non è
     attivo, se è ad altra colonna è un altro limite; (c) possibile che serva gestione
     **block1** lato Californium o un buffer uIP/CoAP più grande sul nodo
     (`COAP_MAX_BLOCK_SIZE`, `UIP_CONF_BUFFER_SIZE`).
   - Niente di nuovo → i nodi non raggiungono la cloud dopo il reboot (RPL non riagganciato
     o nodi fermi): dare tempo / power-cycle / avvicinare al BR.
2. **Verificare l'indirizzo del BR** ancora valido: `ping6 fd00::f6ce:3620:b4ba:4310`.
3. Se serve la seriale del nodo: **`serialdump` NON cattura l'output USB-CDC nativo** di
   questi dongle (connette ma resta muto — problema di DTR del tool, non del nodo).
   Provare un terminale che asserisce DTR (es. `screen`, o `python -m serial.tools.miniterm
   <port> 115200`) per leggere `avvio... / rete pronta... / CoAP register: POST ... id=`.

## Modifiche già fatte in questa sessione (NON rifarle)
**Firmware** (`firmware/prosumer/`):
- `prosumer.c`: buffer `s_gen/s_cons/s_net/s_soc` e `s_amount` da `[12]` a `[16]`
  (fix `-Werror=format-truncation` della toolchain ARM 15.2).
- `Makefile`: `LDFLAGS += -Wl,--no-warn-rwx-segments` guardato a `TARGET` ∈ {nrf,nrf52840}
  (fix warning RWX reso fatale da `--fatal-warnings` di Contiki-NG con GCC ≥ 14).
- `project-conf.h`: `REST_MAX_CHUNK_SIZE` 64 → **256** (fix troncamento registry, vedi sopra).

**Cloud** (`cloud/`):
- `pom.xml`: aggiunto `ServicesResourceTransformer` allo shade plugin (hardening SPI uber-jar).
- `src/main/java/com/comunita/App.java`: aggiunti `CoapConfig.register();` e
  `UdpConfig.register();` prima di `Configuration.getStandard()` (+ import) — fix
  `IllegalStateException: Configuration contains no definitions!` di Californium 3.x.

**Script nuovi** (`scripts/`):
- `flash_dongles.sh [prosumer|border-router] [--no-build]`: flasha **tutti** i dongle in
  bootloader DFU con il ruolo scelto. Rileva gli "Open DFU Bootloader" via `ioreg`,
  risolve la porta, lancia `make ... <prog>.dfu-upload`. BR usa `LDFLAGS_WERROR=`.
- `flash_and_login.sh [ruolo] [--here|--no-login]`: come sopra + apre `make login`
  (monitor seriale) per ogni dongle. (Nota: il login soffre del limite serialdump qui sopra.)

**Docs**:
- `docs/guida_test_hardware_dongle.md`: guida end-to-end hardware (metodo Righetti).
- `CLAUDE.md` + `Implementation_Plan_ComunitaP2P.md`: aggiornati con build hardware e gotcha.

## Gotcha hardware appresi (riferimento rapido)
- **DFU**: un dongle si flasha solo in **bootloader** (tasto RESET `SW2`, LED rosso che
  pulsa). Se non in DFU: `nrfutil dfu` dà `__get_mtu / NoneType` o `No Response: 0x5B`.
- I **serial USB cambiano** tra bootloader e app dello stesso chip → non fidarsi del nome
  porta; andare per conteggio e per etichetta `ioreg ... "USB Product Name"`.
- **BR e prosumer DEVONO essere stessa piattaforma** (`nrf52840`), altrimenti radio incompatibile.
- La **cloud va avviata dopo il tunnel** (`connect-router`): il server CoAP fa bind su
  `[fd00::1]:5683`, che esiste solo a tunnel su.
- Con RPL **non-storing**, l'host **non** ha rotte per-nodo (`netstat` mostra solo
  `fd00::/64`→tun): non è un indicatore di mancato aggancio. Usare `devices`/MQTT/log cloud.

## Comandi utili
```bash
# stato dongle (DFU vs app)
ioreg -p IOUSB -l -w0 | grep -iE '"USB Product Name"|"USB Serial Number"'

# flash (dopo RESET dei dongle nel ruolo voluto)
scripts/flash_dongles.sh prosumer
scripts/flash_dongles.sh border-router      # un solo dongle in DFU = il BR

# border router + tunnel (sudo) e cloud
make -C ~/contiki-ng/examples/rpl-border-router TARGET=nrf52840 BOARD=dongle \
     PORT=/dev/cu.usbmodemD3201043BAB41 connect-router
cd cloud && java -jar target/cloud-0.1.0.jar

# verifica registrazioni / telemetria
ping6 -c3 fd00::f6ce:3620:b4ba:4310
mysql -u comunita -pcomunita comunita -e "SELECT id,type,protocol,resource FROM devices;"
mysql -u comunita -pcomunita comunita -e "SELECT node,ts,net_load,seq FROM measurements ORDER BY id DESC LIMIT 8;"
mosquitto_sub -h ::1 -t 'community/#' -v
```
</content>
