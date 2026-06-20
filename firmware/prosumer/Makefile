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

include $(CONTIKI)/Makefile.include
