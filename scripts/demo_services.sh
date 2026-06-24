#!/usr/bin/env bash
#
# demo_services.sh — porta su SOLO i servizi host, SENZA flashare i dongle:
#   1) Mosquitto (listener IPv6 esplicito)
#   2) tunnel tunslip6 -> crea fd11::1 sull'host (richiede il BR gia' flashato e collegato)
#   3) Cloud App Java (dopo il tunnel: il suo server CoAP fa bind su [fd11::1]:5683)
#
# Variante di demo_up.sh che salta i due passi di flash (border router + prosumer):
# usala quando i dongle sono GIA' programmati e vuoi solo riavviare lo stack host
# (es. dopo un reboot del Mac, o per ripartire senza riflashare nulla).
#
# Il border router deve essere gia' flashato e collegato via USB. La porta viene
# rilevata automaticamente (unico /dev/cu.usbmodem* in app mode); se ce ne sono
# piu' di uno o l'autodetect fallisce, passala a mano:  BR_PORT=/dev/cu.usbmodemXXXX
#
# Mosquitto/tunnel/cloud restano accesi in background dopo l'uscita (log in
# /tmp/community-demo/, PID salvati). Per spegnere tutto:  scripts/demo_services.sh stop
#
# Uso:
#   scripts/demo_services.sh            # avvia mosquitto + tunnel + cloud
#   scripts/demo_services.sh stop       # ferma mosquitto + tunnel + cloud
#   BR_PORT=/dev/cu.usbmodem0010 scripts/demo_services.sh   # porta BR esplicita
#
# Override: CONTIKI=/path/to/contiki-ng (default ~/contiki-ng)

set -uo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CONTIKI="${CONTIKI:-$HOME/contiki-ng}"
CLOUD_JAR="$REPO_ROOT/cloud/target/cloud-0.1.0.jar"
TUNSLIP="$CONTIKI/tools/serial-io/tunslip6"
# Prefisso del tunnel. Default fd11::/64 (come demo_up.sh: molte LAN usano gia'
# fd00::/64 -> collisione). NB: demo_services.sh NON riflasha i prosumer, quindi
# PREFIX deve combaciare col CLOUD_HOST con cui i dongle sono stati flashati (cioe'
# lo STESSO PREFIX usato in demo_up.sh). Override a fd00::1/64 di conseguenza.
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

list_ports() { ls /dev/cu.usbmodem* 2>/dev/null | sort; }

# ---------------------------------------------------------------------- pre-flight
c_blue ">> pre-flight"
command -v mosquitto >/dev/null 2>&1 || die "mosquitto non trovato (brew install mosquitto)"
command -v java      >/dev/null 2>&1 || die "java non trovato (serve JDK 17)"
# MySQL non e' bloccante qui (lo verifica la cloud al passo 3), ma avvisa se spento.
pgrep -x mysqld >/dev/null 2>&1 || c_red "ATTENZIONE: mysqld non sembra in esecuzione — la cloud lo richiede (db 'comunita'). Avvialo prima del passo 3."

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

# Porta del border router: esplicita (BR_PORT) o autodetect (unico usbmodem in app mode).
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

# Credenziali sudo in anticipo (il tunnel gira come root).
c_blue ">> il tunnel richiede sudo: inserisci la password ora (resta in cache)"
sudo -v || die "sudo non concesso"

cleanup_existing

# ----------------------------------------------------------------- 1) Mosquitto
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

# ------------------------------------------------------------------ 2) tunnel SLIP
c_blue ">> [2/3] Tunnel (tunslip6 $PREFIX su $BR_PORT)"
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
[ "$up" -eq 1 ] || { tail -n 20 "$LOG_TUN" >&2; die "$PREFIX_ADDR non comparso (collisione prefisso? BR non collegato/flashato? porta sbagliata? vedi $LOG_TUN)"; }
c_green "   tunnel su ($PREFIX_ADDR presente, log $LOG_TUN)"

# -------------------------------------------------------------------- 3) Cloud App
c_blue ">> [3/3] Cloud App (bind CoAP su [$PREFIX_ADDR]:5683 — richiede il tunnel su)"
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

# -------------------------------------------------------------------- riepilogo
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
