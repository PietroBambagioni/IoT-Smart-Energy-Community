/*
 * res-soc.c — risorsa CoAP /soc (Fase 2.1).
 * GET: stato di carica della batteria in [0..1] (placeholder finche' Fase 3).
 */
#include "contiki.h"
#include "coap-engine.h"
#include <string.h>
#include "../prosumer-app.h"

static void res_get_handler(coap_message_t *request, coap_message_t *response,
                            uint8_t *buffer, uint16_t preferred_size, int32_t *offset);

RESOURCE(res_soc,
         "title=\"State of charge [0..1]\";rt=\"energy\"",
         res_get_handler,
         NULL,
         NULL,
         NULL);

static void
res_get_handler(coap_message_t *request, coap_message_t *response,
                uint8_t *buffer, uint16_t preferred_size, int32_t *offset)
{
  char value[16];
  prosumer_soc_str(value, sizeof(value));
  int len = strlen(value);

  coap_set_header_content_format(response, TEXT_PLAIN);
  memcpy(buffer, value, len);
  coap_set_payload(response, buffer, len);
}
