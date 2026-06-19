#ifndef PROJECT_CONF_H
#define PROJECT_CONF_H

/*
 * project-conf.h — configurazione di progetto.
 *
 * Fase 1.4 (MQTT): il modulo `mqtt` di Contiki-NG usa TCP, che in Contiki-NG è
 * disabilitato di default per risparmiare memoria. Lo si abilita qui.
 * Sulla piattaforma `cooja` (mote nativo sull'host) non ci sono vincoli di ROM/RAM.
 *
 * Le opzioni di rete CoAP (Fase 2) e gli altri flag verranno aggiunti seguendo
 * i lab in file_prof quando serviranno.
 */

/* Abilita lo stack TCP di uIP (necessario al client MQTT). */
#define UIP_CONF_TCP 1

#endif /* PROJECT_CONF_H */
