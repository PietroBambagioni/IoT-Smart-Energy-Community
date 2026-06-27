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

/*---------------------------------------------------------------------------*/
/* Host della cloud/broker lato tun (= indirizzo host del tunnel tunslip6).
 * Default fd00::1; overridabile a build-time (make ... CLOUD_HOST=fd11::1)
 * quando la LAN dell'host usa gia' fd00::/64 e i nodi sono irraggiungibili. */
#ifndef CLOUD_HOST
#define CLOUD_HOST              "fd00::1"
#endif
/* Configurazione MQTT (contratto §4.1; broker Mosquitto sull'host via tun).   */
#define MQTT_BROKER_IP_ADDR     CLOUD_HOST
#define DEFAULT_BROKER_PORT     1883
#define MQTT_KEEP_ALIVE         60                 /* secondi */
#define MAX_TCP_SEGMENT_SIZE    32
#define CONFIG_IP_ADDR_STR_LEN  64
#define STATE_MACHINE_PERIODIC  (CLOCK_SECOND >> 1) /* 0.5 s: tick macchina a stati */

/* Un nuovo slot dati + una telemetria ogni 2 s di sim (1 giorno ~ 96 s). */
#define SLOT_INTERVAL           (CLOCK_SECOND * 2)

/* Fase 4 (stress: congestione di rete). Lo slot di telemetria è settabile a
 * RUNTIME dalla cloud (CLI "set-slot <ms>" → broadcast su community/slot): tutti
 * i nodi cambiano insieme il data rate (telemetria + negoziazione) → traffico
 * sincronizzato. Default = SLOT_INTERVAL (2 s); con uno slot più corto il numero
 * di messaggi al secondo cresce → congestione misurabile (latenza, PDR, #msg). */
#define SLOT_TOPIC              "community/slot"
#define SLOT_INTERVAL_MIN       (CLOCK_SECOND / 10)   /* 100 ms: floor anti-0 */

/* Fase 4 (adattivo #2 = filtering/aggregation a bordo): la cloud, sotto congestione,
 * broadcast su community/filter {"on":1} → il nodo FILTRA la telemetria a bordo:
 * (a) send-on-delta — salta lo slot se il net non è cambiato oltre FILTER_DELTA_WH
 *     dall'ultimo invio (campione ridondante), con un cap di silenzio per liveness;
 * (b) payload compatto — quando invia, manda solo {node,net,seq} invece del JSON pieno.
 * Riduce numero E byte dei messaggi → meno airtime sul canale saturo, deciso dal device.
 * {"on":0} torna alla telemetria piena ogni slot. Confronto con/senza via set-adaptive. */
#define FILTER_TOPIC            "community/filter"
#define FILTER_DELTA_WH         50    /* soglia send-on-delta (== EPS_WH): sotto = redondante */
#define FILTER_MAX_SILENCE      4     /* slot max senza inviare (liveness < failTimeout cloud) */

/* Soglia in Wh/slot (== epsilon = 0.05 kWh del piano): floor minimo della
 * quantità chiesta nella negoziazione anticipata e soglia delle notifiche
 * Observe /surplus. La DECISIONE di classe (surplus/neutro/deficit) la prende il
 * modello ML a bordo (model.h), non una soglia. */
#define EPS_WH                  50

/* Soglia di variazione del surplus (Wh) oltre la quale si notificano gli
 * observer di /surplus (Fase 2.7): evita notifiche per micro-variazioni. */
#define SURPLUS_OBS_DELTA_WH    50

/* Modello batteria (Fase 3): il nodo si auto-bilancia con la propria batteria
 * PRIMA di rivolgersi a comunità/rete (gerarchia PV→batteria→comunità→rete).
 * Capacità massima 8 kWh; lo stato di carica g_soc è la frazione [0..1]. Con il
 * mix di nodi ricco di PV (data/prepare.py) il surplus diurno è abbondante: una
 * batteria grande lo sposta sulle ore notturne → community+battery in maggioranza
 * sul grid (vedi docs/scelta_nodi_dataset.md). Tunabile. */
#define BATT_CAP_WH             8000

/* Soglia di condivisione: il nodo offre il surplus PV alla comunità solo quando
 * la batteria ha raggiunto questa riserva (sotto, tiene il surplus per sé). */
#define BATT_SHARE_SOC          0.50f


/* Capacità PV dichiarata alla registrazione (§4.1). Placeholder: la potenza di
 * picco per-nodo non è nei dati embeddati, si userà un valore reale in Fase 3. */
#define CAP_KWP_STR             "1.68"

/* Topic di registrazione (§4.1): pubblicato una volta al boot. */
#define REGISTRY_TOPIC          "community/registry"

/* Endpoint CoAP della cloud (Californium legato lato tun, §1.3): la registrazione
 * CoAP (2.5) ne specchia la /registry. Porta CoAP di default (5683). */
#define COAP_CLOUD_EP           "coap://[" CLOUD_HOST "]:5683"

/* Buffer (dimensioni come nel lab). */
#define BUFFER_SIZE             64
#define APP_BUFFER_SIZE         256

/* Vicini massimi considerati in una negoziazione (Fase 2.3): dimensione dello
 * snapshot della neighbor table. La comunità è piccola (pochi nodi). */
#define MAX_PEERS               8

/* Fase 3 — fallback P2P autonomo: slot consecutivi senza comando dalla cloud
 * (né community/<id>/status né PUT /source) dopo cui un nodo in deficit
 * rinegozia da solo. Da tarare > (control.loop_period_s / SLOT_INTERVAL). */
#define WATCHDOG_SLOTS          4

/* Fase 3 (id dinamico) — registrazione CoAP: backoff tra i retry quando la cloud
 * non risponde (silenzio+retry finché non arriva l'id) e cadenza di
 * ri-registrazione quando la cloud tace (refresh dell'indirizzo lato cloud dopo un
 * suo riavvio: l'id vive nella RAM del nodo, che non si ri-registra da solo). */
#define REGISTER_BACKOFF        (CLOCK_SECOND * 3)
#define RE_REGISTER_SLOTS       30

/* Connessione MQTT — mitigazione della congestione al join (più dongle che si
 * connettono insieme saturano il canale 802.15.4 + il BR: l'handshake TCP nasce
 * durante la tempesta e la sessione resta semi-rotta, mqtt_ready()==false anche
 * se lo stato è CONNECTED). Backoff esponenziale con jitter sul connect: i tentativi
 * si de-correlano nel tempo (come CSMA/RPL), niente handshake simultanei. La cadenza
 * cresce base*2^tentativi cappata a CAP; il JITTER casuale separa i retry sincroni. */
#define MQTT_BACKOFF_BASE       (CLOCK_SECOND * 2)
#define MQTT_BACKOFF_CAP        (CLOCK_SECOND * 30)
#define MQTT_BACKOFF_JITTER     (CLOCK_SECOND * 2)
/* Watchdog MQTT: slot consecutivi con mqtt_ready()==false in STATE_CONNECTED dopo
 * cui forziamo mqtt_disconnect → reconnect (col backoff) per sbloccare il buffer TCP
 * incastrato. Recupera un nodo già bloccato (lo staggering invece lo previene). */
#define MQTT_WATCHDOG_SLOTS     6

/* Heartbeat su seriale: una riga di stato leggibile (make login) ogni N tick
 * della macchina a stati. Stampa SEMPRE, in qualunque stato — anche bloccato in
 * INIT/CONNECTING o con MQTT non pronto — così da seriale si vede se il nodo è
 * vivo e cosa sta aspettando (diagnosi di link/alimentazione marginali). A 0.5 s
 * a tick, 12 tick ≈ 6 s. */
#define HEARTBEAT_TICKS         12

/*---------------------------------------------------------------------------*/
/* Stati del client MQTT (come nel lab Vallati). Variabili di stato globali:
 * Contiki non garantisce la consistenza delle locali tra context switch. */
static uint8_t state;
#define STATE_INIT          0   /* inizializzazione */
#define STATE_NET_OK        1   /* rete (IPv6 + default route) pronta */
#define STATE_CONNECTING    2   /* connessione al broker in corso */
#define STATE_CONNECTED     3   /* connesso: pubblica telemetria */
#define STATE_DISCONNECTED  4   /* disconnesso dal broker → riprova */
#define STATE_REGISTERING   5   /* in attesa dell'id dalla cloud (POST /registry) */

static struct mqtt_connection conn;
static const char *broker_ip = MQTT_BROKER_IP_ADDR;
static char broker_address[CONFIG_IP_ADDR_STR_LEN];
static mqtt_status_t status;

static char client_id[BUFFER_SIZE];
static char pub_topic[BUFFER_SIZE];
static char app_buffer[APP_BUFFER_SIZE];

static struct etimer periodic_timer;   /* tick macchina a stati */
static struct etimer pub_timer;        /* cadenza telemetria (g_slot_interval) */
static clock_time_t g_slot_interval = SLOT_INTERVAL;  /* slot runtime (Fase 4: CLI set-slot) */
static unsigned hb_ticks;              /* tick dall'ultimo heartbeat su seriale */

static struct etimer mqtt_backoff;     /* ritardo prima del connect (anti-congestione join) */
static bool mqtt_backoff_armed;        /* timer di backoff già armato in STATE_NET_OK */
static uint8_t mqtt_attempts;          /* tentativi di connect falliti → esponente del backoff */
static unsigned not_ready_slots;       /* slot consecutivi mqtt non pronto → watchdog */

static unsigned idx;        /* indice nei dati: 0..N_NODES-1 */
static unsigned node_num;   /* id logico assegnato dalla cloud: 1..N (0 = non assegnato) */
static unsigned slot;       /* slot temporale corrente nei dati */
static unsigned seq;        /* avanza su ogni slot VOLUTO (non soppresso dal filtro #2);
                             * buco = voluto ma non spedito = perdita reale → base del PDR */
static int last_net_wh;     /* net dell'ultima telemetria (Wh) → /surplus, telemetria */
static int g_pred_cls;      /* ultima classe prevista dal modello ML (0/1/2) → innesco decisione */
static bool registered;     /* registrazione MQTT già pubblicata (§4.1, 2.4) */
static int last_surplus_wh; /* ultimo surplus notificato via Observe (Wh, 2.7) */
static bool surplus_obs_init; /* prima notifica Observe ancora da inviare (2.7) */

/* Fase 2 (CoAP server): sorgente attiva + risorse definite in resources/. */
static const char *active_source = "grid";

/* Stato del modello batteria (vedi BATT_CAP_WH). g_net_after_wh e g_discharge_wh
 * sono ricalcolati una volta per slot da battery_dispatch(). */
static float g_soc = 0.50f;       /* stato di carica [0..1], init 50% (1000 Wh) */
static int   g_net_after_wh;      /* net residuo dopo batteria (Wh): >0 deficit, <0 surplus */
static int   g_discharge_wh;      /* Wh erogati dalla batteria nello slot (per il LED) */
static bool  g_blackout;          /* islanding + batteria scarica → LED spento */
extern coap_resource_t res_surplus, res_soc, res_allocate, res_source, res_neighbors;

/* Fase 2.3 (CoAP client): stato della negoziazione tra il main e il process
 * di negoziazione (Contiki non preserva le locali tra context switch). */
static int g_deficit_wh;        /* deficit da coprire (Wh), passato al negoziatore */
static int g_peer_surplus_wh;   /* surplus del vicino interrogato (Wh) */
static bool g_surplus_valid;    /* la GET /surplus ha avuto risposta */
static bool negotiating;        /* negoziazione in corso → niente ri-entranza */

/* Fase 4 (adattivo #2 = aggregation/filtering a bordo) + contatori negoziazione. */
static bool g_filter_on;        /* true: telemetria filtrata (send-on-delta + compatto) */
static int last_pub_net_wh;     /* net dell'ultima telemetria inviata (per send-on-delta) */
static unsigned slots_since_pub; /* slot dall'ultimo invio (cap di silenzio del filtro) */
/* Aggregazione a bordo: gen/cons accumulati a ogni slot (anche quelli soppressi dal
 * send-on-delta o non spediti); la telemetria invia la SOMMA dalla scorsa pubblicazione
 * e li azzera → energia conservata lato cloud (self_cons/import) anche con telemetria rada. */
static float g_gen_acc, g_cons_acc;
static uint32_t g_neg_tx;       /* contatore: richieste CoAP di negoziazione inviate */
static uint32_t g_neg_ok;       /* contatore: allocazioni andate a buon fine */
static bool g_allocate_ok;      /* esito dell'ultima POST /allocate (per g_neg_ok) */

/* Fase 3 — negoziazione guidata dalla cloud (community/<id>/status) + watchdog. */
static char status_topic[BUFFER_SIZE];   /* community/<id>/status (sottoscritto) */
/* Sottoscrizioni ai canali di comando della cloud. Il client MQTT di Contiki-NG
 * gestisce UNA sola SUBSCRIBE in volo (buffer di uscita singolo): vanno fatte una
 * alla volta, gated sul SUBACK (non pipelined), altrimenti le successive falliscono
 * in silenzio. E vanno RIFATTE a ogni (ri)connessione: con la clean session il
 * broker scarta le sottoscrizioni a ogni disconnessione (watchdog) → sub_index si
 * azzera su MQTT_EVENT_CONNECTED, così status/slot/coapmode si riprendono sempre. */
#define N_SUB_TOPICS 3
#define SUB_RETRY (CLOCK_SECOND * 2)     /* re-invio SUBSCRIBE se manca il SUBACK */
static uint8_t sub_index;                /* sottoscrizioni confermate da SUBACK (0..3) */
static bool sub_pending;                 /* SUBSCRIBE inviata, in attesa di SUBACK */
static struct etimer sub_timer;          /* timeout per ritentare la SUBSCRIBE */
static char g_target_addr[CONFIG_IP_ADDR_STR_LEN]; /* indirizzo IPv6 di Y (dalla cloud) */
static bool g_have_target;               /* true: negozia verso g_target_addr; false: autonoma */
static int g_status_amount_wh;           /* quantità richiesta dalla cloud (Wh) */
static int slots_since_status;           /* slot dall'ultimo comando cloud → watchdog */

/* Fase 3 (id dinamico) — id assegnato dalla cloud su POST /registry. node_num resta
 * 0 finché non arriva; l'id vive in RAM (al riavvio si ri-registra → stesso id). */
static int g_assigned_id;                /* id ricevuto nella risposta al POST /registry */
static bool g_register_ok;               /* la POST /registry ha avuto risposta con id valido */

/* Bottone (requisito "bottone E LED sui sensori") — OVERRIDE/ISLANDING manuale.
 * Una pressione del tasto utente isola il nodo: forza la sorgente a battery
 * (LED giallo), blocca i comandi /source della cloud e sospende la negoziazione
 * P2P; una seconda pressione rilascia l'override e torna al controllo cloud. */
static bool g_override;                   /* true: islanding manuale attivo */

PROCESS(prosumer_process, "Prosumer node (data + MQTT)");
PROCESS(negotiate_process, "Prosumer CoAP negotiation");
PROCESS(register_process, "Prosumer CoAP registration");
PROCESS(button_process, "Prosumer button (override/islanding)");
AUTOSTART_PROCESSES(&prosumer_process, &negotiate_process, &register_process,
                    &button_process);

/*---------------------------------------------------------------------------*/
/* net (kWh) di uno slot della serie embeddata, con wrap ciclico (la finestra
 * di N_SLOTS si ripete in simulazione). Usato dalle feature ML.              */
static float
net_at(int s)
{
  s = ((s % (int)N_SLOTS) + (int)N_SLOTS) % (int)N_SLOTS;
  return cons_data[idx][s] - gen_data[idx][s];
}
/*---------------------------------------------------------------------------*/
/* Indici di classe del modello (ordine emlearn). ML_DEFICIT innesca la decisione
 * di negoziazione anticipata (vedi ml_predict_next / main loop). */
#define ML_SURPLUS  0
#define ML_NEUTRO   1
#define ML_DEFICIT  2
/* Stringa di classe dall'indice ritornato dal modello. */
static const char *
class_name(int cls)
{
  switch(cls) {
  case ML_SURPLUS: return "surplus";
  case ML_DEFICIT: return "deficit";
  default:         return "neutro";
  }
}
/*---------------------------------------------------------------------------*/
/* Fase 3.6 — classe ML del PROSSIMO slot, DECISA A BORDO. Le feature
 * (lag1, lag48, roll6, hour, IN QUEST'ORDINE) si ricavano dai dati embeddati; il
 * modello (model.h, generato da emlearn — come il LAB 02) è valutato con
 * energy_model_predict(): solo confronti, nessuna dipendenza runtime. La
 * previsione è memorizzata in g_pred_cls: la telemetria la pubblica come `cls` e
 * la decisione di negoziazione anticipata (main loop) la usa come innesco — così
 * il valore pubblicato e quello che muove il comportamento sono lo STESSO. */
static int
ml_predict_next(void)
{
  int p = (int)slot + 1;                 /* slot da prevedere */
  float feat[4];
  feat[0] = net_at(p - 1);               /* lag1  */
  feat[1] = net_at(p - 48);              /* lag48 */
  feat[2] = (net_at(p - 1) + net_at(p - 2) + net_at(p - 3) +
             net_at(p - 4) + net_at(p - 5) + net_at(p - 6)) / 6.0f;  /* roll6 */
  feat[3] = (float)((p % 48) / 2);       /* hour [0..23] */
  g_pred_cls = energy_model_predict(feat, 4);
  return g_pred_cls;
}
/* Stringa della classe prevista (per la telemetria); aggiorna g_pred_cls. */
static const char *
ml_class_next(void)
{
  return class_name(ml_predict_next());
}
/* Stima della magnitudine del deficit PREVISTO (Wh) per il prossimo slot, dalla
 * feature lag48 (net alla stessa mezz'ora di ieri): è un proxy on-board della
 * PREVISIONE, non il dato misurato. Floor a EPS_WH (il modello prevede deficit →
 * si chiede almeno la soglia). Usata quando la decisione ML innesca la
 * negoziazione anticipata. */
static int
forecast_deficit_wh(void)
{
  float lag48 = net_at((int)slot + 1 - 48);
  int wh = (int)(lag48 * 1000.0f + (lag48 >= 0.0f ? 0.5f : -0.5f));
  return wh < EPS_WH ? EPS_WH : wh;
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
/* Inverso di fmt_kwh: converte "S.mmm" (kWh) in Wh interi (milli-kWh). Tollera
 * payload non terminato da '\0' (usa len) e ferma ai 3 decimali. */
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
    frac *= 10;   /* normalizza a millesimi (es. "0.5" → 500 Wh) */
  }
  return sign * (intpart * 1000 + frac);
}
/*---------------------------------------------------------------------------*/
/* API per le risorse CoAP (Fase 2): leggono/aggiornano lo stato del nodo. */
void
prosumer_surplus_str(char *buf, int len)
{
  /* Surplus RESIDUO dopo la batteria (>0 offre, <0 chiede): il nodo offre ai
   * peer solo ciò che resta dopo aver caricato la propria batteria. In islanding
   * il nodo è isolato dalla comunità: non offre né chiede → presenta 0. */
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
/* Giallo (sorgente = batteria). Verificato sul campo sui dongle nRF52840:
 * l'accensione che dà il giallo è leds_single_on(LEDS_YELLOW). A differenza di
 * leds_set, leds_single_on NON spegne gli altri LED → pulisco prima con
 * leds_off(LEDS_ALL). Portabile su cooja (LEDS_YELLOW è l'indice del LED giallo). */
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
    return 0;   /* sorgente non valida */
  }
  slots_since_status = 0;   /* la cloud ha comandato la sorgente → watchdog azzerato (Fase 3) */
  printf("CoAP /source: sorgente=%s -> LED\n", active_source);
  return 1;
}
void
prosumer_on_allocate(const char *from, const char *to, const char *amount)
{
  printf("CoAP /allocate: from=%s to=%s amount=%s kWh\n", from, to, amount);
}
/* Override manuale (bottone) attivo? Letto da res-source.c per rifiutare i
 * comandi /source della cloud mentre il nodo è islanded. */
bool
prosumer_override_active(void)
{
  return g_override;
}
/* LED secondo la sorgente effettiva, ricalcolato a ogni slot (e a ogni toggle del
 * bottone). Regole:
 *  - islanding (g_override): GIALLO se la batteria regge il carico, SPENTO se è
 *    scarica e il deficit resta scoperto (blackout/load-shedding). Mai verde/rosso:
 *    il nodo è isolato da comunità e rete. Se il PV ricarica la batteria, torna
 *    giallo da solo (opzione A).
 *  - normale: GIALLO se la batteria copre tutto da sola (cloud silente); altrimenti
 *    il LED lo decide il PUT /source della cloud (verde=comunità / rosso=rete) e qui
 *    non si tocca. */
static void
update_source_led(void)
{
  if(g_override) {
    if(g_net_after_wh > 0) {            /* batteria scarica: carico non coperto */
      if(!g_blackout) {
        printf("ISLANDING: batteria esaurita, carico non coperto (LED off)\n");
        g_blackout = true;
      }
      active_source = "battery";
      leds_off(LEDS_ALL);
    } else {                            /* batteria regge il carico */
      if(g_blackout) {
        printf("ISLANDING: batteria di nuovo carica (LED giallo)\n");
        g_blackout = false;
      }
      active_source = "battery";
      led_yellow();
    }
  } else if(g_net_after_wh == 0 && g_discharge_wh > 0) {
    active_source = "battery";          /* la batteria ha coperto tutto il deficit */
    led_yellow();
  }
  /* else (normale, residuo ≠ 0): LED lasciato al PUT /source del cloud. */
}
/*---------------------------------------------------------------------------*/
/* Commuta l'islanding (chiamata dal button_process alla pressione del tasto
 * utente). È un toggle a scatto: una pressione entra, la successiva esce — non va
 * tenuto premuto. ON: il nodo si scollega da comunità e rete e gira sulla propria
 * batteria (le guardie !g_override sospendono la P2P e res-source rifiuta il
 * /source della cloud con 5.03); il LED lo decide update_source_led (giallo o
 * spento). OFF: riconnesso, grid come backstop finché la cloud non lo serve dalla
 * comunità. */
static void
toggle_override(void)
{
  g_override = !g_override;
  g_blackout = false;
  if(g_override) {
    printf("ISLANDING ON: scollegato da comunità e rete, autonomo su PV+batteria\n");
    update_source_led();   /* giallo se la batteria regge, spento se scarica */
  } else {
    active_source = "grid";
    leds_set(LEDS_RED);    /* riconnesso: grid backstop, poi la cloud può servire dalla comunità */
    printf("ISLANDING OFF: riconnesso (grid backstop; la cloud può servire dalla comunità)\n");
  }
}
/*---------------------------------------------------------------------------*/
/* Nome leggibile dello stato MQTT (per l'heartbeat su seriale).              */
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
/* Giorno/notte per orologio: l'ora del giorno deriva dallo slot (48 slot/giorno,
 * 2 slot/ora, come la feature ML 'hour'). Giorno = 06:00–20:00. */
static bool
is_daytime(void)
{
  unsigned hour = (slot % 48) / 2;
  return hour >= 6 && hour < 20;
}
/*---------------------------------------------------------------------------*/
/* Dispacciamento batteria — una volta per slot, PRIMA della telemetria e prima
 * che /surplus venga letta. Gerarchia PV→batteria→residuo: in surplus carica la
 * batteria (offre alla comunità solo il residuo), in deficit la scarica (chiede
 * solo il residuo che non copre). Aggiorna g_soc, g_net_after_wh, g_discharge_wh
 * e il LED. Le feature ML restano sulla serie grezza (net_at): la batteria è un
 * livello di controllo a valle, non tocca la previsione. */
static void
battery_dispatch(void)
{
  float gen = gen_data[idx][slot];
  float cons = cons_data[idx][slot];
  g_gen_acc += gen;     /* aggregazione a bordo: somma dalla scorsa pubblicazione */
  g_cons_acc += cons;
  float raw = cons - gen;
  int raw_wh = (int)(raw * 1000.0f + (raw >= 0.0f ? 0.5f : -0.5f));

  if(raw_wh < 0) {                       /* surplus PV */
    /* Riserva: carica la batteria fino a BATT_SHARE_SOC (50%); il surplus OLTRE
     * la riserva è offerto alla comunità (g_net_after_wh < 0). Così il nodo
     * condivide solo con batteria ≥ 50% → più scambio P2P e LED più dinamici,
     * con la batteria come sorgente primaria (meno rete). */
    int reserve_wh = (int)((BATT_SHARE_SOC - g_soc) * BATT_CAP_WH);
    int charge = 0;
    if(reserve_wh > 0) {                 /* sotto la riserva: carica verso il 50% */
      int surplus = -raw_wh;
      charge = (surplus < reserve_wh) ? surplus : reserve_wh;
      g_soc += (float)charge / BATT_CAP_WH;
    }
    g_net_after_wh = raw_wh + charge;    /* ≤ 0: surplus residuo OFFERTO alla comunità */
    g_discharge_wh = 0;
  } else {                               /* deficit → scarica */
    int avail = (int)(g_soc * BATT_CAP_WH);
    int discharge = (raw_wh < avail) ? raw_wh : avail;
    g_soc -= (float)discharge / BATT_CAP_WH;
    g_net_after_wh = raw_wh - discharge; /* ≥ 0: deficit residuo da chiedere */
    g_discharge_wh = discharge;
  }
  if(g_soc < 0.0f) { g_soc = 0.0f; }
  if(g_soc > 1.0f) { g_soc = 1.0f; }

  update_source_led();
}
/*---------------------------------------------------------------------------*/
/* Costruisce e pubblica la telemetria dello slot corrente (JSON, §4.1).      */
static void
publish_telemetry(void)
{
  char s_net[16], s_gen[16], s_cons[16];

  /* gen/cons = SOMMA aggregata dalla scorsa pubblicazione (battery_dispatch li accumula
   * a ogni slot). Inviati sempre, anche nel payload compatto, così la cloud ricostruisce
   * self_cons/import senza perdere energia con la telemetria rada (send-on-delta). */
  fmt_kwh(s_gen, sizeof(s_gen), g_gen_acc);
  fmt_kwh(s_cons, sizeof(s_cons), g_cons_acc);
  /* net riportato = residuo dopo batteria (battery_dispatch è già girato in questo
   * slot): è il net-load realmente presentato a comunità/rete (istantaneo, per il matching).
   * In islanding il nodo è isolato: presenta net=0 (neutro) così la cloud non lo
   * abbina come donatore/richiedente. Il LED usa invece il residuo reale (blackout). */
  int net_ext = g_override ? 0 : g_net_after_wh;
  last_net_wh = net_ext;   /* per l'innesco/quantità della negoziazione */

  fmt_kwh(s_net, sizeof(s_net), net_ext / 1000.0f);

  int len;
  if(g_filter_on) {
    /* Adattivo #2: payload COMPATTO — campi essenziali (node, gen/cons aggregati, net,
     * seq) + contatori negoziazione. Si lasciano fuori ts/soc/cls/day → meno byte.
     * gen/cons restano (aggregati) per non azzerare self_cons/import lato cloud. */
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
  g_gen_acc = 0.0f;   /* finestra di aggregazione chiusa: riparte dal prossimo slot */
  g_cons_acc = 0.0f;

  if(len <= 0 || len >= APP_BUFFER_SIZE) {
    printf("MQTT: payload troppo lungo, telemetria saltata (slot=%u)\n", slot);
    return;
  }

  status = mqtt_publish(&conn, NULL, pub_topic,
                        (uint8_t *)app_buffer, len,
                        MQTT_QOS_LEVEL_0, MQTT_RETAIN_OFF);

  if(status == MQTT_STATUS_OUT_QUEUE_FULL) {
    /* seq è già avanzato per questo slot (vedi loop): il messaggio non parte e il
     * cloud vedrà un buco nella sequenza → conteggiato come perso (PDR scende). */
    printf("MQTT: coda di invio piena, telemetria saltata (seq=%u)\n", seq);
    return;
  }

  printf("MQTT pub %s -> %s\n", pub_topic, app_buffer);
}
/*---------------------------------------------------------------------------*/
/* Payload di registrazione (§4.1): condiviso da MQTT (2.4) e CoAP (2.5). */
static int
build_registry_json(char *buf, int len)
{
  return snprintf(buf, len,
                  "{\"node\":%u,\"type\":\"prosumer\",\"cap_kwp\":%s,"
                  "\"res\":[\"/surplus\",\"/soc\",\"/allocate\",\"/source\"],"
                  "\"proto\":[\"mqtt\",\"coap\"]}",
                  node_num, CAP_KWP_STR);
}
/*---------------------------------------------------------------------------*/
/* Fase 3 (id dinamico) — adotta l'id assegnato dalla cloud: configura id logico,
 * indice della serie dati e i topic. Chiamata da register_process alla prima
 * risposta valida (idx con guardia % N_NODES: anti out-of-bounds se i nodi
 * superano le serie embeddate). */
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
/*---------------------------------------------------------------------------*/
/* Observe /surplus (Fase 2.7): notifica gli observer solo se il surplus dello
 * slot corrente varia oltre soglia rispetto all'ultimo notificato (push-on-delta,
 * indipendente da MQTT). res_surplus.trigger() richiama res_event_handler. */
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
    return;   /* variazione sotto soglia: niente notifica */
  }
  last_surplus_wh = surplus_wh;
  surplus_obs_init = true;
  res_surplus.trigger();
  printf("CoAP /surplus: notify observers (surplus=%d Wh)\n", surplus_wh);
}
/*---------------------------------------------------------------------------*/
/* Registrazione dinamica MQTT (§4.1, Fase 2.4): pubblicata una volta al boot. */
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
/*---------------------------------------------------------------------------*/
/* Handler della risposta a GET /surplus (CoAP client, 2.3).                  */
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
/*---------------------------------------------------------------------------*/
/* Handler della risposta a POST /allocate (CoAP client, 2.3).                */
static void
client_allocate_handler(coap_message_t *response)
{
  g_allocate_ok = false;
  if(response == NULL) {
    /* In NON non c'è ritrasmissione: il timeout è atteso/più frequente sotto carico. */
    printf("CoAP client: POST /allocate -> timeout\n");
    return;
  }
  g_allocate_ok = (response->code >> 5) == 2;   /* classe 2.xx = successo */
  printf("CoAP client: POST /allocate -> %u.%02u\n",
         response->code >> 5, response->code & 0x1f);
}
/*---------------------------------------------------------------------------*/
/* Handler della risposta a POST /registry verso la cloud (CoAP client, 2.5).  */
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
  /* La cloud ritorna l'id assegnato come decimale nel body (text/plain). */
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
/*---------------------------------------------------------------------------*/
/* Fase 2.3 (fix neighbor table RPL) — costruisce l'endpoint CoAP GLOBALE di un
 * vicino a partire dal suo indirizzo nella neighbor table: prefisso /64 LOCALE
 * + IID del vicino (byte 8..15). Portabile: l'IID è lo stesso in link-local
 * (fe80::IID) e in globale (SLAAC), quindi vale anche sui dongle nRF52840 (dove
 * l'IID deriva dall'EUI-64) senza alcuna convenzione di indirizzo Cooja.
 * false se la rete non è pronta o se l'indirizzo coincide con questo nodo. */
static bool
peer_global_from_nbr(coap_endpoint_t *ep, const uip_ipaddr_t *nbr_addr)
{
  uip_ds6_addr_t *me = uip_ds6_get_global(ADDR_PREFERRED);
  if(me == NULL) {
    return false;
  }
  uip_ipaddr_copy(&ep->ipaddr, &me->ipaddr);        /* mio prefisso (+ mio IID) */
  memcpy(&ep->ipaddr.u8[8], &nbr_addr->u8[8], 8);   /* sovrascrivo l'IID col vicino */
  if(uip_ipaddr_cmp(&ep->ipaddr, &me->ipaddr)) {
    return false;                                   /* sono io: salta */
  }
  ep->port = UIP_HTONS(COAP_DEFAULT_PORT);
  ep->secure = false;
  return true;
}
/*---------------------------------------------------------------------------*/
/* Cerca `needle` nei primi `len` byte di `p` e ritorna il puntatore subito DOPO
 * la prima occorrenza, o NULL. Parser minimale: il payload status è piccolo. */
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
/*---------------------------------------------------------------------------*/
/* Fase 3 — parse del payload community/<id>/status (§4.1):
 * {"get_from":Y,"get_from_addr":"fd00::..","amount":0.200,"source":"community"}.
 * Riempie g_target_addr e g_status_amount_wh; ritorna false se manca l'indirizzo
 * del donatore (allora il nodo lascia decidere al watchdog). */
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
    return false;   /* indirizzo vuoto: donatore sconosciuto lato cloud */
  }
  am = find_after(p, len, "\"amount\":");
  if(am != NULL) {
    g_status_amount_wh = parse_kwh_wh(am, len - (int)(am - p));
  }
  return true;
}
/*---------------------------------------------------------------------------*/
/* Fase 4 (congestione) — parse di community/slot: {"slot_ms":N}. Imposta
 * g_slot_interval (con floor SLOT_INTERVAL_MIN) e ritorna true se valido. */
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
/*---------------------------------------------------------------------------*/
/* Ritardo prima del prossimo tentativo di connect: base*2^tentativi cappato a CAP,
 * più un jitter che de-correla i retry simultanei. node_id (EUI-64, distinto per
 * dongle) è mescolato nel jitter così nodi diversi scelgono offset diversi anche
 * se il PRNG di Contiki parte dallo stesso seme. */
static clock_time_t
mqtt_backoff_delay(void)
{
  uint32_t mult = (mqtt_attempts < 4) ? (1u << mqtt_attempts) : 16u; /* cap esponente a 2^4 */
  clock_time_t d = MQTT_BACKOFF_BASE * mult;
  if(d > MQTT_BACKOFF_CAP) {
    d = MQTT_BACKOFF_CAP;
  }
  return d + ((random_rand() + node_id) % (MQTT_BACKOFF_JITTER + 1));
}
/*---------------------------------------------------------------------------*/
/* Topic da sottoscrivere, in ordine. Indicizzato da sub_index (vedi loop). Il
 * primo è per-nodo (status), gli altri due broadcast (data rate #1, filtering #2). */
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
/*---------------------------------------------------------------------------*/
/* Handler eventi MQTT (invocato dal core in modo asincrono).                 */
static void
mqtt_event(struct mqtt_connection *m, mqtt_event_t event, void *data)
{
  switch(event) {
  case MQTT_EVENT_CONNECTED:
    printf("MQTT: connesso al broker\n");
    state = STATE_CONNECTED;
    mqtt_attempts = 0;        /* connessione riuscita → azzera il backoff */
    not_ready_slots = 0;      /* riparte pulito il conteggio del watchdog */
    sub_index = 0;            /* clean session: ri-sottoscrivi tutto da capo */
    sub_pending = false;
    etimer_set(&pub_timer, g_slot_interval);   /* avvia la cadenza di telemetria */
    break;

  case MQTT_EVENT_DISCONNECTED:
    printf("MQTT: disconnesso dal broker → riprovo\n");
    state = STATE_DISCONNECTED;
    process_poll(&prosumer_process);
    break;

  case MQTT_EVENT_PUBLISH: {
    /* Fase 3 — comando della cloud su community/<id>/status: il nodo è
     * esecutore-client e contatta il donatore indicato (GET /surplus + POST
     * /allocate). Reagisce solo al PROPRIO topic di status. */
    struct mqtt_message *msg = (struct mqtt_message *)data;
    if(msg != NULL && strcmp(msg->topic, SLOT_TOPIC) == 0) {
      /* Fase 4 — la cloud cambia il data rate (stress congestione). Applica il
       * nuovo slot e riarma subito il timer di telemetria sul nuovo valore. */
      if(apply_slot_config((const char *)msg->payload_chunk,
                           (int)msg->payload_length)) {
        printf("SLOT: nuovo intervallo telemetria = %lu tick (%lu/s CLOCK)\n",
               (unsigned long)g_slot_interval, (unsigned long)CLOCK_SECOND);
        etimer_set(&pub_timer, g_slot_interval);
      }
      break;
    }
    if(msg != NULL && strcmp(msg->topic, FILTER_TOPIC) == 0) {
      /* Fase 4 (adattivo #2 = filtering a bordo): {"on":1} → telemetria filtrata
       * (send-on-delta + payload compatto); {"on":0} → telemetria piena. */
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
      slots_since_status = 0;   /* la cloud è viva → resetta il watchdog */
      if(parse_status((const char *)msg->payload_chunk, (int)msg->payload_length)
         && !negotiating && !g_override) {
        g_have_target = true;   /* negozia verso l'indirizzo indicato */
        g_deficit_wh = g_status_amount_wh > 0 ? g_status_amount_wh : last_net_wh;
        negotiating = true;
        printf("MQTT status: contatta %s per %d Wh\n", g_target_addr, g_deficit_wh);
        process_poll(&negotiate_process);
      }
    }
    break;
  }

  case MQTT_EVENT_SUBACK:
    if(sub_pending) {        /* SUBACK ricevuto → sottoscrizione confermata, vai avanti */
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
/*---------------------------------------------------------------------------*/
PROCESS_THREAD(prosumer_process, ev, data)
{
  PROCESS_BEGIN();

  slot = 0;
  seq = 0;
  node_num = 0;   /* id non ancora assegnato: lo dà la cloud (POST /registry) */

  /* Fase 2: attiva il server CoAP (risorse §4.2). Le risorse leggono idx (0 di
   * default) finché non arriva l'id; nessuno le interroga prima della registrazione. */
  coap_activate_resource(&res_surplus, "surplus");
  coap_activate_resource(&res_soc, "soc");
  coap_activate_resource(&res_allocate, "allocate");
  coap_activate_resource(&res_source, "source");
  coap_activate_resource(&res_neighbors, "neighbors");
  leds_set(LEDS_RED);   /* sorgente di default: grid */
  printf("CoAP: server attivo (/surplus /soc /allocate /source /neighbors)\n");
  printf("avvio: in attesa dell'id dalla cloud (N_NODES=%u, N_SLOTS=%u)\n",
         (unsigned)N_NODES, (unsigned)N_SLOTS);

  state = STATE_INIT;
  etimer_set(&periodic_timer, STATE_MACHINE_PERIODIC);

  while(1) {
    PROCESS_YIELD();

    if((ev == PROCESS_EVENT_TIMER && data == &periodic_timer) ||
       ev == PROCESS_EVENT_POLL) {

      /* Heartbeat su seriale: stampa SEMPRE (qualunque stato), così da make login
       * si vede se il nodo è vivo e cosa sta aspettando. Solo sul tick del timer
       * (non sui poll) per cadenza costante. */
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
            /* Fase 3 (id dinamico): prima l'id dalla cloud (CoAP), POI MQTT. Il nodo
             * resta in silenzio finché register_process non glielo assegna. */
            printf("rete pronta: chiedo l'id alla cloud (%s)\n", COAP_CLOUD_EP);
            process_poll(&register_process);
            state = STATE_REGISTERING;
          } else {
            state = STATE_NET_OK;   /* reconnect: id già in RAM, salta la registrazione */
          }
        }
      }

      if(state == STATE_REGISTERING) {
        /* register_process adotta l'identità e ci sveglia: quando node_num è
         * assegnato, registra il client MQTT (una volta) e procedi a connetterti. */
        if(node_num != 0) {
          mqtt_register(&conn, &prosumer_process, client_id, mqtt_event,
                        MAX_TCP_SEGMENT_SIZE);
          printf("MQTT: client_id=%s topic=%s broker=[%s]:%u\n",
                 client_id, pub_topic, broker_ip, DEFAULT_BROKER_PORT);
          state = STATE_NET_OK;
        }
      }

      if(state == STATE_NET_OK) {
        /* Connect ritardato da backoff+jitter: evita gli handshake TCP simultanei
         * che, sotto la tempesta di join, lasciano la sessione semi-rotta. */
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
        /* Registrazione MQTT — secondo canale (requisito "entrambi i protocolli"):
         * l'id è già stato assegnato via CoAP prima di MQTT. Una volta sola. */
        if(!registered && mqtt_ready(&conn)) {
          publish_registry();
        }
        /* Sottoscrizione ai canali di comando della cloud (status/slot/coapmode),
         * una alla volta e CONFERMATA dal SUBACK: avanza sub_index solo in
         * MQTT_EVENT_SUBACK. Se il SUBACK non arriva entro SUB_RETRY (perso sulla
         * mesh marginale), ritenta lo stesso topic → niente sottoscrizioni "fantasma"
         * mai confermate. Si rifà tutto da capo a ogni CONNECTED (clean session). */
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
            sub_pending = false;   /* SUBACK non arrivato: ritenta lo stesso topic */
          }
        }
        /* Una telemetria per slot: pubblica e avanza il tempo simulato. */
        if(etimer_expired(&pub_timer)) {
          /* Dispacciamento batteria per lo slot: aggiorna soc/residuo/LED prima
           * della telemetria e delle query /surplus. Gira anche se MQTT non è
           * pronto (la batteria e il server CoAP sono indipendenti dal broker). */
          battery_dispatch();
          /* Adattivo #2 (filtering a bordo): in modalità filtro pubblica solo se il
           * net è cambiato oltre soglia (send-on-delta) o è scaduto il cap di silenzio
           * (liveness, < failTimeout cloud), altrimenti SOPPRIME lo slot. seq avanza
           * solo sugli slot "voluti": uno soppresso dal filtro non crea buco (non è
           * perdita); uno voluto ma non spedito per congestione sì → il PDR distingue
           * il filtro intenzionale dalla perdita reale. */
          int net_now = g_override ? 0 : g_net_after_wh;
          int dnet = net_now - last_pub_net_wh;
          if(dnet < 0) { dnet = -dnet; }
          bool want_pub = !g_filter_on || dnet >= FILTER_DELTA_WH
                          || slots_since_pub >= FILTER_MAX_SILENCE;
          if(!want_pub) {
            slots_since_pub++;   /* slot soppresso dal filtro: niente seq, niente buco */
          } else {
            seq++;
            slots_since_pub = 0;
            last_pub_net_wh = net_now;
            if(mqtt_ready(&conn)) {
              not_ready_slots = 0;   /* buffer TCP sano: azzera il watchdog */
              publish_telemetry();   /* aggiorna anche g_pred_cls (previsione ML) */
              /* Fase 3 — la negoziazione è guidata dalla cloud (community/<id>/status,
               * gestito in mqtt_event). Regime AUTONOMO (cloud silente da WATCHDOG_SLOTS):
               * la DECISIONE di negoziare è presa DALL'ML A BORDO, non dal dato misurato.
               * Se il modello PREVEDE deficit per il prossimo slot (g_pred_cls==ML_DEFICIT),
               * il nodo cerca un donatore IN ANTICIPO, prima che il deficit si manifesti
               * (requisito di bando: "forecasting some metrics and making a decision …
               * directly on the IoT device"). Senza l'ML il nodo non avrebbe questo
               * innesco: la previsione muove davvero il comportamento. La quantità è
               * stimata dalla previsione (forecast_deficit_wh, da lag48), non dalla misura. */
              slots_since_status++;
              /* La batteria copre per prima: negozia solo se il deficit PREVISTO
               * supera la carica disponibile, e chiede unicamente il residuo. */
              int avail_wh = (int)(g_soc * BATT_CAP_WH);
              int forecast_wh = forecast_deficit_wh();
              /* Sotto congestione (adattivo #2 = filter attivo) si SPEGNE lo sweep P2P
               * autonomo (!g_filter_on): interrogare i vicini ogni slot floda un canale
               * già saturo e quasi mai trova un donatore. Il nodo cade sul backstop normale
               * (batteria/griglia via update_source_led / PUT cloud); la cloud-directed
               * (community/<id>/status) resta attiva e può comunque servire dalla comunità. */
              if(g_pred_cls == ML_DEFICIT && forecast_wh > avail_wh &&
                 !negotiating && !g_override && !g_filter_on &&
                 slots_since_status > WATCHDOG_SLOTS) {
                g_deficit_wh = forecast_wh - avail_wh;   /* solo ciò che la batteria non copre */
                g_have_target = false;   /* modalità autonoma (neighbor table) */
                negotiating = true;
                printf("ML: previsto deficit prossimo slot -> negoziazione anticipata "
                       "(%d Wh residui, batteria %d Wh, cloud silente da %d slot)\n",
                       g_deficit_wh, avail_wh, slots_since_status);
                process_poll(&negotiate_process);
              }
              /* Ri-registrazione se la cloud tace a lungo: l'id vive nella RAM del nodo,
               * ma la cloud al riavvio perde la mappa id→indirizzo → re-POST /registry
               * la rinfresca (stesso id, idempotente). */
              if((slots_since_status % RE_REGISTER_SLOTS) == 0) {
                printf("re-registrazione: cloud silente da %d slot\n", slots_since_status);
                process_poll(&register_process);
              }
            } else {
              printf("MQTT: non pronto, telemetria rimandata (slot=%u)\n", slot);
              /* Watchdog: se il buffer TCP resta incastrato (CONNECTED ma non pronto)
               * per troppi slot, forza disconnect → reconnect (col backoff) per sbloccarlo. */
              if(++not_ready_slots >= MQTT_WATCHDOG_SLOTS) {
                printf("MQTT watchdog: %u slot non pronto -> disconnetto e riconnetto\n",
                       not_ready_slots);
                not_ready_slots = 0;
                mqtt_disconnect(&conn);
              }
            }
          }   /* fine ramo want_pub (slot voluto) */
          /* 2.7: notifica push agli observer di /surplus (indipendente da MQTT). */
          notify_surplus_observers();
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
/* Fase 3 — CoAP client di negoziazione, in DUE modalità (svegliato da
 * process_poll):
 *   - cloud-directed (g_have_target=true): contatta l'indirizzo del donatore
 *     indicato dalla cloud in community/<id>/status;
 *   - fallback autonomo (g_have_target=false, logica 2.3): se la cloud tace
 *     (watchdog), itera la neighbor table RPL e cerca un donatore tra i vicini.
 * In entrambi i casi: GET /surplus (CON) e, al primo con surplus>0, POST
 * /allocate (CON, min(deficit,surplus)). Buffer in static: i protothread non
 * preservano lo stack tra i COAP_BLOCKING_REQUEST. */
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
      /* Cloud-directed: un solo peer, l'indirizzo indicato dalla cloud. */
      snprintf(target_uri, sizeof(target_uri), "coap://[%s]", g_target_addr);
      if(coap_endpoint_parse(target_uri, strlen(target_uri), &peers[0]) != 0) {
        npeers = 1;
        printf("CoAP client (cloud-directed): deficit %d Wh -> contatto %s\n",
               g_deficit_wh, g_target_addr);
      } else {
        printf("CoAP client: indirizzo target non valido (%s)\n", g_target_addr);
      }
    } else {
      /* Fallback autonomo (2.3): snapshot della neighbor table RPL, saltando il
       * default router (BR/parent). Snapshot PRIMA delle richieste bloccanti
       * (COAP_BLOCKING_REQUEST cede il controllo → niente iteratore vivo). */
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

    /* Interroga i peer e alloca dal primo donatore con surplus (comune). */
    done = false;
    for(pi = 0; pi < npeers && !done; pi++) {
      coap_endpoint_snprint(ep_str, sizeof(ep_str), &peers[pi]);

      coap_init_message(request, COAP_TYPE_CON, COAP_GET, 0);
      coap_set_header_uri_path(request, "/surplus");
      g_neg_tx++;   /* Fase 4: messaggio di negoziazione inviato */
      printf("CoAP client: GET %s/surplus\n", ep_str);
      COAP_BLOCKING_REQUEST(&peers[pi], request, client_surplus_handler);

      if(!g_surplus_valid || g_peer_surplus_wh <= 0) {
        continue;   /* donatore assente o senza surplus: prova il prossimo */
      }

      /* Richiedo min(deficit, surplus) al donatore. `from` = ultimo byte dell'IID
       * del donatore (in Cooja == id logico; su HW etichetta stabile — il donatore
       * è comunque individuato dall'indirizzo a cui spedisco). */
      amount_wh = g_peer_surplus_wh < g_deficit_wh ? g_peer_surplus_wh
                                                   : g_deficit_wh;
      fmt_kwh(s_amount, sizeof(s_amount), amount_wh / 1000.0f);
      peer_label = peers[pi].ipaddr.u8[15];
      blen = snprintf(body, sizeof(body), "from=%u&to=%u&amount=%s",
                      peer_label, node_num, s_amount);
      coap_init_message(request, COAP_TYPE_CON, COAP_POST, 0);
      coap_set_header_uri_path(request, "/allocate");
      coap_set_payload(request, (uint8_t *)body, blen);
      g_neg_tx++;   /* Fase 4: messaggio di negoziazione inviato */
      printf("CoAP client: POST %s/allocate  %s\n", ep_str, body);
      COAP_BLOCKING_REQUEST(&peers[pi], request, client_allocate_handler);
      if(g_allocate_ok) {
        g_neg_ok++;   /* Fase 4: allocazione confermata */
      }
      done = true;   /* allocazione richiesta: negoziazione conclusa */
    }

    if(!done) {
      printf("CoAP client: nessun donatore con surplus -> deficit a carico rete\n");
    }
    g_have_target = false;   /* consuma l'eventuale target cloud-directed */
    negotiating = false;
  }

  PROCESS_END();
}
/*---------------------------------------------------------------------------*/
/* Fase 2.5 — registrazione CoAP: il nodo fa da CLIENT verso la cloud con
 * POST /registry (CON), specchiando il payload §4.1 della registrazione MQTT.
 * One-shot al boot (svegliato da process_poll quando la rete è pronta). */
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

    /* Silenzio + retry finché non arriva l'id (o, se già assegnato, è un refresh
     * dell'indirizzo lato cloud). Process separato: i COAP_BLOCKING_REQUEST cedono
     * il controllo, ma bloccano solo questo protothread, non la macchina a stati. */
    while(1) {
      blen = build_registry_json(body, sizeof(body));
      coap_init_message(request, COAP_TYPE_CON, COAP_POST, 0);
      coap_set_header_uri_path(request, "/registry");
      coap_set_payload(request, (uint8_t *)body, blen);
      printf("CoAP register: POST %s/registry  %s\n", COAP_CLOUD_EP, body);
      COAP_BLOCKING_REQUEST(&cloud_ep, request, client_register_handler);

      if(g_register_ok) {
        if(node_num == 0) {
          /* Primo assegnamento: adotta l'identità e sblocca il main per MQTT. */
          adopt_identity(g_assigned_id);
          process_poll(&prosumer_process);
        }
        break;   /* id ottenuto/confermato: torna in attesa di un nuovo poll */
      }
      /* Cloud non raggiungibile: backoff e riprova (il nodo resta in silenzio). */
      etimer_set(&backoff, REGISTER_BACKOFF);
      PROCESS_WAIT_EVENT_UNTIL(ev == PROCESS_EVENT_TIMER && data == &backoff);
    }
  }

  PROCESS_END();
}
/*---------------------------------------------------------------------------*/
/* Bottone — process dedicato, stile del lab dei prof (file_prof/Righetti,
 * "IOT_Lab_2", esempio button_hal): reagisce agli eventi del button-hal
 * (pressione, rilascio, periodico mentre è tenuto premuto). Il tasto UTENTE è
 * l'override/islanding del nodo: ogni pressione commuta l'override ON/OFF.
 * Process separato (come negotiate/register): non tocca la macchina a stati
 * MQTT; gli eventi del button-hal sono consegnati a tutti i process, ma gli
 * altri filtrano su TIMER/POLL e li ignorano. */
PROCESS_THREAD(button_process, ev, data)
{
  PROCESS_BEGIN();

  printf("BUTTON: process attivo (tasto utente = override/islanding)\n");

  while(1) {
    PROCESS_WAIT_EVENT();

    if(ev == button_hal_press_event) {
      button_hal_button_t *btn = (button_hal_button_t *)data;
      printf("BUTTON: press (%s)\n", BUTTON_HAL_GET_DESCRIPTION(btn));
      /* Toggle a scatto sulla pressione: un click commuta l'islanding (non va
       * tenuto premuto), il successivo lo disattiva. Release/periodic sono solo
       * diagnostici. */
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
/*---------------------------------------------------------------------------*/
