/*
 * res-source.c — risorsa CoAP /source (Fase 2.2).
 * PUT (CON): imposta la sorgente attiva (grid|community|battery) -> accende il LED.
 * Body form-encoded (stile lab):  source=<grid|community|battery>
 */
#include "contiki.h"
#include "coap-engine.h"
#include <string.h>
#include "../prosumer-app.h"

static void res_put_handler(coap_message_t *request, coap_message_t *response,
                            uint8_t *buffer, uint16_t preferred_size, int32_t *offset);

RESOURCE(res_source,
         "title=\"Active source (grid|community|battery)\";rt=\"control\"",
         NULL,            /* GET    */
         NULL,            /* POST   */
         res_put_handler, /* PUT    */
         NULL);           /* DELETE */

static void
res_put_handler(coap_message_t *request, coap_message_t *response,
                uint8_t *buffer, uint16_t preferred_size, int32_t *offset)
{
  const char *src = NULL;
  char sb[16] = {0};
  int n;

  /* Override manuale (bottone): il nodo è islanded sulla propria batteria → il
   * comando della cloud non può cambiare la sorgente. 5.03 = temporaneamente
   * non disponibile (la cloud riproverà quando l'override sarà rilasciato). */
  if(prosumer_override_active()) {
    coap_set_status_code(response, SERVICE_UNAVAILABLE_5_03);
    return;
  }

  n = coap_get_post_variable(request, "source", &src);

  if(n > 0 && n < (int)sizeof(sb)) {
    memcpy(sb, src, n);
    if(prosumer_set_source(sb)) {
      coap_set_status_code(response, CHANGED_2_04);
      return;
    }
  }
  coap_set_status_code(response, BAD_REQUEST_4_00);
}
