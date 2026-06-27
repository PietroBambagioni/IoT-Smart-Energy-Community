#include "contiki.h"
#include "coap-engine.h"
#include <string.h>
#include "../prosumer-app.h"

static void res_post_handler(coap_message_t *request, coap_message_t *response,
                             uint8_t *buffer, uint16_t preferred_size, int32_t *offset);

RESOURCE(res_allocate,
         "title=\"Allocate energy\";rt=\"control\"",
         NULL,
         res_post_handler,
         NULL,
         NULL);

static void
res_post_handler(coap_message_t *request, coap_message_t *response,
                 uint8_t *buffer, uint16_t preferred_size, int32_t *offset)
{
  const char *from = NULL, *to = NULL, *amount = NULL;
  char fb[8] = {0}, tb[8] = {0}, ab[12] = {0};

  if(prosumer_override_active()) {
    coap_set_status_code(response, SERVICE_UNAVAILABLE_5_03);
    return;
  }

  int nf = coap_get_post_variable(request, "from", &from);
  int nt = coap_get_post_variable(request, "to", &to);
  int na = coap_get_post_variable(request, "amount", &amount);

  if(nf <= 0 || nt <= 0 || na <= 0 ||
     nf >= (int)sizeof(fb) || nt >= (int)sizeof(tb) || na >= (int)sizeof(ab)) {
    coap_set_status_code(response, BAD_REQUEST_4_00);
    return;
  }
  memcpy(fb, from, nf);
  memcpy(tb, to, nt);
  memcpy(ab, amount, na);

  prosumer_on_allocate(fb, tb, ab);
  coap_set_status_code(response, CHANGED_2_04);
}
