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

/* Fase 2 (CoAP server+client): config dal Lab 7 (Righetti). */
#undef REST_MAX_CHUNK_SIZE
#define REST_MAX_CHUNK_SIZE 64
#undef COAP_MAX_OPEN_TRANSACTIONS
#define COAP_MAX_OPEN_TRANSACTIONS 4
/* Tabelle vicini/rotte: comunita' >=4 nodi e scoperta RPL del peer (Fase 2.3). */
#undef NBR_TABLE_CONF_MAX_NEIGHBORS
#define NBR_TABLE_CONF_MAX_NEIGHBORS 10
#undef UIP_CONF_MAX_ROUTES
#define UIP_CONF_MAX_ROUTES 10

#endif /* PROJECT_CONF_H */
