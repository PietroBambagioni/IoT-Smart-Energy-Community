CONTIKI_PROJECT = prosumer
all: $(CONTIKI_PROJECT)

# Path assoluto e non $(HOME)/...: Cooja lancia make con HOME vuoto, quindi
# $(HOME)/contiki-ng collasserebbe a /contiki-ng. Resta ?= per l'override.
CONTIKI ?= /Users/pietrobambagioni/contiki-ng

include $(CONTIKI)/Makefile.include
