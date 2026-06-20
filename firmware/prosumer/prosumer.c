/*
 * prosumer.c — Nodo prosumer: dati Ausgrid embeddati + client MQTT (Fase 1.4).
 *
 * Fase 1.3 (base): legge la serie PV/consumo in node_data.h, avanza di uno slot
 *   a ogni tick di etimer, calcola net = cons - gen e lo logga su seriale.
 * Fase 1.4 (questo file): aggiunge il CLIENT MQTT (modulo `mqtt` di Contiki-NG)
 *   che pubblica la telemetria periodica sul topic  community/<id>/telemetry  in
 *   JSON, secondo il contratto §4.1 del piano:
 *     {"node":1,"ts":..,"gen":..,"cons":..,"net":..,"soc":..,"cls":"..","seq":..}
 *
 * Struttura allineata al lab dei prof (file_prof/Vallati, "LAB 01 - MQTT"):
 *   - macchina a stati (INIT → NET_OK → CONNECTING → CONNECTED, + DISCONNECTED);
 *   - periodic_timer (mezzo secondo) che fa avanzare la macchina a stati;
 *   - have_connectivity() prima di ogni operazione MQTT;
 *   - mqtt_register / mqtt_connect / mqtt_publish + handler eventi mqtt_event();
 *   - broker Mosquitto sull'host, raggiunto via border router (fd00::1:1883);
 *   - output su seriale con printf (stdio.h), come nei lab Righetti.
 *
 * I valori sono in kWh: si formattano come decimali a 3 cifre con aritmetica
 * intera (fmt_kwh), per non usare il printf di float (non portabile sui mote).
 *
 * Build (Contiki-NG):  make TARGET=cooja      (richiede border router up + Mosquitto)
 */

#include "contiki.h"
#include "net/routing/routing.h"
#include "net/ipv6/uip.h"
#include "net/ipv6/uip-ds6.h"
#include "sys/etimer.h"
#include "sys/node-id.h"
#include "mqtt.h"
#include "coap-engine.h"
#include "dev/leds.h"
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include "node_data.h"
#include "prosumer-app.h"

/*---------------------------------------------------------------------------*/
/* Configurazione MQTT (contratto §4.1; broker Mosquitto sull'host via tun).   */
#define MQTT_BROKER_IP_ADDR     "fd00::1"
#define DEFAULT_BROKER_PORT     1883
#define MQTT_KEEP_ALIVE         60                 /* secondi */
#define MAX_TCP_SEGMENT_SIZE    32
#define CONFIG_IP_ADDR_STR_LEN  64
#define STATE_MACHINE_PERIODIC  (CLOCK_SECOND >> 1) /* 0.5 s: tick macchina a stati */

/* Un nuovo slot dati + una telemetria ogni 2 s di sim (1 giorno ~ 96 s). */
#define SLOT_INTERVAL           (CLOCK_SECOND * 2)

/* Soglia di classe in Wh/slot (== epsilon = 0.05 kWh del piano).
 * Placeholder finché in Fase 3 non arriva model.h con la decisione ML. */
#define EPS_WH                  50

/* SoC batteria: placeholder finché la batteria non è modellata (Fase 3). */
#define SOC_PLACEHOLDER         0.50f

/* Buffer (dimensioni come nel lab). */
#define BUFFER_SIZE             64
#define APP_BUFFER_SIZE         256

/*---------------------------------------------------------------------------*/
/* Stati del client MQTT (come nel lab Vallati). Variabili di stato globali:
 * Contiki non garantisce la consistenza delle locali tra context switch. */
static uint8_t state;
#define STATE_INIT          0   /* inizializzazione */
#define STATE_NET_OK        1   /* rete (IPv6 + default route) pronta */
#define STATE_CONNECTING    2   /* connessione al broker in corso */
#define STATE_CONNECTED     3   /* connesso: pubblica telemetria */
#define STATE_DISCONNECTED  4   /* disconnesso dal broker → riprova */

static struct mqtt_connection conn;
static const char *broker_ip = MQTT_BROKER_IP_ADDR;
static char broker_address[CONFIG_IP_ADDR_STR_LEN];
static mqtt_status_t status;

static char client_id[BUFFER_SIZE];
static char pub_topic[BUFFER_SIZE];
static char app_buffer[APP_BUFFER_SIZE];

static struct etimer periodic_timer;   /* tick macchina a stati */
static struct etimer pub_timer;        /* cadenza telemetria (SLOT_INTERVAL) */

static unsigned idx;        /* indice nei dati: 0..N_NODES-1 */
static unsigned node_num;   /* id logico del nodo: 1..N (== idx+1) */
static unsigned slot;       /* slot temporale corrente nei dati */
static unsigned seq;        /* contatore monotòno per nodo → base del PDR */

/* Fase 2 (CoAP server): sorgente attiva + risorse definite in resources/. */
static const char *active_source = "grid";
extern coap_resource_t res_surplus, res_soc, res_allocate, res_source;

PROCESS(prosumer_process, "Prosumer node (data + MQTT)");
AUTOSTART_PROCESSES(&prosumer_process);

/*---------------------------------------------------------------------------*/
/* Classe surplus/neutro/deficit a soglia (segno del net in Wh).             */
static const char *
classify(int net_wh)
{
  if(net_wh < -EPS_WH) {
    return "surplus";
  }
  if(net_wh > EPS_WH) {
    return "deficit";
  }
  return "neutro";
}
/*---------------------------------------------------------------------------*/
/* Formatta un valore in kWh come decimale a 3 cifre ("S.mmm"), con aritmetica
 * intera: evita il printf di float (non portabile sui mote). */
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
/*---------------------------------------------------------------------------*/
/* API per le risorse CoAP (Fase 2): leggono/aggiornano lo stato del nodo. */
void
prosumer_surplus_str(char *buf, int len)
{
  /* surplus = gen - cons dello slot corrente (>0 offre, <0 chiede). */
  fmt_kwh(buf, (size_t)len, gen_data[idx][slot] - cons_data[idx][slot]);
}
void
prosumer_soc_str(char *buf, int len)
{
  fmt_kwh(buf, (size_t)len, SOC_PLACEHOLDER);
}
const char *
prosumer_source(void)
{
  return active_source;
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
    leds_set(LEDS_YELLOW);
  } else {
    return 0;   /* sorgente non valida */
  }
  printf("CoAP /source: sorgente=%s -> LED\n", active_source);
  return 1;
}
void
prosumer_on_allocate(const char *from, const char *to, const char *amount)
{
  printf("CoAP /allocate: from=%s to=%s amount=%s kWh\n", from, to, amount);
}
/*---------------------------------------------------------------------------*/
/* Rete operativa: indirizzo globale preferito + default route presenti.      */
static bool
have_connectivity(void)
{
  if(uip_ds6_get_global(ADDR_PREFERRED) == NULL ||
     uip_ds6_defrt_choose() == NULL) {
    return false;
  }
  return true;
}
/*---------------------------------------------------------------------------*/
/* Costruisce e pubblica la telemetria dello slot corrente (JSON, §4.1).      */
static void
publish_telemetry(void)
{
  char s_gen[12], s_cons[12], s_net[12], s_soc[12];

  float gen = gen_data[idx][slot];
  float cons = cons_data[idx][slot];
  float net = cons - gen;
  int net_wh = (int)(net * 1000.0f + (net >= 0.0f ? 0.5f : -0.5f));

  fmt_kwh(s_gen, sizeof(s_gen), gen);
  fmt_kwh(s_cons, sizeof(s_cons), cons);
  fmt_kwh(s_net, sizeof(s_net), net);
  fmt_kwh(s_soc, sizeof(s_soc), SOC_PLACEHOLDER);

  int len = snprintf(app_buffer, APP_BUFFER_SIZE,
                     "{\"node\":%u,\"ts\":%lu,\"gen\":%s,\"cons\":%s,"
                     "\"net\":%s,\"soc\":%s,\"cls\":\"%s\",\"seq\":%u}",
                     node_num, (unsigned long)clock_seconds(),
                     s_gen, s_cons, s_net, s_soc, classify(net_wh), seq);

  if(len <= 0 || len >= APP_BUFFER_SIZE) {
    printf("MQTT: payload troppo lungo, telemetria saltata (slot=%u)\n", slot);
    return;
  }

  status = mqtt_publish(&conn, NULL, pub_topic,
                        (uint8_t *)app_buffer, len,
                        MQTT_QOS_LEVEL_0, MQTT_RETAIN_OFF);

  if(status == MQTT_STATUS_OUT_QUEUE_FULL) {
    printf("MQTT: coda di invio piena, telemetria saltata (seq=%u)\n", seq);
    return;   /* non incrementare seq: il messaggio non è stato accodato */
  }

  printf("MQTT pub %s -> %s\n", pub_topic, app_buffer);
  seq++;      /* messaggio accodato: avanza il contatore di sequenza */
}
/*---------------------------------------------------------------------------*/
/* Handler eventi MQTT (invocato dal core in modo asincrono).                 */
static void
mqtt_event(struct mqtt_connection *m, mqtt_event_t event, void *data)
{
  switch(event) {
  case MQTT_EVENT_CONNECTED:
    printf("MQTT: connesso al broker\n");
    state = STATE_CONNECTED;
    etimer_set(&pub_timer, SLOT_INTERVAL);   /* avvia la cadenza di telemetria */
    break;

  case MQTT_EVENT_DISCONNECTED:
    printf("MQTT: disconnesso dal broker → riprovo\n");
    state = STATE_DISCONNECTED;
    process_poll(&prosumer_process);
    break;

  case MQTT_EVENT_PUBLISH:
    /* Fase 2/3: messaggi in arrivo su topic sottoscritti (community/price,
     * community/<id>/status). Per la Fase 1.4 (sola telemetria) si ignorano. */
    break;

  case MQTT_EVENT_SUBACK:
  case MQTT_EVENT_UNSUBACK:
  case MQTT_EVENT_PUBACK:
    break;

  default:
    printf("MQTT: evento non gestito (%d)\n", event);
    break;
  }
}
/*---------------------------------------------------------------------------*/
PROCESS_THREAD(prosumer_process, ev, data)
{
  PROCESS_BEGIN();

  /* Mappa il node_id Cooja (1..) sull'indice dati 0..N_NODES-1 e sull'id logico. */
  idx = (node_id - 1) % N_NODES;
  node_num = idx + 1;
  slot = 0;
  seq = 0;

  snprintf(client_id, BUFFER_SIZE, "prosumer-%u", node_num);
  snprintf(pub_topic, BUFFER_SIZE, "community/%u/telemetry", node_num);

  printf("avvio: node_id=%u -> idx=%u node=%u (N_NODES=%u, N_SLOTS=%u)\n",
         (unsigned)node_id, idx, node_num, (unsigned)N_NODES, (unsigned)N_SLOTS);
  printf("MQTT: client_id=%s topic=%s broker=[%s]:%u\n",
         client_id, pub_topic, broker_ip, DEFAULT_BROKER_PORT);

  /* Fase 2: attiva il server CoAP (risorse §4.2). */
  coap_activate_resource(&res_surplus, "surplus");
  coap_activate_resource(&res_soc, "soc");
  coap_activate_resource(&res_allocate, "allocate");
  coap_activate_resource(&res_source, "source");
  leds_set(LEDS_RED);   /* sorgente di default: grid */
  printf("CoAP: server attivo (/surplus /soc /allocate /source)\n");

  /* Registrazione del client presso il modulo MQTT. */
  mqtt_register(&conn, &prosumer_process, client_id, mqtt_event,
                MAX_TCP_SEGMENT_SIZE);
  state = STATE_INIT;

  etimer_set(&periodic_timer, STATE_MACHINE_PERIODIC);

  while(1) {
    PROCESS_YIELD();

    if((ev == PROCESS_EVENT_TIMER && data == &periodic_timer) ||
       ev == PROCESS_EVENT_POLL) {

      if(state == STATE_INIT) {
        if(have_connectivity()) {
          state = STATE_NET_OK;
        }
      }

      if(state == STATE_NET_OK) {
        printf("MQTT: rete pronta, mi connetto a [%s]:%u\n",
               broker_ip, DEFAULT_BROKER_PORT);
        strcpy(broker_address, broker_ip);
        mqtt_connect(&conn, broker_address, DEFAULT_BROKER_PORT,
                     MQTT_KEEP_ALIVE, MQTT_CLEAN_SESSION_ON);
        state = STATE_CONNECTING;
      }

      if(state == STATE_CONNECTED) {
        /* Una telemetria per slot: pubblica e avanza il tempo simulato. */
        if(etimer_expired(&pub_timer)) {
          if(mqtt_ready(&conn)) {
            publish_telemetry();
          } else {
            printf("MQTT: non pronto, telemetria rimandata (slot=%u)\n", slot);
          }
          slot = (slot + 1) % N_SLOTS;
          etimer_reset(&pub_timer);
        }
      }

      if(state == STATE_DISCONNECTED) {
        /* Torna a INIT: ricontrolla la connettività e riconnette. */
        state = STATE_INIT;
      }

      etimer_reset(&periodic_timer);
    }
  }

  PROCESS_END();
}
/*---------------------------------------------------------------------------*/
