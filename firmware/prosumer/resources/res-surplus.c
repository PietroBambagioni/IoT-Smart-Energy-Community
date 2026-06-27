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
               NULL,
               NULL,
               NULL,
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

static void
res_event_handler(void)
{
  coap_notify_observers(&res_surplus);
}
