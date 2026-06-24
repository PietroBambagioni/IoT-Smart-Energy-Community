#!/usr/bin/env bash
#
# demo_up.sh — porta su l'intero stack hardware in un colpo solo (metodo lab Righetti):
#   1) Mosquitto (listener IPv6 esplicito)
#   2) flash del border router (dongle in DFU)
#   3) tunnel tunslip6 -> crea fd11::1 sull'host
#   4) Cloud App Java (dopo il tunnel: il suo server CoAP fa bind su [fd11::1]:5683)
#   5) flash dei prosumer (dongle in DFU) -> al boot agganciano RPL e si registrano
#
# Il RESET in bootloader e' FISICO: lo script si ferma e ti chiede di premere SW2 sui
# dongle giusti. Mosquitto/tunnel/cloud restano accesi in background dopo l'uscita
# (log in /tmp/community-demo/, PID salvati). Per spegnere tutto:  scripts/demo_up.sh stop
#
# Uso:
#   scripts/demo_up.sh            # avvia tutto
#   scripts/demo_up.sh stop       # ferma mosquitto + tunnel + cloud
#
# Override: CONTIKI=/path/to/contiki-ng (default ~/contiki-ng)

set -uo pipefail

TARGET=nrf52840
BOARD=dongle
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CONTIKI="${CONTIKI:-$HOME/contiki-ng}"
CLOUD_JAR="$REPO_ROOT/cloud/target/cloud-0.1.0.jar"
TUNSLIP="$CONTIKI/tools/serial-io/tunslip6"
# Prefisso del tunnel. Default fd11::/64 perche' molte LAN usano gia' fd00::/64
# (border router Thread/Matter) -> collisione, nodi irraggiungibili da host.
# demo_up.sh RIFLASHA i prosumer con CLOUD_HOST="$PREFIX_ADDR": firmware, tunnel e
# bind CoAP della cloud restano coerenti con questa sola variabile. Override a
# fd00::1/64 solo se sei certo che la LAN non usi fd00::/64.
PREFIX="${PREFIX:-fd11::1/64}"
PREFIX_ADDR="${PREFIX%%/*}"   # fd11::1 (senza /64), per il check di raggiungibilita'

RUN_DIR="/tmp/community-demo"
PID_MOSQ="$RUN_DIR/mosquitto.pid"
PID_TUN="$RUN_DIR/tunslip.pid"
PID_CLOUD="$RUN_DIR/cloud.pid"
LOG_MOSQ="$RUN_DIR/mosquitto.log"
LOG_TUN="$RUN_DIR/tunslip.log"
LOG_CLOUD="$RUN_DIR/cloud.log"
MOSQ_CONF="$RUN_DIR/mosq-iot.conf"
mkdir -p "$RUN_DIR"

c_blue()  { printf '\033[1;34m%s\033[0m\n' "$*"; }
c_green() { printf '\033[1;32m%s\033[0m\n' "$*"; }
c_red()   { printf '\033[1;31m%s\033[0m\n' "$*" >&2; }
die()     { c_red "ERRORE: $*"; exit 1; }

# ---------------------------------------------------------------------------- stop
stop_all() {
  c_blue ">> stop: spengo cloud, tunnel, mosquitto"
  [ -f "$PID_CLOUD" ] && kill "$(cat "$PID_CLOUD")" 2>/dev/null && echo "   cloud fermata"
  [ -f "$PID_TUN" ]   && sudo kill "$(cat "$PID_TUN")" 2>/dev/null && echo "   tunnel fermato"
  [ -f "$PID_MOSQ" ]  && kill "$(cat "$PID_MOSQ")" 2>/dev/null && echo "   mosquitto fermato"
  rm -f "$PID_CLOUD" "$PID_TUN" "$PID_MOSQ"
  c_green ">> tutto spento."
  exit 0
}
[ "${1:-up}" = "stop" ] && stop_all

# Pulizia iniziale: chiude istanze precedenti che bloccherebbero il riavvio pulito
# (tunslip6 tiene la seriale del BR occupata; mosquitto occupa la 1883; una cloud
# vecchia tiene [fd00::1]:5683 -> il nuovo bind fallirebbe). Richiede sudo (tunslip6 e' root).
cleanup_existing() {
  c_blue ">> pulizia: chiudo eventuali istanze precedenti"
  if pgrep -f "tunslip6" >/dev/null 2>&1; then
    sudo pkill -f "tunslip6" 2>/dev/null && echo "   tunslip6 precedente chiuso"
  fi
  if pgrep -f "mosquitto.*mosq-iot" >/dev/null 2>&1; then
    pkill -f "mosquitto.*mosq-iot" 2>/dev/null && echo "   mosquitto (demo) precedente chiuso"
  fi
  # Chiude QUALSIASI istanza orfana della cloud (anche non tracciata nel PID file):
  # una vecchia tiene [fd00::1]:5683 e il nuovo bind CoAP fallirebbe.
  if pgrep -f "cloud-0.1.0.jar" >/dev/null 2>&1; then
    pkill -f "cloud-0.1.0.jar" 2>/dev/null && echo "   cloud precedente chiusa"
  fi
  rm -f "$PID_MOSQ" "$PID_TUN" "$PID_CLOUD"
  sleep 1
}

# ---------------------------------------------------------------------- pre-flight
c_blue ">> pre-flight"
command -v nrfutil   >/dev/null 2>&1 || die "nrfutil non trovato (brew install --cask nrfutil; nrfutil install nrf5sdk-tools)"
command -v mosquitto >/dev/null 2>&1 || die "mosquitto non trovato (brew install mosquitto)"
command -v java      >/dev/null 2>&1 || die "java non trovato (serve JDK 17)"
[ -d "$CONTIKI/examples/rpl-border-router" ] || die "Contiki-NG non in $CONTIKI (override con CONTIKI=...)"
# MySQL non e' bloccante qui (lo verifica la cloud al passo 4), ma avvisa se spento.
pgrep -x mysqld >/dev/null 2>&1 || c_red "ATTENZIONE: mysqld non sembra in esecuzione — la cloud lo richiede (db 'comunita'). Avvialo prima del passo 4."

# Cloud jar: builda se manca.
if [ ! -f "$CLOUD_JAR" ]; then
  c_blue ">> jar cloud assente -> mvn package"
  ( cd "$REPO_ROOT/cloud" && mvn -q package ) || die "build cloud fallita"
fi

# tunslip6: builda se manca (lo stesso binario che usa connect-router).
if [ ! -x "$TUNSLIP" ]; then
  c_blue ">> tunslip6 assente -> build"
  make -C "$CONTIKI/tools/serial-io" tunslip6 >/dev/null || die "build tunslip6 fallita"
fi

# Credenziali sudo in anticipo (il tunnel gira come root).
c_blue ">> il tunnel richiede sudo: inserisci la password ora (resta in cache)"
sudo -v || die "sudo non concesso"

cleanup_existing

list_ports() { ls /dev/cu.usbmodem* 2>/dev/null | sort; }
pause()      { read -r -p "   $1 " _; }
BR_DIR="$CONTIKI/examples/rpl-border-router"

# Serial USB dei dongle in "Open DFU Bootloader" (stessa logica di flash_dongles.sh).
dfu_serials() {
  ioreg -p IOUSB -l -w0 2>/dev/null | awk '
    /"USB Product Name" = "Open DFU Bootloader"/ { want=1; next }
    want && /"USB Serial Number"/                { print; want=0 }' \
  | sed -E 's/.*= "([^"]+)".*/\1/'
}

# /dev/cu.usbmodem per un dato serial di bootloader.
port_for_serial() {
  local p
  for p in /dev/cu.usbmodem"$1"*; do
    [ -e "$p" ] && { echo "$p"; return 0; }
  done
  return 1
}

# ----------------------------------------------------------------- 1) Mosquitto
c_blue ">> [1/5] Mosquitto"
if pgrep -f "mosquitto.*mosq-iot" >/dev/null 2>&1; then
  c_green "   gia' in esecuzione, salto"
else
  printf 'listener 1883 ::\nallow_anonymous true\n' > "$MOSQ_CONF"
  nohup mosquitto -v -c "$MOSQ_CONF" > "$LOG_MOSQ" 2>&1 &
  echo $! > "$PID_MOSQ"
  sleep 1
  kill -0 "$(cat "$PID_MOSQ")" 2>/dev/null || die "mosquitto non parte (vedi $LOG_MOSQ)"
  c_green "   acceso (pid $(cat "$PID_MOSQ"), log $LOG_MOSQ)"
fi

# ------------------------------------------------------------- 2) flash border router
c_blue ">> [2/5] Border router"
if [ -n "${BR_PORT:-}" ]; then
  # Override: il BR e' gia' flashato (es. ripresa dopo un errore a valle). Salto il flash.
  c_green "   BR_PORT fornito a mano ($BR_PORT): salto il flash del border router"
else
  echo "   Metti in DFU il dongle del border router: premi RESET (SW2), LED rosso pulsa."
  pause "Pronto? Invio per flashare il border router..."

  # Rileva i dongle in DFU e scegline UNO SOLO per il border router (se ce ne sono
  # piu' di uno, gli altri restano in DFU per il passo prosumer).
  BR_SERIALS=()
  while IFS= read -r s; do [ -n "$s" ] && BR_SERIALS+=("$s"); done < <(dfu_serials)
  [ "${#BR_SERIALS[@]}" -ge 1 ] || die "nessun dongle in DFU: premi RESET (SW2) sul border router e rilancia"
  if [ "${#BR_SERIALS[@]}" -gt 1 ]; then
    c_red "   ${#BR_SERIALS[@]} dongle in DFU: ne uso UNO solo come border router (${BR_SERIALS[0]}), gli altri restano per i prosumer."
  fi
  BR_DFU_SERIAL="${BR_SERIALS[0]}"
  BR_DFU_PORT="$(port_for_serial "$BR_DFU_SERIAL")" || die "serial DFU $BR_DFU_SERIAL senza /dev/cu.usbmodem corrispondente"
  c_green "   border router scelto: serial DFU $BR_DFU_SERIAL  (porta $BR_DFU_PORT)"

  ports_before="$(list_ports)"
  echo ">> build border-router ($TARGET/$BOARD)"
  make -C "$BR_DIR" TARGET=$TARGET BOARD=$BOARD border-router LDFLAGS_WERROR= || die "build border router fallita"
  echo ">> flash border-router su $BR_DFU_PORT"
  make -C "$BR_DIR" TARGET=$TARGET BOARD=$BOARD border-router.dfu-upload PORT="$BR_DFU_PORT" LDFLAGS_WERROR= \
    || die "flash border router fallito (dongle ancora in DFU? ripremi RESET)"

  # Il BR si ri-enumera in app mode. Sul nRF52840 dongle la porta torna con lo STESSO
  # nome ($BR_DFU_PORT): aspetto che riappaia. Fallback: una porta nuova dal diff
  # (per setup dove il nome cambia tra DFU e app mode).
  c_blue ">> attendo che il border router torni su (ri-enumerazione USB)..."
  BR_PORT=""
  for _ in $(seq 1 30); do
    sleep 1
    [ -e "$BR_DFU_PORT" ] && { BR_PORT="$BR_DFU_PORT"; break; }
    new="$(comm -13 <(echo "$ports_before") <(list_ports) 2>/dev/null)"
    [ -n "$new" ] && { BR_PORT="$(echo "$new" | head -1)"; break; }
  done
fi
[ -n "${BR_PORT:-}" ] && [ -e "$BR_PORT" ] \
  || die "porta del BR non rilevata: ripeti con BR_PORT=/dev/cu.usbmodemXXXX scripts/demo_up.sh (il BR e' gia' flashato)"
c_green "   border router su $BR_PORT"

# ------------------------------------------------------------------ 3) tunnel SLIP
c_blue ">> [3/5] Tunnel (tunslip6 $PREFIX su $BR_PORT)"
sudo nohup "$TUNSLIP" -s "$BR_PORT" "$PREFIX" > "$LOG_TUN" 2>&1 &
# nohup gira sotto sudo: prendo il PID del processo tunslip reale.
sleep 1
TUN_PID="$(pgrep -f "tunslip6 -s $BR_PORT" | head -1)"
[ -n "$TUN_PID" ] && echo "$TUN_PID" > "$PID_TUN"
c_blue ">> attendo $PREFIX_ADDR sull'host..."
up=0
for _ in $(seq 1 30); do
  if ifconfig 2>/dev/null | grep -q "$PREFIX_ADDR"; then up=1; break; fi
  sleep 1
done
[ "$up" -eq 1 ] || { tail -n 20 "$LOG_TUN" >&2; die "$PREFIX_ADDR non comparso (collisione prefisso? BR non avviato? vedi $LOG_TUN)"; }
c_green "   tunnel su ($PREFIX_ADDR presente, log $LOG_TUN)"

# -------------------------------------------------------------------- 4) Cloud App
c_blue ">> [4/5] Cloud App (bind CoAP su [$PREFIX_ADDR]:5683 — richiede il tunnel su)"
# Il bind CoAP segue il prefisso del tunnel: con PREFIX=fd11::1/64 l'host non ha
# fd00::1 e il bind di default fallirebbe. COAP_BIND_ADDRESS sovrascrive config.yaml.
( cd "$REPO_ROOT/cloud" && COAP_BIND_ADDRESS="$PREFIX_ADDR" nohup java -jar "$CLOUD_JAR" > "$LOG_CLOUD" 2>&1 & echo $! > "$PID_CLOUD" )
c_blue ">> verifico l'avvio della cloud..."
ok=0
for _ in $(seq 1 15); do
  sleep 1
  kill -0 "$(cat "$PID_CLOUD")" 2>/dev/null || break
  if grep -q "None of the server endpoints" "$LOG_CLOUD" 2>/dev/null; then break; fi
  ok=1
done
if [ "$ok" -ne 1 ] || ! kill -0 "$(cat "$PID_CLOUD")" 2>/dev/null; then
  tail -n 20 "$LOG_CLOUD" >&2
  die "la cloud non e' partita (bind CoAP fallito? MySQL spento? vedi $LOG_CLOUD)"
fi
c_green "   cloud accesa (pid $(cat "$PID_CLOUD"), log $LOG_CLOUD)"

# ------------------------------------------------------------- 5) flash prosumer
c_blue ">> [5/5] Prosumer"
echo "   Metti in DFU TUTTI i prosumer: premi RESET (SW2) su ciascuno (LED rosso pulsa)."
pause "Pronti? Invio per flashare i prosumer..."
# Il firmware deve puntare cloud/broker al prefisso del tunnel (CLOUD_HOST=PREFIX_ADDR);
# altrimenti i nodi cercano fd00::1 e non si registrano. distclean: make traccia i
# timestamp, non i CFLAGS -> senza, un cambio di prefisso non ricompilerebbe prosumer.c.
make -C "$REPO_ROOT/firmware/prosumer" TARGET=$TARGET BOARD=$BOARD distclean >/dev/null 2>&1
CLOUD_HOST="$PREFIX_ADDR" "$REPO_ROOT/scripts/flash_dongles.sh" prosumer || die "flash prosumer fallito (dongle in DFU? RESET premuto?)"

# -------------------------------------------------------------------- riepilogo
echo
c_green "============================================================"
c_green " Stack su. I prosumer al boot agganciano RPL (30-60 s) e si"
c_green " registrano alla cloud, poi pubblicano la telemetria."
c_green "============================================================"
cat <<EOF

  Osserva la telemetria:   mosquitto_sub -h ::1 -t 'community/#' -v
  Log cloud (registry):    tail -f $LOG_CLOUD
  Log tunnel (rotte nodi): tail -f $LOG_TUN
  Seriale di un prosumer:  make -C firmware/prosumer login TARGET=$TARGET BOARD=$BOARD PORT=/dev/cu.usbmodemXXXX

  Spegni tutto:            scripts/demo_up.sh stop

EOF
