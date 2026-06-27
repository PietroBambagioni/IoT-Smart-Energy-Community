#!/usr/bin/env bash

set -uo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CONTIKI="${CONTIKI:-$HOME/contiki-ng}"
CLOUD_JAR="$REPO_ROOT/cloud/target/cloud-0.1.0.jar"
TUNSLIP="$CONTIKI/tools/serial-io/tunslip6"
PREFIX="${PREFIX:-fd11::1/64}"
PREFIX_ADDR="${PREFIX%%/*}"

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

cleanup_existing() {
  c_blue ">> pulizia: chiudo eventuali istanze precedenti"
  if pgrep -f "tunslip6" >/dev/null 2>&1; then
    sudo pkill -f "tunslip6" 2>/dev/null && echo "   tunslip6 precedente chiuso"
  fi
  if pgrep -f "mosquitto.*mosq-iot" >/dev/null 2>&1; then
    pkill -f "mosquitto.*mosq-iot" 2>/dev/null && echo "   mosquitto (demo) precedente chiuso"
  fi
  if pgrep -f "cloud-0.1.0.jar" >/dev/null 2>&1; then
    pkill -f "cloud-0.1.0.jar" 2>/dev/null && echo "   cloud precedente chiusa"
  fi
  rm -f "$PID_MOSQ" "$PID_TUN" "$PID_CLOUD"
  sleep 1
}

list_ports() { ls /dev/cu.usbmodem* 2>/dev/null | sort; }

c_blue ">> pre-flight"
command -v mosquitto >/dev/null 2>&1 || die "mosquitto non trovato (brew install mosquitto)"
command -v java      >/dev/null 2>&1 || die "java non trovato (serve JDK 17)"
pgrep -x mysqld >/dev/null 2>&1 || c_red "ATTENZIONE: mysqld non sembra in esecuzione — la cloud lo richiede (db 'comunita'). Avvialo prima del passo 3."

if [ ! -f "$CLOUD_JAR" ]; then
  c_blue ">> jar cloud assente -> mvn package"
  ( cd "$REPO_ROOT/cloud" && mvn -q package ) || die "build cloud fallita"
fi

if [ ! -x "$TUNSLIP" ]; then
  c_blue ">> tunslip6 assente -> build"
  make -C "$CONTIKI/tools/serial-io" tunslip6 >/dev/null || die "build tunslip6 fallita"
fi

if [ -z "${BR_PORT:-}" ]; then
  _ports=()
  while IFS= read -r p; do [ -n "$p" ] && _ports+=("$p"); done < <(list_ports)
  case "${#_ports[@]}" in
    0) die "nessun /dev/cu.usbmodem* trovato: collega il border router (gia' flashato) o passa BR_PORT=..." ;;
    1) BR_PORT="${_ports[0]}"; c_green "   border router rilevato su $BR_PORT" ;;
    *) c_red "   ${#_ports[@]} porte usbmodem presenti: ${_ports[*]}"
       die "non so quale sia il border router: passala a mano con BR_PORT=/dev/cu.usbmodemXXXX" ;;
  esac
fi
[ -e "$BR_PORT" ] || die "porta del BR non esistente: $BR_PORT"

c_blue ">> il tunnel richiede sudo: inserisci la password ora (resta in cache)"
sudo -v || die "sudo non concesso"

cleanup_existing

c_blue ">> [1/3] Mosquitto"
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

c_blue ">> [2/3] Tunnel (tunslip6 $PREFIX su $BR_PORT)"
sudo nohup "$TUNSLIP" -s "$BR_PORT" "$PREFIX" > "$LOG_TUN" 2>&1 &
sleep 1
TUN_PID="$(pgrep -f "tunslip6 -s $BR_PORT" | head -1)"
[ -n "$TUN_PID" ] && echo "$TUN_PID" > "$PID_TUN"
c_blue ">> attendo $PREFIX_ADDR sull'host..."
up=0
for _ in $(seq 1 30); do
  if ifconfig 2>/dev/null | grep -q "$PREFIX_ADDR"; then up=1; break; fi
  sleep 1
done
[ "$up" -eq 1 ] || { tail -n 20 "$LOG_TUN" >&2; die "$PREFIX_ADDR non comparso (collisione prefisso? BR non collegato/flashato? porta sbagliata? vedi $LOG_TUN)"; }
c_green "   tunnel su ($PREFIX_ADDR presente, log $LOG_TUN)"

c_blue ">> [3/3] Cloud App (bind CoAP su [$PREFIX_ADDR]:5683 — richiede il tunnel su)"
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

echo
c_green "============================================================"
c_green " Servizi host su (mosquitto + tunnel + cloud). I dongle NON"
c_green " sono stati toccati: se gia' flashati e accesi, agganciano"
c_green " RPL e ricompaiono in pochi secondi."
c_green "============================================================"
cat <<EOF

  Osserva la telemetria:   mosquitto_sub -h ::1 -t 'community/#' -v
  Log cloud (registry):    tail -f $LOG_CLOUD
  Log tunnel (rotte nodi): tail -f $LOG_TUN

  Spegni tutto:            scripts/demo_services.sh stop

EOF
