/*
 * res-neighbors.c — risorsa CoAP /neighbors (diagnostica).
 * GET: serializza la neighbor table IPv6/RPL del nodo, una riga per vicino:
 *   <indirizzo> <stato> <ruolo>
 * dove <stato> e' lo stato NDP (REACHABLE/STALE/...) e <ruolo> e' "parent" per il
 * default router (BR/uplink) o "peer" per gli altri vicini. L'id logico assegnato
 * dalla cloud NON e' noto al nodo (la
 * cloud lo assegna per IID al POST /registry): lo annota la cloud lato CLI
 * risolvendo l'indirizzo del vicino. Risorsa di sola lettura, self-contained
 * (non tocca lo stato prosumer). Tabella piccola (pochi vicini) -> sta in un blocco.
 */
#include "contiki.h"
#include "coap-engine.h"
#include "net/ipv6/uip-ds6-nbr.h"
#include "net/ipv6/uiplib.h"
#include "net/routing/routing.h"
#include <stdio.h>
#include <string.h>

static void res_get_handler(coap_message_t *request, coap_message_t *response,
                            uint8_t *buffer, uint16_t preferred_size, int32_t *offset);

RESOURCE(res_neighbors,
         "title=\"IPv6 neighbor table\";rt=\"diagnostic\"",
         res_get_handler,
         NULL, NULL, NULL);

static const char *
state_str(uint8_t s)
{
  switch(s) {
  case NBR_INCOMPLETE: return "INCOMPLETE";
  case NBR_REACHABLE:  return "REACHABLE";
  case NBR_STALE:      return "STALE";
  case NBR_DELAY:      return "DELAY";
  case NBR_PROBE:      return "PROBE";
  default:             return "?";
  }
}

static void
res_get_handler(coap_message_t *request, coap_message_t *response,
                uint8_t *buffer, uint16_t preferred_size, int32_t *offset)
{
  uip_ds6_nbr_t *nbr;
  const uip_ipaddr_t *defrt = uip_ds6_defrt_choose();
  const uip_ipaddr_t *na;
  char addr[48];
  int is_defrt, n;
  int pos = 0;

  for(nbr = uip_ds6_nbr_head(); nbr != NULL; nbr = uip_ds6_nbr_next(nbr)) {
    na = uip_ds6_nbr_get_ipaddr(nbr);
    if(na == NULL) {
      continue;
    }
    uiplib_ipaddr_snprint(addr, sizeof(addr), na);
    is_defrt = (defrt != NULL && uip_ipaddr_cmp(na, defrt));
    n = snprintf((char *)buffer + pos, preferred_size - pos,
                 "%s %s %s\n", addr, state_str(nbr->state),
                 is_defrt ? "parent" : "peer");
    if(n <= 0 || pos + n >= preferred_size) {
      break;   /* buffer pieno: tronca (tabella piccola, niente blockwise) */
    }
    pos += n;
  }

  coap_set_header_content_format(response, TEXT_PLAIN);
  coap_set_payload(response, buffer, pos);
}
