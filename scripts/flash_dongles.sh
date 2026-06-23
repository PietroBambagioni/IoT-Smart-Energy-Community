#!/usr/bin/env bash
#
# flash_dongles.sh — flasha in un colpo solo TUTTI i dongle nRF52840 attualmente
# in modalita' bootloader DFU. Metodo lab Righetti: TARGET=nrf52840 BOARD=dongle,
# flashing via `nrfutil` (`make <prog>.dfu-upload`).
#
# Un dongle e' flashabile SOLO se in bootloader DFU (LED rosso che pulsa): premi il
# tasto RESET (SW2) su tutti i dongle del ruolo voluto PRIMA di lanciare lo script.
# Lo script rileva i dongle in "Open DFU Bootloader" e li flasha tutti con lo stesso
# firmware. E' ri-eseguibile: se qualche dongle e' uscito dal bootloader (timeout),
# ripremi RESET su quelli e rilancia — flashera' solo quelli tornati in DFU.
#
# Uso:
#   scripts/flash_dongles.sh                 # ruolo = prosumer (default)
#   scripts/flash_dongles.sh prosumer        # idem
#   scripts/flash_dongles.sh border-router   # flasha i DFU come border router
#   scripts/flash_dongles.sh --no-build ...  # salta la compilazione
#
# Tipico:
#   1) metti in DFU il dongle BR  -> scripts/flash_dongles.sh border-router
#   2) metti in DFU i 5 prosumer  -> scripts/flash_dongles.sh prosumer
#
# Override: CONTIKI=/path/to/contiki-ng (default ~/contiki-ng)

set -euo pipefail

TARGET=nrf52840
BOARD=dongle
REPO_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
PROSUMER_DIR="$REPO_ROOT/firmware/prosumer"
CONTIKI="${CONTIKI:-$HOME/contiki-ng}"
BR_DIR="$CONTIKI/examples/rpl-border-router"

ROLE="prosumer"
BUILD=1
for arg in "$@"; do
  case "$arg" in
    prosumer|border-router) ROLE="$arg" ;;
    br) ROLE="border-router" ;;
    --no-build) BUILD=0 ;;
    -h|--help) sed -n '2,30p' "$0"; exit 0 ;;
    *) echo "arg sconosciuto: $arg (usa: prosumer | border-router | --no-build)" >&2; exit 2 ;;
  esac
done

command -v nrfutil >/dev/null 2>&1 || { echo "ERRORE: nrfutil non trovato (brew install --cask nrfutil; nrfutil install nrf5sdk-tools)"; exit 1; }

# Elenca i serial USB dei dongle in "Open DFU Bootloader" (ordine = file order ioreg).
dfu_serials() {
  ioreg -p IOUSB -l -w0 2>/dev/null | awk '
    /"USB Product Name" = "Open DFU Bootloader"/ { want=1; next }
    want && /"USB Serial Number"/                { print; want=0 }' \
  | sed -E 's/.*= "([^"]+)".*/\1/'
}

# /dev/cu.usbmodem per un dato serial di bootloader (la porta = cu.usbmodem<serial>+iface).
port_for_serial() {
  local s="$1" p
  for p in /dev/cu.usbmodem${s}*; do
    [ -e "$p" ] && { echo "$p"; return 0; }
  done
  return 1
}

# 1) Build del firmware del ruolo scelto (una volta; make e' no-op se gia' aggiornato).
if [ "$BUILD" -eq 1 ]; then
  if [ "$ROLE" = "prosumer" ]; then
    echo ">> build prosumer ($TARGET/$BOARD)"
    make -C "$PROSUMER_DIR" TARGET=$TARGET BOARD=$BOARD prosumer
  else
    echo ">> build border-router ($TARGET/$BOARD)"
    make -C "$BR_DIR" TARGET=$TARGET BOARD=$BOARD border-router LDFLAGS_WERROR=
  fi
fi

# 2) Raccogli i dongle in DFU.
SERIALS=()
while IFS= read -r s; do
  [ -n "$s" ] && SERIALS+=("$s")
done < <(dfu_serials)

if [ "${#SERIALS[@]}" -eq 0 ]; then
  cat >&2 <<'EOF'
Nessun dongle in bootloader DFU.
Premi il tasto RESET (SW2) sui dongle da flashare (LED rosso che pulsa) e rilancia.
Verifica con: ioreg -p IOUSB -l -w0 | grep -iE '"USB Product Name"|"USB Serial Number"'
(cerca "Open DFU Bootloader")
EOF
  exit 1
fi

echo ">> ${#SERIALS[@]} dongle in DFU -> flash come '$ROLE'"

# 3) Flasha ciascun dongle in DFU.
OK=0; FAIL=0; FAILED_PORTS=""
for s in "${SERIALS[@]}"; do
  if ! PORT="$(port_for_serial "$s")"; then
    echo "!! serial $s in DFU ma nessuna /dev/cu.usbmodem corrispondente (skip)"; FAIL=$((FAIL+1)); continue
  fi
  echo ">> flash $ROLE su $PORT (serial DFU $s)"
  if [ "$ROLE" = "prosumer" ]; then
    if make -C "$PROSUMER_DIR" TARGET=$TARGET BOARD=$BOARD prosumer.dfu-upload PORT="$PORT"; then
      OK=$((OK+1))
    else
      FAIL=$((FAIL+1)); FAILED_PORTS="$FAILED_PORTS $PORT"
    fi
  else
    if make -C "$BR_DIR" TARGET=$TARGET BOARD=$BOARD border-router.dfu-upload PORT="$PORT" LDFLAGS_WERROR=; then
      OK=$((OK+1))
    else
      FAIL=$((FAIL+1)); FAILED_PORTS="$FAILED_PORTS $PORT"
    fi
  fi
done

echo
echo ">> fatto: $OK ok, $FAIL falliti (ruolo $ROLE)"
if [ "$FAIL" -gt 0 ]; then
  echo "   falliti:${FAILED_PORTS}"
  echo "   (un fallimento tipico = bootloader scaduto: ripremi RESET su quei dongle e rilancia)"
  exit 1
fi
