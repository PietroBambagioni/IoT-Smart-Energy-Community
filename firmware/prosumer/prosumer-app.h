#ifndef PROSUMER_APP_H
#define PROSUMER_APP_H

/*
 * prosumer-app.h — interfaccia tra lo stato del nodo (prosumer.c) e le risorse
 * CoAP in resources/ (Fase 2). Le funzioni sono implementate in prosumer.c.
 */

#include <stdbool.h>

/* Scrive in buf il surplus corrente in kWh ("S.mmm"): gen-cons dello slot
 * attuale (>0 offre, <0 chiede). */
void prosumer_surplus_str(char *buf, int len);

/* Scrive in buf lo stato di carica batteria [0..1] ("0.mmm"). */
void prosumer_soc_str(char *buf, int len);

/* Imposta la sorgente attiva ("grid"|"community"|"battery") e il LED.
 * Ritorna 1 se valida, 0 altrimenti. */
int prosumer_set_source(const char *src);

/* Sorgente attiva corrente (stringa). */
const char *prosumer_source(void);

/* Logga/registra un'allocazione ricevuta via POST /allocate. */
void prosumer_on_allocate(const char *from, const char *to, const char *amount);

/* true se il bottone ha attivato l'override/islanding manuale: in tal caso il
 * nodo gira sulla propria batteria e /source rifiuta i comandi della cloud. */
bool prosumer_override_active(void);

#endif /* PROSUMER_APP_H */
