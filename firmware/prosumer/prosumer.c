#include "contiki.h"
#include "net/routing/routing.h"
#include "net/ipv6/uip.h"
#include "net/ipv6/uip-ds6.h"
#include "net/ipv6/uip-ds6-nbr.h"
#include "sys/etimer.h"
#include "sys/node-id.h"
#include "lib/random.h"
#include "mqtt.h"
#include "coap-engine.h"
#include "coap-blocking-api.h"
#include "dev/leds.h"
#include "dev/button-hal.h"
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include "node_data.h"
#include "prosumer-app.h"
#include "model.h"

#ifndef CLOUD_HOST
#define CLOUD_HOST              "fd00::1"
#endif

#define MQTT_BROKER_IP_ADDR     CLOUD_HOST
#define DEFAULT_BROKER_PORT     1883
#define MQTT_KEEP_ALIVE         60
#define MAX_TCP_SEGMENT_SIZE    32
#define CONFIG_IP_ADDR_STR_LEN  64
#define STATE_MACHINE_PERIODIC  (CLOCK_SECOND >> 1)

#define SLOT_INTERVAL           (CLOCK_SECOND * 2)

#define SLOT_TOPIC              "community/slot"
#define SLOT_INTERVAL_MIN       (CLOCK_SECOND / 10)

#define FILTER_TOPIC            "community/filter"
#define FILTER_DELTA_WH         50
#define FILTER_MAX_SILENCE      4

#define EPS_WH                  50

#define SURPLUS_OBS_DELTA_WH    50

#define BATT_CAP_WH             8000

#define BATT_SHARE_SOC          0.50f

#define CAP_KWP_STR             "1.68"

#define REGISTRY_TOPIC          "community/registry"

#define COAP_CLOUD_EP           "coap://[" CLOUD_HOST "]:5683"

#define BUFFER_SIZE             64
#define APP_BUFFER_SIZE         256

#define MAX_PEERS               8

#define WATCHDOG_SLOTS          4

#define REGISTER_BACKOFF        (CLOCK_SECOND * 3)
#define RE_REGISTER_SLOTS       30

#define MQTT_BACKOFF_BASE       (CLOCK_SECOND * 2)
#define MQTT_BACKOFF_CAP        (CLOCK_SECOND * 30)
#define MQTT_BACKOFF_JITTER     (CLOCK_SECOND * 2)

#define MQTT_WATCHDOG_SLOTS     6

#define HEARTBEAT_TICKS         12

static uint8_t state;
#define STATE_INIT          0
#define STATE_NET_OK        1
#define STATE_CONNECTING    2
#define STATE_CONNECTED     3
#define STATE_DISCONNECTED  4
#define STATE_REGISTERING   5

static struct mqtt_connection conn;
static const char *broker_ip = MQTT_BROKER_IP_ADDR;
static char broker_address[CONFIG_IP_ADDR_STR_LEN];
static mqtt_status_t status;

static char client_id[BUFFER_SIZE];
static char pub_topic[BUFFER_SIZE];
static char app_buffer[APP_BUFFER_SIZE];

static struct etimer periodic_timer;
static struct etimer pub_timer;
static clock_time_t g_slot_interval = SLOT_INTERVAL;
static unsigned hb_ticks;

static struct etimer mqtt_backoff;
static bool mqtt_backoff_armed;
static uint8_t mqtt_attempts;
static unsigned not_ready_slots;

static unsigned idx;
static unsigned node_num;
static unsigned slot;
static unsigned seq;

static int last_net_wh;
static int g_pred_cls;
static bool registered;
static int last_surplus_wh;
static bool surplus_obs_init;

static const char *active_source = "grid";

static float g_soc = 0.50f;
static int   g_net_after_wh;
static int   g_discharge_wh;
static bool  g_blackout;
extern coap_resource_t res_surplus, res_soc, res_allocate, res_source, res_neighbors;

static int g_deficit_wh;
static int g_peer_surplus_wh;
static bool g_surplus_valid;
static bool negotiating;

static bool g_filter_on;
static int last_pub_net_wh;
static unsigned slots_since_pub;

static float g_gen_acc, g_cons_acc;
static uint32_t g_neg_tx;
static uint32_t g_neg_ok;
static bool g_allocate_ok;

static char status_topic[BUFFER_SIZE];

#define N_SUB_TOPICS 3
#define SUB_RETRY (CLOCK_SECOND * 2)
static uint8_t sub_index;
static bool sub_pending;
static struct etimer sub_timer;
static char g_target_addr[CONFIG_IP_ADDR_STR_LEN];
static bool g_have_target;
static int g_status_amount_wh;
static int slots_since_status;

static int g_assigned_id;
static bool g_register_ok;

static bool g_override;

PROCESS(prosumer_process, "Prosumer node (data + MQTT)");
PROCESS(negotiate_process, "Prosumer CoAP negotiation");
PROCESS(register_process, "Prosumer CoAP registration");
PROCESS(button_process, "Prosumer button (override/islanding)");
AUTOSTART_PROCESSES(&prosumer_process, &negotiate_process, &register_process,
                    &button_process);

static float
net_at(int s)
{
  s = ((s % (int)N_SLOTS) + (int)N_SLOTS) % (int)N_SLOTS;
  return cons_data[idx][s] - gen_data[idx][s];
}

#define ML_SURPLUS  0
#define ML_NEUTRO   1
#define ML_DEFICIT  2

static const char *
class_name(int cls)
{
  switch(cls) {
  case ML_SURPLUS: return "surplus";
  case ML_DEFICIT: return "deficit";
  default:         return "neutro";
  }
}

static int
ml_predict_next(void)
{
  int p = (int)slot + 1;
  float feat[4];
  feat[0] = net_at(p - 1);
  feat[1] = net_at(p - 48);
  feat[2] = (net_at(p - 1) + net_at(p - 2) + net_at(p - 3) +
             net_at(p - 4) + net_at(p - 5) + net_at(p - 6)) / 6.0f;
  feat[3] = (float)((p % 48) / 2);
  g_pred_cls = energy_model_predict(feat, 4);
  return g_pred_cls;
}

static const char *
ml_class_next(void)
{
  return class_name(ml_predict_next());
}

static int
forecast_deficit_wh(void)
{
  float lag48 = net_at((int)slot + 1 - 48);
  int wh = (int)(lag48 * 1000.0f + (lag48 >= 0.0f ? 0.5f : -0.5f));
  return wh < EPS_WH ? EPS_WH : wh;
}

static void
fmt_kwh(char *buf, size_t len, float kwh)
{
  int milli = (int)(kwh * 1000.0f + (kwh >= 0.0f ? 0.5f : -0.5f));
  const char *sign = "";
  if(milli < 0) {
    sign = "-";
    milli = -milli;
  }
  snprintf(buf, len, "%s%d.%03d", sign, milli / 1000, milli % 1000);
}

static int
parse_kwh_wh(const char *s, int len)
{
  int sign = 1, i = 0, intpart = 0, frac = 0, fdigits = 0;
  if(i < len && s[i] == '-') {
    sign = -1;
    i++;
  }
  for(; i < len && s[i] >= '0' && s[i] <= '9'; i++) {
    intpart = intpart * 10 + (s[i] - '0');
  }
  if(i < len && s[i] == '.') {
    i++;
    for(; i < len && fdigits < 3 && s[i] >= '0' && s[i] <= '9'; i++, fdigits++) {
      frac = frac * 10 + (s[i] - '0');
    }
  }
  while(fdigits++ < 3) {
    frac *= 10;
  }
  return sign * (intpart * 1000 + frac);
}

void
prosumer_surplus_str(char *buf, int len)
{

  int surplus_wh = g_override ? 0 : -g_net_after_wh;
  fmt_kwh(buf, (size_t)len, surplus_wh / 1000.0f);
}
void
prosumer_soc_str(char *buf, int len)
{
  fmt_kwh(buf, (size_t)len, g_soc);
}
const char *
prosumer_source(void)
{
  return active_source;
}

static void
led_yellow(void)
{
  leds_off(LEDS_ALL);
  leds_single_on(LEDS_YELLOW);
}
int
prosumer_set_source(const char *src)
{
  if(strcmp(src, "grid") == 0) {
    active_source = "grid";
    leds_set(LEDS_RED);
  } else if(strcmp(src, "community") == 0) {
    active_source = "community";
    leds_set(LEDS_GREEN);
  } else if(strcmp(src, "battery") == 0) {
    active_source = "battery";
    led_yellow();
  } else {
    return 0;
  }
  slots_since_status = 0;
  printf("CoAP /source: sorgente=%s -> LED\n", active_source);
  return 1;
}
void
prosumer_on_allocate(const char *from, const char *to, const char *amount)
{
  printf("CoAP /allocate: from=%s to=%s amount=%s kWh\n", from, to, amount);
}

bool
prosumer_override_active(void)
{
  return g_override;
}

static void
update_source_led(void)
{
  if(g_override) {
    if(g_net_after_wh > 0) {
      if(!g_blackout) {
        printf("ISLANDING: batteria esaurita, carico non coperto (LED off)\n");
        g_blackout = true;
      }
      active_source = "battery";
      leds_off(LEDS_ALL);
    } else {
      if(g_blackout) {
        printf("ISLANDING: batteria di nuovo carica (LED giallo)\n");
        g_blackout = false;
      }
      active_source = "battery";
      led_yellow();
    }
  } else if(g_net_after_wh == 0 && g_discharge_wh > 0) {
    active_source = "battery";
    led_yellow();
  }

}

static void
toggle_override(void)
{
  g_override = !g_override;
  g_blackout = false;
  if(g_override) {
    printf("ISLANDING ON: scollegato da comunità e rete, autonomo su PV+batteria\n");
    update_source_led();
  } else {
    active_source = "grid";
    leds_set(LEDS_RED);
    printf("ISLANDING OFF: riconnesso (grid backstop; la cloud può servire dalla comunità)\n");
  }
}

static const char *
state_name(uint8_t s)
{
  switch(s) {
  case STATE_INIT:         return "INIT";
  case STATE_NET_OK:       return "NET_OK";
  case STATE_CONNECTING:   return "CONNECTING";
  case STATE_CONNECTED:    return "CONNECTED";
  case STATE_DISCONNECTED: return "DISCONNECTED";
  case STATE_REGISTERING:  return "REGISTERING";
  default:                 return "?";
  }
}

static bool
have_connectivity(void)
{
  if(uip_ds6_get_global(ADDR_PREFERRED) == NULL ||
     uip_ds6_defrt_choose() == NULL) {
    return false;
  }
  return true;
}

static bool
is_daytime(void)
{
  unsigned hour = (slot % 48) / 2;
  return hour >= 6 && hour < 20;
}

static void
battery_dispatch(void)
{
  float gen = gen_data[idx][slot];
  float cons = cons_data[idx][slot];
  g_gen_acc += gen;
  g_cons_acc += cons;
  float raw = cons - gen;
  int raw_wh = (int)(raw * 1000.0f + (raw >= 0.0f ? 0.5f : -0.5f));

  if(raw_wh < 0) {

    int reserve_wh = (int)((BATT_SHARE_SOC - g_soc) * BATT_CAP_WH);
    int charge = 0;
    if(reserve_wh > 0) {
      int surplus = -raw_wh;
      charge = (surplus < reserve_wh) ? surplus : reserve_wh;
      g_soc += (float)charge / BATT_CAP_WH;
    }
    g_net_after_wh = raw_wh + charge;
    g_discharge_wh = 0;
  } else {
    int avail = (int)(g_soc * BATT_CAP_WH);
    int discharge = (raw_wh < avail) ? raw_wh : avail;
    g_soc -= (float)discharge / BATT_CAP_WH;
    g_net_after_wh = raw_wh - discharge;
    g_discharge_wh = discharge;
  }
  if(g_soc < 0.0f) { g_soc = 0.0f; }
  if(g_soc > 1.0f) { g_soc = 1.0f; }

  update_source_led();
}

static void
publish_telemetry(void)
{
  char s_net[16], s_gen[16], s_cons[16];

  fmt_kwh(s_gen, sizeof(s_gen), g_gen_acc);
  fmt_kwh(s_cons, sizeof(s_cons), g_cons_acc);

  int net_ext = g_override ? 0 : g_net_after_wh;
  last_net_wh = net_ext;

  fmt_kwh(s_net, sizeof(s_net), net_ext / 1000.0f);

  int len;
  if(g_filter_on) {

    len = snprintf(app_buffer, APP_BUFFER_SIZE,
                   "{\"node\":%u,\"gen\":%s,\"cons\":%s,\"net\":%s,\"seq\":%u,"
                   "\"ntx\":%lu,\"nok\":%lu}",
                   node_num, s_gen, s_cons, s_net, seq,
                   (unsigned long)g_neg_tx, (unsigned long)g_neg_ok);
  } else {
    char s_soc[16];
    fmt_kwh(s_soc, sizeof(s_soc), g_soc);
    len = snprintf(app_buffer, APP_BUFFER_SIZE,
                   "{\"node\":%u,\"ts\":%lu,\"gen\":%s,\"cons\":%s,"
                   "\"net\":%s,\"soc\":%s,\"cls\":\"%s\",\"seq\":%u,\"day\":%d,"
                   "\"ovr\":%d,\"ntx\":%lu,\"nok\":%lu}",
                   node_num, (unsigned long)clock_seconds(),
                   s_gen, s_cons, s_net, s_soc, ml_class_next(), seq,
                   is_daytime() ? 1 : 0, g_override ? 1 : 0,
                   (unsigned long)g_neg_tx, (unsigned long)g_neg_ok);
  }
  g_gen_acc = 0.0f;
  g_cons_acc = 0.0f;

  if(len <= 0 || len >= APP_BUFFER_SIZE) {
    printf("MQTT: payload troppo lungo, telemetria saltata (slot=%u)\n", slot);
    return;
  }

  status = mqtt_publish(&conn, NULL, pub_topic,
                        (uint8_t *)app_buffer, len,
                        MQTT_QOS_LEVEL_0, MQTT_RETAIN_OFF);

  if(status == MQTT_STATUS_OUT_QUEUE_FULL) {

    printf("MQTT: coda di invio piena, telemetria saltata (seq=%u)\n", seq);
    return;
  }

  printf("MQTT pub %s -> %s\n", pub_topic, app_buffer);
}

static int
build_registry_json(char *buf, int len)
{
  return snprintf(buf, len,
                  "{\"node\":%u,\"type\":\"prosumer\",\"cap_kwp\":%s,"
                  "\"res\":[\"/surplus\",\"/soc\",\"/allocate\",\"/source\"],"
                  "\"proto\":[\"mqtt\",\"coap\"]}",
                  node_num, CAP_KWP_STR);
}

static void
adopt_identity(int id)
{
  node_num = (unsigned)id;
  idx = ((unsigned)id - 1u) % N_NODES;
  snprintf(client_id, BUFFER_SIZE, "prosumer-%u", node_num);
  snprintf(pub_topic, BUFFER_SIZE, "community/%u/telemetry", node_num);
  snprintf(status_topic, BUFFER_SIZE, "community/%u/status", node_num);
  printf("ID assegnato dalla cloud: node=%u -> idx=%u (N_NODES=%u, N_SLOTS=%u)\n",
         node_num, idx, (unsigned)N_NODES, (unsigned)N_SLOTS);
}

static void
notify_surplus_observers(void)
{
  float surplus = gen_data[idx][slot] - cons_data[idx][slot];
  int surplus_wh = (int)(surplus * 1000.0f + (surplus >= 0.0f ? 0.5f : -0.5f));
  int delta = surplus_wh - last_surplus_wh;
  if(delta < 0) {
    delta = -delta;
  }
  if(surplus_obs_init && delta <= SURPLUS_OBS_DELTA_WH) {
    return;
  }
  last_surplus_wh = surplus_wh;
  surplus_obs_init = true;
  res_surplus.trigger();
  printf("CoAP /surplus: notify observers (surplus=%d Wh)\n", surplus_wh);
}

static void
publish_registry(void)
{
  int len = build_registry_json(app_buffer, APP_BUFFER_SIZE);

  if(len <= 0 || len >= APP_BUFFER_SIZE) {
    printf("MQTT: registry troppo lungo, registrazione saltata\n");
    return;
  }

  status = mqtt_publish(&conn, NULL, REGISTRY_TOPIC,
                        (uint8_t *)app_buffer, len,
                        MQTT_QOS_LEVEL_0, MQTT_RETAIN_OFF);

  if(status == MQTT_STATUS_OUT_QUEUE_FULL) {
    printf("MQTT: coda piena, registrazione rimandata\n");
    return;
  }
  registered = true;
  printf("MQTT pub %s -> %s\n", REGISTRY_TOPIC, app_buffer);
}

static void
client_surplus_handler(coap_message_t *response)
{
  const uint8_t *chunk;
  g_surplus_valid = false;
  if(response == NULL) {
    printf("CoAP client: GET /surplus -> timeout\n");
    return;
  }
  int len = coap_get_payload(response, &chunk);
  g_peer_surplus_wh = parse_kwh_wh((const char *)chunk, len);
  g_surplus_valid = true;
  printf("CoAP client: GET /surplus -> %.*s kWh\n", len, (char *)chunk);
}

static void
client_allocate_handler(coap_message_t *response)
{
  g_allocate_ok = false;
  if(response == NULL) {

    printf("CoAP client: POST /allocate -> timeout\n");
    return;
  }
  g_allocate_ok = (response->code >> 5) == 2;
  printf("CoAP client: POST /allocate -> %u.%02u\n",
         response->code >> 5, response->code & 0x1f);
}

static void
client_register_handler(coap_message_t *response)
{
  const uint8_t *chunk;
  int len, i, v;
  g_register_ok = false;
  if(response == NULL) {
    printf("CoAP register: POST /registry -> timeout (cloud non raggiungibile)\n");
    return;
  }

  len = coap_get_payload(response, &chunk);
  v = 0;
  for(i = 0; i < len && chunk[i] >= '0' && chunk[i] <= '9'; i++) {
    v = v * 10 + (chunk[i] - '0');
  }
  if(v > 0) {
    g_assigned_id = v;
    g_register_ok = true;
  }
  printf("CoAP register: POST /registry -> %u.%02u id=%d\n",
         response->code >> 5, response->code & 0x1f, v);
}

static bool
peer_global_from_nbr(coap_endpoint_t *ep, const uip_ipaddr_t *nbr_addr)
{
  uip_ds6_addr_t *me = uip_ds6_get_global(ADDR_PREFERRED);
  if(me == NULL) {
    return false;
  }
  uip_ipaddr_copy(&ep->ipaddr, &me->ipaddr);
  memcpy(&ep->ipaddr.u8[8], &nbr_addr->u8[8], 8);
  if(uip_ipaddr_cmp(&ep->ipaddr, &me->ipaddr)) {
    return false;
  }
  ep->port = UIP_HTONS(COAP_DEFAULT_PORT);
  ep->secure = false;
  return true;
}

static const char *
find_after(const char *p, int len, const char *needle)
{
  int nlen = (int)strlen(needle);
  for(int i = 0; i + nlen <= len; i++) {
    if(memcmp(p + i, needle, nlen) == 0) {
      return p + i + nlen;
    }
  }
  return NULL;
}

static bool
parse_status(const char *p, int len)
{
  const char *a, *am;
  int rem, j;

  g_target_addr[0] = '\0';
  g_status_amount_wh = 0;

  a = find_after(p, len, "\"get_from_addr\":\"");
  if(a == NULL) {
    return false;
  }
  rem = len - (int)(a - p);
  j = 0;
  while(j < rem && a[j] != '"' && j < (int)sizeof(g_target_addr) - 1) {
    g_target_addr[j] = a[j];
    j++;
  }
  g_target_addr[j] = '\0';
  if(j == 0) {
    return false;
  }
  am = find_after(p, len, "\"amount\":");
  if(am != NULL) {
    g_status_amount_wh = parse_kwh_wh(am, len - (int)(am - p));
  }
  return true;
}

static bool
apply_slot_config(const char *p, int len)
{
  const char *s = find_after(p, len, "\"slot_ms\":");
  long ms = 0;
  int rem, i;

  if(s == NULL) {
    return false;
  }
  rem = len - (int)(s - p);
  for(i = 0; i < rem && s[i] >= '0' && s[i] <= '9'; i++) {
    ms = ms * 10 + (s[i] - '0');
  }
  if(ms <= 0) {
    return false;
  }
  g_slot_interval = (clock_time_t)((CLOCK_SECOND * ms) / 1000);
  if(g_slot_interval < SLOT_INTERVAL_MIN) {
    g_slot_interval = SLOT_INTERVAL_MIN;
  }
  return true;
}

static clock_time_t
mqtt_backoff_delay(void)
{
  uint32_t mult = (mqtt_attempts < 4) ? (1u << mqtt_attempts) : 16u;
  clock_time_t d = MQTT_BACKOFF_BASE * mult;
  if(d > MQTT_BACKOFF_CAP) {
    d = MQTT_BACKOFF_CAP;
  }
  return d + ((random_rand() + node_id) % (MQTT_BACKOFF_JITTER + 1));
}

static const char *
sub_topic(uint8_t i)
{
  switch(i) {
  case 0:  return status_topic;
  case 1:  return SLOT_TOPIC;
  case 2:  return FILTER_TOPIC;
  default: return NULL;
  }
}

static void
mqtt_event(struct mqtt_connection *m, mqtt_event_t event, void *data)
{
  switch(event) {
  case MQTT_EVENT_CONNECTED:
    printf("MQTT: connesso al broker\n");
    state = STATE_CONNECTED;
    mqtt_attempts = 0;
    not_ready_slots = 0;
    sub_index = 0;
    sub_pending = false;
    etimer_set(&pub_timer, g_slot_interval);
    break;

  case MQTT_EVENT_DISCONNECTED:
    printf("MQTT: disconnesso dal broker → riprovo\n");
    state = STATE_DISCONNECTED;
    process_poll(&prosumer_process);
    break;

  case MQTT_EVENT_PUBLISH: {

    struct mqtt_message *msg = (struct mqtt_message *)data;
    if(msg != NULL && strcmp(msg->topic, SLOT_TOPIC) == 0) {

      if(apply_slot_config((const char *)msg->payload_chunk,
                           (int)msg->payload_length)) {
        printf("SLOT: nuovo intervallo telemetria = %lu tick (%lu/s CLOCK)\n",
               (unsigned long)g_slot_interval, (unsigned long)CLOCK_SECOND);
        etimer_set(&pub_timer, g_slot_interval);
      }
      break;
    }
    if(msg != NULL && strcmp(msg->topic, FILTER_TOPIC) == 0) {

      const char *m = find_after((const char *)msg->payload_chunk,
                                 (int)msg->payload_length, "\"on\":");
      if(m != NULL) {
        g_filter_on = (*m == '1');
        printf("FILTER: telemetria %s\n",
               g_filter_on ? "filtrata (send-on-delta + compatta)" : "piena");
      }
      break;
    }
    if(msg != NULL && strcmp(msg->topic, status_topic) == 0) {
      slots_since_status = 0;
      if(parse_status((const char *)msg->payload_chunk, (int)msg->payload_length)
         && !negotiating && !g_override) {
        g_have_target = true;
        g_deficit_wh = g_status_amount_wh > 0 ? g_status_amount_wh : last_net_wh;
        negotiating = true;
        printf("MQTT status: contatta %s per %d Wh\n", g_target_addr, g_deficit_wh);
        process_poll(&negotiate_process);
      }
    }
    break;
  }

  case MQTT_EVENT_SUBACK:
    if(sub_pending) {
      sub_pending = false;
      sub_index++;
    }
    break;

  case MQTT_EVENT_UNSUBACK:
  case MQTT_EVENT_PUBACK:
    break;

  default:
    printf("MQTT: evento non gestito (%d)\n", event);
    break;
  }
}

PROCESS_THREAD(prosumer_process, ev, data)
{
  PROCESS_BEGIN();

  slot = 0;
  seq = 0;
  node_num = 0;

  coap_activate_resource(&res_surplus, "surplus");
  coap_activate_resource(&res_soc, "soc");
  coap_activate_resource(&res_allocate, "allocate");
  coap_activate_resource(&res_source, "source");
  coap_activate_resource(&res_neighbors, "neighbors");
  leds_set(LEDS_RED);
  printf("CoAP: server attivo (/surplus /soc /allocate /source /neighbors)\n");
  printf("avvio: in attesa dell'id dalla cloud (N_NODES=%u, N_SLOTS=%u)\n",
         (unsigned)N_NODES, (unsigned)N_SLOTS);

  state = STATE_INIT;
  etimer_set(&periodic_timer, STATE_MACHINE_PERIODIC);

  while(1) {
    PROCESS_YIELD();

    if((ev == PROCESS_EVENT_TIMER && data == &periodic_timer) ||
       ev == PROCESS_EVENT_POLL) {

      if(ev == PROCESS_EVENT_TIMER && data == &periodic_timer &&
         ++hb_ticks >= HEARTBEAT_TICKS) {
        hb_ticks = 0;
        printf("STATO: %s net=%d mqtt=%d node=%u slot=%u seq=%u src=%s override=%d "
               "cls=%s\n",
               state_name(state), have_connectivity() ? 1 : 0,
               mqtt_ready(&conn) ? 1 : 0, node_num, slot, seq, active_source,
               g_override ? 1 : 0, class_name(g_pred_cls));
      }

      if(state == STATE_INIT) {
        if(have_connectivity()) {
          if(node_num == 0) {

            printf("rete pronta: chiedo l'id alla cloud (%s)\n", COAP_CLOUD_EP);
            process_poll(&register_process);
            state = STATE_REGISTERING;
          } else {
            state = STATE_NET_OK;
          }
        }
      }

      if(state == STATE_REGISTERING) {

        if(node_num != 0) {
          mqtt_register(&conn, &prosumer_process, client_id, mqtt_event,
                        MAX_TCP_SEGMENT_SIZE);
          printf("MQTT: client_id=%s topic=%s broker=[%s]:%u\n",
                 client_id, pub_topic, broker_ip, DEFAULT_BROKER_PORT);
          state = STATE_NET_OK;
        }
      }

      if(state == STATE_NET_OK) {

        if(!mqtt_backoff_armed) {
          etimer_set(&mqtt_backoff, mqtt_backoff_delay());
          mqtt_backoff_armed = true;
        } else if(etimer_expired(&mqtt_backoff)) {
          printf("MQTT: rete pronta, mi connetto a [%s]:%u (tentativo %u)\n",
                 broker_ip, DEFAULT_BROKER_PORT, mqtt_attempts);
          strcpy(broker_address, broker_ip);
          mqtt_connect(&conn, broker_address, DEFAULT_BROKER_PORT,
                       MQTT_KEEP_ALIVE, MQTT_CLEAN_SESSION_ON);
          mqtt_attempts++;
          mqtt_backoff_armed = false;
          state = STATE_CONNECTING;
        }
      }

      if(state == STATE_CONNECTED) {

        if(!registered && mqtt_ready(&conn)) {
          publish_registry();
        }

        if(registered && mqtt_ready(&conn) && sub_index < N_SUB_TOPICS) {
          if(!sub_pending) {
            const char *t = sub_topic(sub_index);
            if(mqtt_subscribe(&conn, NULL, (char *)t, MQTT_QOS_LEVEL_1)
                 == MQTT_STATUS_OK) {
              printf("MQTT: subscribe %s\n", t);
              sub_pending = true;
              etimer_set(&sub_timer, SUB_RETRY);
            }
          } else if(etimer_expired(&sub_timer)) {
            sub_pending = false;
          }
        }

        if(etimer_expired(&pub_timer)) {

          battery_dispatch();

          int net_now = g_override ? 0 : g_net_after_wh;
          int dnet = net_now - last_pub_net_wh;
          if(dnet < 0) { dnet = -dnet; }
          bool want_pub = !g_filter_on || dnet >= FILTER_DELTA_WH
                          || slots_since_pub >= FILTER_MAX_SILENCE;
          if(!want_pub) {
            slots_since_pub++;
          } else {
            seq++;
            slots_since_pub = 0;
            last_pub_net_wh = net_now;
            if(mqtt_ready(&conn)) {
              not_ready_slots = 0;
              publish_telemetry();

              slots_since_status++;

              int avail_wh = (int)(g_soc * BATT_CAP_WH);
              int forecast_wh = forecast_deficit_wh();

              if(g_pred_cls == ML_DEFICIT && forecast_wh > avail_wh &&
                 !negotiating && !g_override && !g_filter_on &&
                 slots_since_status > WATCHDOG_SLOTS) {
                g_deficit_wh = forecast_wh - avail_wh;
                g_have_target = false;
                negotiating = true;
                printf("ML: previsto deficit prossimo slot -> negoziazione anticipata "
                       "(%d Wh residui, batteria %d Wh, cloud silente da %d slot)\n",
                       g_deficit_wh, avail_wh, slots_since_status);
                process_poll(&negotiate_process);
              }

              if((slots_since_status % RE_REGISTER_SLOTS) == 0) {
                printf("re-registrazione: cloud silente da %d slot\n", slots_since_status);
                process_poll(&register_process);
              }
            } else {
              printf("MQTT: non pronto, telemetria rimandata (slot=%u)\n", slot);

              if(++not_ready_slots >= MQTT_WATCHDOG_SLOTS) {
                printf("MQTT watchdog: %u slot non pronto -> disconnetto e riconnetto\n",
                       not_ready_slots);
                not_ready_slots = 0;
                mqtt_disconnect(&conn);
              }
            }
          }

          notify_surplus_observers();
          slot = (slot + 1) % N_SLOTS;
          etimer_reset(&pub_timer);
        }
      }

      if(state == STATE_DISCONNECTED) {

        state = STATE_INIT;
      }

      etimer_reset(&periodic_timer);
    }
  }

  PROCESS_END();
}

PROCESS_THREAD(negotiate_process, ev, data)
{
  static coap_endpoint_t peers[MAX_PEERS];
  static coap_message_t request[1];
  static char ep_str[CONFIG_IP_ADDR_STR_LEN];
  static char target_uri[CONFIG_IP_ADDR_STR_LEN + 16];
  static char body[48];
  static char s_amount[16];
  static uip_ds6_nbr_t *nbr;
  static const uip_ipaddr_t *na;
  static const uip_ipaddr_t *defrt;
  static unsigned peer_label;
  static int npeers;
  static int pi;
  static int amount_wh;
  static int blen;
  static bool done;

  PROCESS_BEGIN();

  while(1) {
    PROCESS_WAIT_EVENT_UNTIL(ev == PROCESS_EVENT_POLL);

    npeers = 0;
    if(g_have_target) {

      snprintf(target_uri, sizeof(target_uri), "coap://[%s]", g_target_addr);
      if(coap_endpoint_parse(target_uri, strlen(target_uri), &peers[0]) != 0) {
        npeers = 1;
        printf("CoAP client (cloud-directed): deficit %d Wh -> contatto %s\n",
               g_deficit_wh, g_target_addr);
      } else {
        printf("CoAP client: indirizzo target non valido (%s)\n", g_target_addr);
      }
    } else {

      printf("CoAP client (fallback autonomo): deficit %d Wh -> neighbor table RPL\n",
             g_deficit_wh);
      defrt = uip_ds6_defrt_choose();
      for(nbr = uip_ds6_nbr_head(); nbr != NULL && npeers < MAX_PEERS;
          nbr = uip_ds6_nbr_next(nbr)) {
        na = uip_ds6_nbr_get_ipaddr(nbr);
        if(na == NULL) {
          continue;
        }
        if(defrt != NULL && uip_ipaddr_cmp(na, defrt)) {
          continue;
        }
        if(peer_global_from_nbr(&peers[npeers], na)) {
          npeers++;
        }
      }
      printf("CoAP client: %d vicino/i candidato/i nella neighbor table\n", npeers);
    }

    done = false;
    for(pi = 0; pi < npeers && !done; pi++) {
      coap_endpoint_snprint(ep_str, sizeof(ep_str), &peers[pi]);

      coap_init_message(request, COAP_TYPE_CON, COAP_GET, 0);
      coap_set_header_uri_path(request, "/surplus");
      g_neg_tx++;
      printf("CoAP client: GET %s/surplus\n", ep_str);
      COAP_BLOCKING_REQUEST(&peers[pi], request, client_surplus_handler);

      if(!g_surplus_valid || g_peer_surplus_wh <= 0) {
        continue;
      }

      amount_wh = g_peer_surplus_wh < g_deficit_wh ? g_peer_surplus_wh
                                                   : g_deficit_wh;
      fmt_kwh(s_amount, sizeof(s_amount), amount_wh / 1000.0f);
      peer_label = peers[pi].ipaddr.u8[15];
      blen = snprintf(body, sizeof(body), "from=%u&to=%u&amount=%s",
                      peer_label, node_num, s_amount);
      coap_init_message(request, COAP_TYPE_CON, COAP_POST, 0);
      coap_set_header_uri_path(request, "/allocate");
      coap_set_payload(request, (uint8_t *)body, blen);
      g_neg_tx++;
      printf("CoAP client: POST %s/allocate  %s\n", ep_str, body);
      COAP_BLOCKING_REQUEST(&peers[pi], request, client_allocate_handler);
      if(g_allocate_ok) {
        g_neg_ok++;
      }
      done = true;
    }

    if(!done) {
      printf("CoAP client: nessun donatore con surplus -> deficit a carico rete\n");
    }
    g_have_target = false;
    negotiating = false;
  }

  PROCESS_END();
}

PROCESS_THREAD(register_process, ev, data)
{
  static coap_endpoint_t cloud_ep;
  static coap_message_t request[1];
  static char body[APP_BUFFER_SIZE];
  static int blen;
  static struct etimer backoff;

  PROCESS_BEGIN();

  while(1) {
    PROCESS_WAIT_EVENT_UNTIL(ev == PROCESS_EVENT_POLL);

    if(coap_endpoint_parse(COAP_CLOUD_EP, strlen(COAP_CLOUD_EP), &cloud_ep) == 0) {
      printf("CoAP register: endpoint cloud non valido (%s)\n", COAP_CLOUD_EP);
      continue;
    }

    while(1) {
      blen = build_registry_json(body, sizeof(body));
      coap_init_message(request, COAP_TYPE_CON, COAP_POST, 0);
      coap_set_header_uri_path(request, "/registry");
      coap_set_payload(request, (uint8_t *)body, blen);
      printf("CoAP register: POST %s/registry  %s\n", COAP_CLOUD_EP, body);
      COAP_BLOCKING_REQUEST(&cloud_ep, request, client_register_handler);

      if(g_register_ok) {
        if(node_num == 0) {

          adopt_identity(g_assigned_id);
          process_poll(&prosumer_process);
        }
        break;
      }

      etimer_set(&backoff, REGISTER_BACKOFF);
      PROCESS_WAIT_EVENT_UNTIL(ev == PROCESS_EVENT_TIMER && data == &backoff);
    }
  }

  PROCESS_END();
}

PROCESS_THREAD(button_process, ev, data)
{
  PROCESS_BEGIN();

  printf("BUTTON: process attivo (tasto utente = override/islanding)\n");

  while(1) {
    PROCESS_WAIT_EVENT();

    if(ev == button_hal_press_event) {
      button_hal_button_t *btn = (button_hal_button_t *)data;
      printf("BUTTON: press (%s)\n", BUTTON_HAL_GET_DESCRIPTION(btn));

      if(btn->unique_id == BUTTON_HAL_ID_USER_BUTTON) {
        toggle_override();
      }

    } else if(ev == button_hal_release_event) {
      button_hal_button_t *btn = (button_hal_button_t *)data;
      printf("BUTTON: release (%s), durata %u s\n",
             BUTTON_HAL_GET_DESCRIPTION(btn), btn->press_duration_seconds);

    } else if(ev == button_hal_periodic_event) {
      button_hal_button_t *btn = (button_hal_button_t *)data;
      printf("BUTTON: periodic, %u s (%s)\n",
             btn->press_duration_seconds, BUTTON_HAL_GET_DESCRIPTION(btn));
    }
  }

  PROCESS_END();
}
