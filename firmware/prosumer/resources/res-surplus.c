/*
 * res-surplus.c — risorsa CoAP /surplus (Fase 2.1 + Observable 2.7).
 * GET: surplus previsto/corrente in kWh (>0 offre energia, <0 ne chiede).
 * Stile esempio coap-example-server (res-event): EVENT_RESOURCE con attributo
 * "obs". Gli observer ricevono una notifica push quando prosumer.c chiama
 * res_surplus.trigger() (cioe' quando il surplus varia oltre soglia, 2.7).
 */
#include "contiki.h"
#include "coap-engine.h"
#include <string.h>
#include "../prosumer-app.h"

static void res_get_handler(coap_message_t *request, coap_message_t *response,
                            uint8_t *buffer, uint16_t preferred_size, int32_t *offset);
static void res_event_handler(void);

EVENT_RESOURCE(res_surplus,
               "title=\"Surplus (kWh)\";rt=\"energy\";obs",
               res_get_handler,
               NULL,    /* POST   */
               NULL,    /* PUT    */
               NULL,    /* DELETE */
               res_event_handler);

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
/*
 * Innescato da prosumer.c via res_surplus.trigger() quando il surplus dello slot
 * varia oltre soglia: notifica gli observer, che rieseguono res_get_handler sullo
 * stato corrente. La condizione di soglia vive in prosumer.c (ha i dati).
 */
static void
res_event_handler(void)
{
  coap_notify_observers(&res_surplus);
}
