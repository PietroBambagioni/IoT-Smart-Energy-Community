/*
 * res-surplus.c — risorsa CoAP /surplus (Fase 2.1).
 * GET: surplus previsto/corrente in kWh (>0 offre energia, <0 ne chiede).
 * Stile Lab 7 (Righetti): RESOURCE + handler con coap_set_payload (TEXT_PLAIN).
 * Diventera' Observable nella Fase 2.7.
 */
#include "contiki.h"
#include "coap-engine.h"
#include <string.h>
#include "../prosumer-app.h"

static void res_get_handler(coap_message_t *request, coap_message_t *response,
                            uint8_t *buffer, uint16_t preferred_size, int32_t *offset);

RESOURCE(res_surplus,
         "title=\"Surplus (kWh)\";rt=\"energy\"",
         res_get_handler,
         NULL,    /* POST   */
         NULL,    /* PUT    */
         NULL);   /* DELETE */

static void
res_get_handler(coap_message_t *request, coap_message_t *response,
                uint8_t *buffer, uint16_t preferred_size, int32_t *offset)
{
  char value[16];
  prosumer_surplus_str(value, sizeof(value));
  int len = strlen(value);

  coap_set_header_content_format(response, TEXT_PLAIN);
  memcpy(buffer, value, len);
  coap_set_payload(response, buffer, len);
}
