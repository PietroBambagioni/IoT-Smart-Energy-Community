# Border router (Fase 1.5)

Per il border router si usa l'esempio **stock** di Contiki-NG, come nel lab dei prof
(Righetti, Lab 6): `contiki-ng/examples/rpl-border-router/border-router.c`.

Non lo duplichiamo qui perché il target `connect-router-cooja` (che lancia `tunslip6`) è
definito nel Makefile di quell'esempio e usa path relativi all'albero di Contiki-NG
(`../../tools/serial-io/tunslip6`): fuori da quell'albero non funzionerebbe.

## Uso (in Cooja, mote `cooja`)
1. In Cooja crea il mote-type del border router compilando
   `contiki-ng/examples/rpl-border-router/border-router.c` (sarà il nodo **ID 1**).
2. `Tools → Serial Socket (SERVER)` sul mote ID 1, porta **60001**, **Start**.
3. In un terminale:
   ```bash
   cd contiki-ng/examples/rpl-border-router
   make TARGET=cooja connect-router-cooja
   ```
   → crea `tun0` = `fd00::1` (prefisso `fd00::/64`); BR raggiungibile a `fd00::201:1:1:1`.

Runbook completo a 2 nodi: `experiments/scenario_M1/README.md`.
