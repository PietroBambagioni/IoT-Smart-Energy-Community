CONTIKI_PROJECT = prosumer
all: $(CONTIKI_PROJECT)

# Path assoluto e non $(HOME)/...: Cooja lancia make con HOME vuoto, quindi
# $(HOME)/contiki-ng collasserebbe a /contiki-ng. Resta ?= per l'override.
CONTIKI ?= /Users/pietrobambagioni/contiki-ng

# Fase 1.4: client MQTT → modulo `mqtt` di Contiki-NG (come da lab Vallati).
# $(CONTIKI_NG_APP_LAYER_DIR) è definito da Makefile.include: l'espansione è
# differita, quindi va bene referenziarlo prima dell'include.
MODULES += $(CONTIKI_NG_APP_LAYER_DIR)/mqtt

# Fase 2: server + client CoAP (modulo coap di Contiki-NG, come da Lab 7 Righetti).
MODULES += $(CONTIKI_NG_APP_LAYER_DIR)/coap
# Risorse CoAP (/surplus /soc /allocate /source) in resources/.
MODULES_REL += ./resources

# Fase 3.6: model.h è generato da emlearn (LAB 02 Vallati), metodo 'inline' → header
# autocontenuto (#include <stdint.h>), quindi NON serve aggiungere emlearn ai MODULES
# né -lm. Il codice generato ha un parametro non usato (features_length nelle funzioni
# dell'albero): silenziamo quel solo warning, per non rompere la build se i warning
# sono trattati come errori.
CFLAGS += -Wno-unused-parameter

# Host della cloud/broker lato tun (MQTT_BROKER_IP_ADDR + COAP_CLOUD_EP). Default
# fd00::1; override per la collisione di prefisso (LAN host gia' su fd00::/64):
#   make ... prosumer CLOUD_HOST=fd11::1
# Le virgolette doppie dentro singole ('"..."') sopravvivono al passaggio
# make->shell->cc lasciando una stringa literal al compilatore.
CLOUD_HOST ?= fd00::1
CFLAGS += -DCLOUD_HOST='"$(CLOUD_HOST)"'

# Build hardware (dongle nRF52840, target `nrf52840` come nei lab Righetti, o il
# piu' recente `nrf`): le toolchain arm-none-eabi recenti (binutils >= 2.39) emettono
# "LOAD segment with RWX permissions"; Contiki-NG lo rende fatale (-Wl,--fatal-warnings)
# e la sua guardia aggiunge --no-warn-rwx-segments solo per GCC 12/13, non per le
# versioni piu' nuove (qui ARM GNU 15.2). Lo silenziamo per i target hardware (e' un
# artefatto del linker, non un problema di correttezza). Su cooja (linker nativo) non
# si applica.
ifneq ($(filter nrf nrf52840,$(TARGET)),)
LDFLAGS += -Wl,--no-warn-rwx-segments
endif

include $(CONTIKI)/Makefile.include
