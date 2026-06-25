#!/usr/bin/env bash
#
# presentazione.sh — porta su lo stack host per la DEMO/PRESENTAZIONE, SENZA flashare
# i dongle e SENZA avviare la cloud in background (la vuoi in un terminale dedicato,
# cosi' vedi i log e ci scrivi i comandi della CLI).
#
# Sequenza:
#   1) pulizia + check che mosquitto / tunslip6 / cloud NON siano gia' su
#   2) Mosquitto (listener IPv6 esplicito)
#   3) tunnel tunslip6 -> crea fd11::1 sull'host (richiede il BR gia' flashato e collegato)
#   4) STAMPA il comando per avviare la Cloud App a mano (terminale dedicato) e
#      aspetta INVIO di conferma quando l'hai fatta partire
#   5) verifica che Docker sia avviato (lo apre se serve) e fa partire Grafana
#   6) stampa i comandi utili (telemetria MQTT, log cloud, CLI, URL Grafana)
#
# I dongle devono essere GIA' programmati e accesi (questo script NON flasha). Il
# border router deve essere gia' flashato e collegato via USB; la porta e' autodetect
# (unico /dev/cu.usbmodem*), altrimenti passala con BR_PORT=/dev/cu.usbmodemXXXX
#
# Mosquitto/tunnel/Grafana restano accesi dopo l'uscita (log/PID in /tmp/community-demo/).
# La cloud la fermi tu (Ctrl-C nel suo terminale). Per spegnere il resto:
#   scripts/presentazione.sh stop
#
# Uso:
#   scripts/presentazione.sh            # avvia mosquitto + tunnel + grafana (cloud a mano)
#   scripts/presentazione.sh stop       # ferma mosquitto + tunnel + grafana
#   BR_PORT=/dev/cu.usbmodem0010 scripts/presentazione.sh   # porta BR esplicita
#
# Override: CONTIKI=/path/to/contiki-ng (default ~/contiki-ng), PREFIX=fd00::1/64

set -uo pipefail

REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CONTIKI="${CONTIKI:-$HOME/contiki-ng}"
CLOUD_JAR="$REPO_ROOT/cloud/target/cloud-0.1.0.jar"
TUNSLIP="$CONTIKI/tools/serial-io/tunslip6"
GRAFANA_DIR="$REPO_ROOT/grafana"
# Prefisso del tunnel. Default fd11::/64 (molte LAN usano gia' fd00::/64 -> collisione).
# Deve combaciare col CLOUD_HOST con cui i dongle sono stati flashati.
PREFIX="${PREFIX:-fd11::1/64}"
PREFIX_ADDR="${PREFIX%%/*}"   # fd11::1 (senza /64)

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
  c_blue ">> stop: spengo tunnel, mosquitto, grafana (per pattern, anche istanze non tracciate)"
  # Robusto come cleanup_existing: uccido per pattern, non per PID file (che possono
  # mancare se i servizi sono stati avviati da una run precedente). tunslip6 gira
  # come root -> serve sudo, lo chiedo solo se c'e' davvero un tunnel da fermare.
  if pgrep -f "tunslip6 -s" >/dev/null 2>&1; then
    sudo -v && sudo pkill -f "tunslip6" && echo "   tunnel fermato" \
      || c_red "   tunnel: kill fallito (sudo negato?)"
  else
    echo "   tunnel: nessuno"
  fi
  if pgrep -f "mosquitto.*mosq-iot" >/dev/null 2>&1; then
    pkill -f "mosquitto.*mosq-iot" && echo "   mosquitto fermato"
  else
    echo "   mosquitto: nessuno"
  fi
  ( cd "$GRAFANA_DIR" && docker compose down >/dev/null 2>&1 ) && echo "   grafana fermata"
  rm -f "$PID_TUN" "$PID_MOSQ" "$PID_CLOUD"
  c_green ">> fatto. (la cloud, se accesa, fermala con Ctrl-C nel suo terminale)"
  exit 0
}
[ "${1:-up}" = "stop" ] && stop_all

list_ports() { ls /dev/cu.usbmodem* 2>/dev/null | sort; }

# Pulizia iniziale: chiude istanze precedenti che bloccherebbero il riavvio pulito.
cleanup_existing() {
  c_blue ">> pulizia: chiudo eventuali istanze precedenti"
  if pgrep -f "tunslip6" >/dev/null 2>&1; then
    sudo pkill -f "tunslip6" 2>/dev/null && echo "   tunslip6 precedente chiuso"
  fi
  if pgrep -f "mosquitto.*mosq-iot" >/dev/null 2>&1; then
    pkill -f "mosquitto.*mosq-iot" 2>/dev/null && echo "   mosquitto (demo) precedente chiuso"
  fi
  # Una cloud orfana tiene [fd11::1]:5683: il nuovo bind del tuo terminale fallirebbe.
  if pgrep -f "cloud-0.1.0.jar" >/dev/null 2>&1; then
    pkill -f "cloud-0.1.0.jar" 2>/dev/null && echo "   cloud precedente chiusa"
  fi
  rm -f "$PID_MOSQ" "$PID_TUN" "$PID_CLOUD"
  sleep 1
}

# ---------------------------------------------------------------------- pre-flight
c_blue ">> pre-flight"
command -v mosquitto >/dev/null 2>&1 || die "mosquitto non trovato (brew install mosquitto)"
command -v java      >/dev/null 2>&1 || die "java non trovato (serve JDK 17)"
command -v docker    >/dev/null 2>&1 || die "docker non trovato (serve Docker Desktop per Grafana)"
# MySQL: la cloud lo richiede (db 'comunita'). Se e' giu' provo ad avviarlo
# (brew services, poi mysql.server come fallback).
if ! pgrep -x mysqld >/dev/null 2>&1; then
  c_blue ">> MySQL non in esecuzione -> provo ad avviarlo"
  if command -v brew >/dev/null 2>&1 && brew services start mysql >/dev/null 2>&1; then
    :
  elif command -v mysql.server >/dev/null 2>&1; then
    mysql.server start >/dev/null 2>&1 || true
  fi
  for _ in $(seq 1 15); do
    pgrep -x mysqld >/dev/null 2>&1 && break
    sleep 1
  done
  pgrep -x mysqld >/dev/null 2>&1 \
    && c_green "   MySQL avviato" \
    || c_red "   ATTENZIONE: non sono riuscito ad avviare MySQL — avvialo a mano prima della cloud (db 'comunita')."
fi

# Cloud jar: builda se manca (cosi' il comando da incollare punta a un jar esistente).
if [ ! -f "$CLOUD_JAR" ]; then
  c_blue ">> jar cloud assente -> mvn package"
  ( cd "$REPO_ROOT/cloud" && mvn -q package ) || die "build cloud fallita"
fi

# tunslip6: builda se manca.
if [ ! -x "$TUNSLIP" ]; then
  c_blue ">> tunslip6 assente -> build"
  make -C "$CONTIKI/tools/serial-io" tunslip6 >/dev/null || die "build tunslip6 fallita"
fi

# Porta del border router: esplicita (BR_PORT) o autodetect.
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
c_blue ">> [1/4] Mosquitto"
printf 'listener 1883 ::\nallow_anonymous true\n' > "$MOSQ_CONF"
nohup mosquitto -v -c "$MOSQ_CONF" > "$LOG_MOSQ" 2>&1 &
echo $! > "$PID_MOSQ"
sleep 1
kill -0 "$(cat "$PID_MOSQ")" 2>/dev/null || die "mosquitto non parte (vedi $LOG_MOSQ)"
c_green "   acceso (pid $(cat "$PID_MOSQ"), log $LOG_MOSQ)"

# ------------------------------------------------------------------ 2) tunnel SLIP
c_blue ">> [2/4] Tunnel (tunslip6 $PREFIX su $BR_PORT)"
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

# -------------------------------------------------------------- 3) Cloud App a mano
c_blue ">> [3/4] Cloud App — AVVIALA TU in un terminale dedicato"
cat <<EOF

  Apri un NUOVO terminale ("terminale CLI") e incolla questo comando: la cloud
  gira in foreground (legge i comandi della CLI dallo stdin); i LOG rumorosi
  (stdout) vanno su file, mentre le RISPOSTE dei comandi CLI (stderr) restano in
  QUESTO terminale -> digiti e vedi la risposta qui, senza che la riga scorra:

      cd "$REPO_ROOT/cloud" && COAP_BIND_ADDRESS=$PREFIX_ADDR java -jar "$CLOUD_JAR" > "$LOG_CLOUD"

  (NB: solo '> $LOG_CLOUD', SENZA '2>&1' — lo stderr deve restare sul terminale.)

  Opzionale, in un TERZO terminale, per seguire i log di telemetria/cicli:

      tail -f "$LOG_CLOUD"

  (COAP_BIND_ADDRESS=$PREFIX_ADDR allinea il bind CoAP al prefisso del tunnel.)

EOF
read -r -p "   Premi INVIO quando la cloud e' partita (nel tail vedi 'CoAP server' / ingest MQTT)... " _

# -------------------------------------------------------------------- 4) Grafana
c_blue ">> [4/4] Grafana (Docker)"
if ! docker info >/dev/null 2>&1; then
  c_blue "   Docker non in esecuzione -> avvio Docker Desktop..."
  open -a Docker || die "non riesco ad aprire Docker Desktop (avvialo a mano e rilancia)"
  c_blue "   attendo che il daemon Docker sia pronto..."
  for _ in $(seq 1 60); do
    docker info >/dev/null 2>&1 && break
    sleep 2
  done
  docker info >/dev/null 2>&1 || die "Docker non pronto dopo l'attesa (avvialo a mano)"
fi
c_green "   Docker pronto"
( cd "$GRAFANA_DIR" && docker compose up -d ) || die "avvio Grafana fallito"
c_green "   Grafana su -> http://localhost:3000 (admin/admin)"

# -------------------------------------------------------------------- riepilogo
echo
c_green "============================================================"
c_green " Tutto pronto per la presentazione."
c_green "============================================================"
cat <<EOF

  I TERMINALI:
    1) questo               -> orchestrazione (puoi chiuderlo, i servizi restano su)
    2) "terminale CLI"      -> dove gira la cloud: SCRIVI QUI i comandi e VEDI QUI
                               le risposte (stderr); i log scorrono solo su file
    3) (opz.) "tail"        -> tail -f $LOG_CLOUD : telemetria, cicli, status

  TELEMETRIA MQTT (tutti i topic), in un altro terminale se vuoi:
      mosquitto_sub -h ::1 -t 'community/#' -v
  LOG CLOUD (telemetria, cicli, status):
      tail -f $LOG_CLOUD
  LOG TUNNEL (rotte dei nodi):
      tail -f $LOG_TUN

  CLI (scrivili nel "terminale CLI" — risposta nello stesso terminale, log su file):
      set-policy <fairness|soc|reciprocity>    cambia l'ordinamento del matching
      set-price <valore>                       pubblica community/price
      set-slot <ms>                            data rate dei nodi (2000=normale, 500=congestione)
      set-scenario <baseline|congestion|failure>  etichetta i campioni metrics
      set-adaptive <rate|coap|all> <on|off>    attiva/disattiva i meccanismi adattivi
      status                                   policy + scenario + adattivi + slot
      neighbors <id>                           neighbor table IPv6/RPL del nodo <id>

  GRAFANA:
      http://localhost:3000   (admin/admin)
      Ricorda: nel datasource MySQL imposta Session timezone = UTC (altrimenti "no data").

  SPEGNERE (tunnel + mosquitto + grafana):  scripts/presentazione.sh stop
  La cloud la fermi con Ctrl-C nel suo terminale.

EOF
