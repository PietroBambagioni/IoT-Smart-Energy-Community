/*
 * prosumer.c — Nodo prosumer minimo (Fase 1.3 del piano).
 *
 * Legge la serie PV/consumo embeddata in node_data.h, avanza di uno slot a
 * ogni tick di etimer, calcola net = cons - gen e lo stampa su seriale.
 * Base per MQTT (Fase 1.4) e CoAP (Fase 2).
 *
 * Stile allineato ai lab dei prof (file_prof/Righetti, Lab 3):
 *   - struttura process: PROCESS / AUTOSTART_PROCESSES / PROCESS_THREAD;
 *   - temporizzazione con etimer (sys/etimer.h): etimer_set + etimer_expired +
 *     etimer_reset, come nell'esempio del lab;
 *   - output su seriale con printf (stdio.h), come nei lab.
 *
 * I dati sono in kWh/slot: si stampano in Wh interi (x1000) per evitare il
 * printf di float (non mostrato dai prof e non portabile sui mote).
 *
 * Build (Contiki-NG):  make TARGET=cooja
 */

#include "contiki.h"
#include "sys/etimer.h"
#include "sys/node-id.h"
#include <stdio.h>

#include "node_data.h"

/* Un nuovo slot ogni 2 s di simulazione (1 giorno ~ 96 s, periodo accelerato). */
#define SLOT_INTERVAL (CLOCK_SECOND * 2)

/* Soglia di classe in Wh/slot (== epsilon = 0.05 kWh del piano).
 * Placeholder finché in Fase 3 non arriva model.h con la decisione ML. */
#define EPS_WH 50

PROCESS(prosumer_process, "Prosumer node");
AUTOSTART_PROCESSES(&prosumer_process);

/*---------------------------------------------------------------------------*/
/* Classe surplus/neutro/deficit a soglia (segno del net). */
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
PROCESS_THREAD(prosumer_process, ev, data)
{
  static struct etimer et;
  static unsigned slot;
  static unsigned idx;

  PROCESS_BEGIN();

  /* Mappa il node_id Cooja (1..) sull'indice dati 0..N_NODES-1. */
  idx = (node_id - 1) % N_NODES;
  slot = 0;

  printf("avvio: node_id=%u -> idx=%u (N_NODES=%u, N_SLOTS=%u)\n",
         (unsigned)node_id, idx, (unsigned)N_NODES, (unsigned)N_SLOTS);

  etimer_set(&et, SLOT_INTERVAL);

  while(1) {
    PROCESS_WAIT_EVENT_UNTIL(etimer_expired(&et));

    /* kWh/slot -> Wh/slot interi (x1000), niente printf di float. */
    int gen_wh = (int)(gen_data[idx][slot] * 1000.0f + 0.5f);
    int cons_wh = (int)(cons_data[idx][slot] * 1000.0f + 0.5f);
    int net_wh = cons_wh - gen_wh;

    printf("slot=%u gen=%d cons=%d net=%d [Wh/slot] cls=%s\n",
           slot, gen_wh, cons_wh, net_wh, classify(net_wh));

    slot = (slot + 1) % N_SLOTS;
    etimer_reset(&et);
  }

  PROCESS_END();
}
/*---------------------------------------------------------------------------*/
