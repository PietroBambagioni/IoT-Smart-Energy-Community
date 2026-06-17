# Makefile — app prosumer (Contiki-NG, piattaforma cooja)
#
# Build del mote per Cooja:
#   make TARGET=cooja
# Override del percorso a Contiki-NG se non è in $(HOME)/contiki-ng:
#   make TARGET=cooja CONTIKI=/percorso/a/contiki-ng
#
# Nota: node_data.h è generato da data/prepare.py (gitignorato): assicurarsi
# che sia presente in questa cartella prima di compilare.

CONTIKI_PROJECT = prosumer
all: $(CONTIKI_PROJECT)

# Piattaforma di default: mote nativo "cooja" (vedi §1 del piano: Sky/Z1 non
# reggono MQTT + CoAP server + client in ROM/RAM).
TARGET ?= cooja

# Percorso al checkout di Contiki-NG (override con CONTIKI=... se serve).
CONTIKI ?= $(HOME)/contiki-ng

include $(CONTIKI)/Makefile.include
