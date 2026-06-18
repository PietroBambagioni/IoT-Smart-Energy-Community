# Scenario M1 — 2 nodi prosumer + border router (Fase 1.5)

Runbook per la **Fase 1.5** del piano: far girare in Cooja **2 nodi `prosumer`** (Fase 1.3/1.4)
+ **1 border router**, salvare la simulazione `.csc`, e verificare che i due nodi pubblichino
la telemetria MQTT sull'host. Chiude anche la validazione mancante della **Fase 1.4**.

Procedura allineata al lab dei prof **Righetti — Lab 6 (IPv6 Border Router)**.

## Prerequisiti
- Contiki-NG + Cooja installati e funzionanti.
- Mosquitto installato.
- `firmware/prosumer/node_data.h` presente (è committato; in alternativa `python data/prepare.py`).
- Border router = esempio **stock** `contiki-ng/examples/rpl-border-router` (vedi `firmware/border-router/README.md`).

> Indirizzi (come da Lab 6): `tunslip6` crea `tun0` con **`fd00::1`** (prefisso `fd00::/64`);
> il border router è raggiungibile a **`fd00::201:1:1:1`**.

## 1) Broker Mosquitto sul lato `tun`
I nodi pubblicano su `[fd00::1]:1883` (vedi `prosumer.c`), quindi Mosquitto deve ascoltare su quella
interfaccia. Da questa cartella:
```bash
mosquitto -c experiments/scenario_M1/mosquitto.conf -v
```
(Si può avviare prima o dopo Cooja, basta che sia attivo quando i nodi raggiungono lo stato CONNECTED.)

## 2) Costruire la simulazione in Cooja
1. Avvia Cooja: `cd contiki-ng/tools/cooja && ./gradlew run`.
2. `File → New simulation` (nome es. *M1 two nodes*). Radio medium: **UDGM** (default).
3. **Border router (sarà il nodo ID 1):** `Motes → Add motes → Create new mote type → Cooja mote`
   → *Browse* su `contiki-ng/examples/rpl-border-router/border-router.c` → *Compile* → *Create*
   → aggiungi **1** mote. Posizionalo.
4. **Nodi prosumer:** `Create new mote type → Cooja mote` → *Browse* su
   `firmware/prosumer/prosumer.c` (di questo repo) → *Compile* (usa il `Makefile` con il modulo `mqtt`)
   → *Create* → aggiungi **2** mote. Saranno **ID 2 e 3**; mettili nel raggio radio del border router.
5. **Socket sul border router:** `Tools → Serial Socket (SERVER)` → seleziona il mote *Contiki 1*
   (il BR). Listen port **60001** (default) → **Start**.
6. (Opzionale) apri l'output seriale dei nodi (`Mote output` / click destro → *Show serial port*).
7. **Salva la simulazione:** `File → Save simulation as…` →
   `experiments/scenario_M1/two_nodes_M1.csc`  ← *questo è il `.csc` richiesto dalla 1.5*.
8. Avvia la simulazione (**Start/Pause**).

> Nota mappatura: `prosumer.c` sceglie i dati con `idx = (node_id-1) % N_NODES` e pubblica come
> `node = idx+1`. Con BR=ID1 e prosumer=ID2/ID3, i due nodi pubblicano su `community/2/telemetry`
> e `community/3/telemetry`. È corretto: servono solo 2 nodi distinti.

## 3) Collegare la WSN all'host (border router)
In un **altro terminale** (da Lab 6):
```bash
cd contiki-ng/examples/rpl-border-router
make TARGET=cooja connect-router-cooja
```
Avvia `tunslip6` verso il Serial Socket (127.0.0.1:60001) e crea `tun0` = `fd00::1`.
Attendi le righe: `Server IPv6 addresses: fd00::201:1:1:1`.

## 4) Sanity check di rete (Lab 6)
```bash
ping6 fd00::201:1:1:1            # border router → deve rispondere
```
Browser: `http://[fd00::201:1:1:1]/` → mostra *Neighbors* e *Routing links* (i 2 nodi prosumer).

## 5) Verifica telemetria MQTT (valida anche la Fase 1.4)
```bash
mosquitto_sub -h fd00::1 -t 'community/+/telemetry' -v
```
Devi vedere i messaggi JSON dei due nodi, es.:
```
community/2/telemetry {"node":2,"ts":...,"gen":..,"cons":..,"net":..,"soc":0.500,"cls":"..","seq":N}
community/3/telemetry {"node":3,"ts":...,...}
```

## Criterio "Done" (1.5)
`.csc` salvato in `experiments/scenario_M1/` con **2 nodi prosumer + border router**, e i **due nodi
pubblicano insieme** la telemetria (visibile con `mosquitto_sub`).

## Problemi comuni
- **Nessun messaggio MQTT:** Mosquitto deve ascoltare su `fd00::1` (lato tun), non solo su localhost
  (vedi `mosquitto.conf`); e i nodi si connettono solo dopo aver ricevuto il prefisso dal BR
  (`connect-router-cooja` deve essere attivo e aver stampato l'indirizzo del BR).
- **Ordine di avvio:** sim Cooja avviata → Serial Socket *Start* → `connect-router-cooja` →
  attendi prefisso → i nodi ottengono l'indirizzo globale → MQTT si connette.
- **`ping6` non risponde:** controlla che il Serial Socket sia sul mote ID 1 e che `tun0` sia su.
