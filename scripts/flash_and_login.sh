#!/usr/bin/env bash
#
# flash_and_login.sh — flasha TUTTI i dongle in DFU (via flash_dongles.sh) e poi apre
# il monitor seriale (`make login`) su ciascun dongle appena programmato, una finestra
# Terminal.app per dongle (macOS).
#
# IMPORTANTE (interop radio): border router e prosumer devono stare sulla STESSA
# piattaforma, qui `TARGET=nrf52840 BOARD=dongle` (metodo lab Righetti). Se mischi
# `nrf` e `nrf52840` i nodi NON si vedono in radio e RPL non si forma.
#
# Uso:
#   scripts/flash_and_login.sh                 # ruolo = prosumer (default)
#   scripts/flash_and_login.sh prosumer
#   scripts/flash_and_login.sh border-router
#   scripts/flash_and_login.sh prosumer --here # login al 1° dongle nel terminale corrente
#   scripts/flash_and_login.sh --no-login      # solo flash, niente monitor
#
# Prerequisito: dongle in bootloader DFU (RESET, LED rosso che pulsa) PRIMA di lanciare.

set -euo pipefail

TARGET=nrf52840
BOARD=dongle
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PROSUMER_DIR="$REPO_ROOT/firmware/prosumer"

ROLE="prosumer"
HERE=0
DO_LOGIN=1
PASS=()
for arg in "$@"; do
  case "$arg" in
    prosumer|border-router|br) ROLE="$arg"; [ "$arg" = "br" ] && ROLE="border-router"; PASS+=("$ROLE") ;;
    --here) HERE=1 ;;
    --no-login) DO_LOGIN=0 ;;
    --no-build) PASS+=("--no-build") ;;
    *) echo "arg sconosciuto: $arg" >&2; exit 2 ;;
  esac
done

# 1) Flash di tutti i dongle in DFU (riusa lo script gia' testato).
"$REPO_ROOT/scripts/flash_dongles.sh" "${PASS[@]:-$ROLE}"

[ "$DO_LOGIN" -eq 0 ] && exit 0

# 2) Attendi la ri-enumerazione (da bootloader -> app) dopo il flash.
echo ">> attendo la ri-enumerazione dei dongle (8s)..."
sleep 8

# Porte dei dongle con firmware applicativo della nostra piattaforma (nrf52840):
# product USB = "nRF52 USB CDC on Contiki-NG".
app_ports() {
  local serials s p
  # match lasco su "nRF52 USB CDC" (ioreg puo' mostrare Contiki-NG o Contiki_NG).
  serials="$(ioreg -p IOUSB -l -w0 2>/dev/null | awk '
    /"USB Product Name" = ".*nRF52 USB CDC/ {want=1; next}
    want && /"USB Serial Number"/ {print; want=0}' \
    | sed -E 's/.*= "([^"]+)".*/\1/')"
  for s in $serials; do
    for p in /dev/cu.usbmodem${s}*; do
      [ -e "$p" ] && echo "$p"
    done
  done
}

PORTS=()
while IFS= read -r p; do [ -n "$p" ] && PORTS+=("$p"); done < <(app_ports)

if [ "${#PORTS[@]}" -eq 0 ]; then
  echo "!! nessun dongle in modalita' app trovato per il login (riprova fra qualche secondo)."
  exit 0
fi

echo ">> login su ${#PORTS[@]} dongle"

# 3a) --here: monitor del 1° dongle nel terminale corrente (bloccante).
if [ "$HERE" -eq 1 ]; then
  echo ">> make login su ${PORTS[0]} (Ctrl-C per uscire)"
  exec make -C "$PROSUMER_DIR" login TARGET=$TARGET BOARD=$BOARD PORT="${PORTS[0]}"
fi

# 3b) default: una finestra Terminal.app per dongle (macOS).
for p in "${PORTS[@]}"; do
  CMD="cd '$PROSUMER_DIR' && make login TARGET=$TARGET BOARD=$BOARD PORT='$p'"
  if command -v osascript >/dev/null 2>&1; then
    osascript -e "tell application \"Terminal\" to do script \"$CMD\"" >/dev/null \
      && echo "   aperto login -> $p" \
      || { echo "   (osascript fallito) lancia a mano: $CMD"; }
  else
    echo "   lancia a mano: $CMD"
  fi
done
echo ">> fatto. Una finestra Terminal per dongle con il monitor seriale."
