#include "contiki.h"
#include "coap-engine.h"
#include <string.h>
#include "../prosumer-app.h"

static void res_put_handler(coap_message_t *request, coap_message_t *response,
                            uint8_t *buffer, uint16_t preferred_size, int32_t *offset);

RESOURCE(res_source,
         "title=\"Active source (grid|community|battery)\";rt=\"control\"",
         NULL,
         NULL,
         res_put_handler,
         NULL);

static void
res_put_handler(coap_message_t *request, coap_message_t *response,
                uint8_t *buffer, uint16_t preferred_size, int32_t *offset)
{
  const char *src = NULL;
  char sb[16] = {0};
  int n;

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
