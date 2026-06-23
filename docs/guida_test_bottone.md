# Guida test — Bottone (override / islanding)

Requisito di bando: **"Bottone *e* LED sui sensori"**. Questa guida verifica il
bottone del nodo prosumer, implementato sullo stile del **Lab 2 Righetti**
(esempio `button_hal`).

## Cosa fa il bottone

Il **tasto utente** del nodo è l'**override manuale (islanding)**. Ogni
**rilascio** del tasto commuta lo stato:

| Stato | Sorgente | LED | Effetti |
|-------|----------|-----|---------|
| Override **ON** (1ª pressione) | `battery` | **giallo** | nodo isolato: il `PUT /source` della cloud è rifiutato (**5.03**); negoziazione P2P sospesa |
| Override **OFF** (2ª pressione) | `grid` | **rosso** | torna al controllo cloud; i comandi `/source` sono di nuovo accettati |

Implementazione: process dedicato `button_process` in `firmware/prosumer/prosumer.c`
(eventi `button_hal_press_event` / `release_event` / `periodic_event`,
`btn->unique_id == BUTTON_HAL_ID_USER_BUTTON`), flag `g_override`,
`toggle_override()`. Il rifiuto cloud è in `resources/res-source.c`
(`prosumer_override_active()`).

## Build

Nessuna modifica a `Makefile`/`project-conf.h`: `button-hal` è nel core di
Contiki-NG ed è abilitato di default su `cooja` e `nrf52840/dongle`.

```bash
cd firmware/prosumer
make TARGET=cooja                              # simulazione
# oppure hardware:
make TARGET=nrf BOARD=nrf52840/dongle prosumer
```

## Test in Cooja

1. Avvia la simulazione (1 nodo prosumer + border router) come da
   `docs/guida_test_1.4_mqtt.md` / `community-2nodes.csc`. Apri la **Mote output**
   (log seriale). Al boot deve comparire:
   ```
   BUTTON: process attivo (tasto utente = override/islanding)
   ```
2. **Premere il bottone**: nella *Network view* di Cooja, **tasto destro sul
   mote → "Click button"** (genera press + release del `ContikiButton`).
3. Nel log seriale appaiono (1ª pressione):
   ```
   BUTTON: press (Button)
   BUTTON: release (Button), durata 0 s
   BUTTON: override ON -> islanding (battery); comandi cloud ignorati
   ```
   e il **LED del mote diventa giallo** (riquadro LED nella Network view).
4. **Verifica il rifiuto del comando cloud** mentre l'override è ON, da host con
   libcoap (URL tra apici, `-L 17` — vedi `docs/guida_test_2.7_observe.md`):
   ```bash
   coap-client -m put -L 17 -e 'source=grid' 'coap://[<indirizzo-nodo>]/source'
   ```
   Risposta attesa: **`5.03 (Service Unavailable)`**; il LED resta giallo.
5. **Seconda pressione** (Click button di nuovo):
   ```
   BUTTON: override OFF -> torno al controllo cloud (grid)
   ```
   LED → rosso. Ora lo stesso `PUT /source` risponde **`2.04 (Changed)`** e
   cambia il LED secondo la sorgente.

## Test sui dongle nRF52840

Identico a sopra, ma il bottone è il **tasto utente fisico (SW1)** del dongle
(distinto dal tasto RESET usato per il bootloader DFU). Premere SW1 → release →
toggle override; il **LED RGB** del dongle segue la sorgente (giallo/rosso).
Il log seriale si legge sulla porta USB via `tunslip6` (vedi
`docs/guida_test_hardware_dongle.md`).

## Note

- Gli eventi `button_hal_*` sono consegnati a **tutti** i process, ma
  `prosumer_process` / `negotiate_process` / `register_process` filtrano su
  `TIMER`/`POLL` e li ignorano: nessuna interferenza con la macchina a stati MQTT.
- La pressione **prolungata** genera `button_hal_periodic_event` (loggato): è un
  gancio già pronto se in futuro si vuole distinguere short/long press.
