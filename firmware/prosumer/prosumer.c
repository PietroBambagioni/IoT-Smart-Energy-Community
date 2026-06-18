/*
 * prosumer.c — Nodo prosumer minimo (Fase 1.3 del piano).
 *
 * Scopo di questa fase: leggere la serie PV/consumo embeddata in node_data.h,
 * avanzare di uno slot a ogni tick di timer, calcolare net = cons - gen e
 * stamparlo su serial. È la base su cui in Fase 1.4+ si aggiunge MQTT e in
 * Fase 2 il CoAP server/client.
 *
 * Mappatura nodo: il node_id di Cooja (1, 2, 3, ...) seleziona l'array dati
 *   idx = (node_id - 1) % N_NODES.
 *
 * Niente float in printf (non portabile sui mote): i valori, in kWh/slot,
 * sono convertiti in Wh/slot interi (x1000).
 *
 * Build (richiede Contiki-NG):  make TARGET=cooja
 */

#include "contiki.h"
#include "sys/node-id.h"
#include "sys/log.h"
#include "node_data.h"

#include <stdint.h>

/* --- Logging --- */
#define LOG_MODULE "prosumer"
#define LOG_LEVEL  LOG_LEVEL_INFO

/* Un nuovo slot ogni 2 s di simulazione (1 giorno ~ 96 s, periodo accelerato). */
#define SLOT_INTERVAL (CLOCK_SECOND * 2)

/* Soglia di classe in Wh/slot (== epsilon = 0.05 kWh del piano).
 * Placeholder finché in Fase 3 non arriva model.h con la decisione ML. */
#define EPS_WH 50

PROCESS(prosumer_process, "Prosumer node");
AUTOSTART_PROCESSES(&prosumer_process);

/* Classe semplice surplus/neutro/deficit a soglia (segno del net). */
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

PROCESS_THREAD(prosumer_process, ev, data)
{
  static struct etimer timer;
  static uint16_t slot;
  static uint8_t idx;

  PROCESS_BEGIN();

  idx = (uint8_t)((node_id - 1) % N_NODES);
  slot = 0;

  LOG_INFO("avvio: node_id=%u -> idx=%u (N_NODES=%u, N_SLOTS=%u)\n",
           (unsigned)node_id, (unsigned)idx,
           (unsigned)N_NODES, (unsigned)N_SLOTS);

  etimer_set(&timer, SLOT_INTERVAL);

  while(1) {
    PROCESS_WAIT_EVENT_UNTIL(etimer_expired(&timer));

    /* Dati in kWh/slot -> Wh/slot interi (x1000), così niente %f su serial. */
    int gen_wh  = (int)(gen_data[idx][slot]  * 1000.0f + 0.5f);
    int cons_wh = (int)(cons_data[idx][slot] * 1000.0f + 0.5f);
    int net_wh  = cons_wh - gen_wh;

    LOG_INFO("slot=%3u gen=%4d cons=%4d net=%5d [Wh/slot] cls=%s\n",
             (unsigned)slot, gen_wh, cons_wh, net_wh, classify(net_wh));

    slot = (uint16_t)((slot + 1) % N_SLOTS);
    etimer_reset(&timer);
  }

  PROCESS_END();
}
