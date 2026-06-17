#ifndef PROJECT_CONF_H
#define PROJECT_CONF_H

/*
 * project-conf.h — configurazione di compilazione dell'app prosumer.
 *
 * Fase 1.3: nodo minimo, serve solo il logging applicativo a livello INFO.
 * Le opzioni di rete (MQTT, CoAP, RPL/6LoWPAN) verranno aggiunte nelle fasi
 * successive (1.4+ e Fase 2).
 */

/* Livello di log di default (override del modulo "prosumer" nel .c). */
#ifndef LOG_CONF_LEVEL_MAIN
#define LOG_CONF_LEVEL_MAIN LOG_LEVEL_INFO
#endif

#endif /* PROJECT_CONF_H */
