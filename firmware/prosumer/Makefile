CONTIKI_PROJECT = prosumer
all: $(CONTIKI_PROJECT)


CONTIKI ?= /Users/pietrobambagioni/contiki-ng

MODULES += $(CONTIKI_NG_APP_LAYER_DIR)/mqtt

MODULES += $(CONTIKI_NG_APP_LAYER_DIR)/coap
MODULES_REL += ./resources

CFLAGS += -Wno-unused-parameter


CLOUD_HOST ?= fd00::1
CFLAGS += -DCLOUD_HOST='"$(CLOUD_HOST)"'

ifneq ($(filter nrf nrf52840,$(TARGET)),)
LDFLAGS += -Wl,--no-warn-rwx-segments
endif

include $(CONTIKI)/Makefile.include
