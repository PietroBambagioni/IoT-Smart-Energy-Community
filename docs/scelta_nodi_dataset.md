# Scelta dei nodi prosumer dal dataset Ausgrid

Esame: **5 dongle nRF52840 come prosumer + 1 border router** → servono **5 serie**
dati distinte (`N_NODES=5`). Il progetto partiva da 4 Customer (1, 3, 299, 300);
questo documento motiva l'aggiunta del **5° nodo = Customer 6**.

## Criteri

1. **Dati completi** sull'intero periodo 2010–2013 (1096 giorni) per le categorie
   GC (consumo generale) e GG (generazione PV). Il carico controllato CL può
   mancare (→ trattato come 0, come già per il nodo 299).
2. **Donatore netto** nella finestra usata da `node_data.h` (i primi 672 slot
   comuni = **2010-07-01 → 07-14**, inverno australiano). I 4 nodi originari sono
   prevalentemente consumatori: aggiungere un donatore con surplus reale **attiva**
   la negoziazione P2P / il control-loop closed-loop (cuore della demo).
3. **Profilo realistico** (casa abitata, non quasi-vuota) → difendibile all'esame.

## Analisi (finestra 2010-07-01 → 07-14, 672 slot)

Donatori netti completi trovati nel dataset, e simulazione del matching
surplus↔deficit aggiungendoli ai 4 nodi base:

| Customer | gen_cap | consumo 14gg | gen 14gg | net | slot con scambio | kWh scambiati | note |
|---|---|---|---|---|---|---|---|
| base (1,3,299,300) | — | — | — | — | 123/672 | 44.4 | tutti consumatori (con surplus solo a mezzogiorno) |
| **6** ✅ | 2.00 kWp | 26.9 kWh | 50.0 kWh | **−23.0** | **174/672** | **71.5** | donatore **realistico e bilanciato**, ha anche CL |
| 191 | 3.24 kWp | 4.8 kWh | 85.5 kWh | −80.7 | 206/672 | 93.8 | più scambi ma casa **quasi disabitata** (consumo irrisorio) |
| 81 | 1.92 kWp | 8.2 kWh | 43.0 kWh | −34.8 | 175/672 | 68.1 | donatore forte, consumo basso |
| 233 | 1.50 kWp | 31.1 kWh | 37.4 kWh | −6.3 | 149/672 | 60.7 | donatore lieve, molto bilanciato |
| 296 | 1.08 kWp | 22.3 kWh | 24.4 kWh | −2.1 | 137/672 | 54.3 | donatore marginale |
| 144 | 1.50 kWp | 44.2 kWh | 45.3 kWh | −1.1 | 168/672 | 65.7 | donatore marginale |

(net = consumo − generazione sulla finestra; <0 = donatore. EPS = 0.05 kWh, come
sul nodo e nel matching cloud.)

## Scelta: Customer 6

**Customer 6** è il miglior compromesso: tra i kWh scambiati più alti (71.5,
secondo solo alla casa quasi-vuota 191) ma con un **profilo di casa reale**
(consuma ~27 kWh in 14 gg, ha il carico controllato CL → dati completi su tutte
e tre le categorie). Porta gli scambi della finestra da **123 a 174 slot**
(+41%) e da **44 a 71 kWh** (+61%): il surplus è ora abbondante e la
negoziazione/closed-loop si attiva in modo evidente.

Customer 191 darebbe più scambi ma è una casa praticamente disabitata (consumo
4.8 kWh in 14 giorni): meno realistico da raccontare. Customer 233 è un buon
candidato di riserva (donatore più "morbido", oscilla surplus/deficit).

## Effetto sul codice

- `data/prepare.py`: `PINNED_CUSTOMERS = [1, 3, 299, 300, 6]` (default).
- Rigenerati: `firmware/prosumer/node_data.h` (`N_NODES=5`, finestra invariata),
  `data/processed/nodes.parquet` (263 040 righe), `nodes.csv`.
- **Nodi 1–4 invariati**: stessa finestra → gli array `gen_n1..4`/`cons_n1..4`
  sono **byte-identici** al committato (verificato). Solo `gen_n5`/`cons_n5`
  (Customer 6) sono nuovi.
- `idx = (id−1) % N_NODES` con `N_NODES=5`: ogni dongle che si registra riceve
  un id 1..5 dalla cloud e la serie corrispondente; il 5° registrante prende il
  profilo donatore.

## Possibile evoluzione (opzionale)

Per una demo ancora più viva si potrebbe spostare la finestra all'**estate
australiana** (dic–feb): la PV alta renderebbe donatori più nodi. Richiede di
rigenerare `node_data.h` su date diverse e **ri-addestrare il modello ML**
(la distribuzione net cambia). Non fatto qui: la finestra invernale con
Customer 6 è già sufficiente ad attivare gli scambi mantenendo invariati i 4
nodi esistenti e il modello.

## Riproducibilità

```bash
python data/prepare.py --raw data/raw --out data/processed \
    --header firmware/prosumer/node_data.h --customers 1,3,299,300,6 --n-slots 672 --csv
```
(equivalente al default, dato che `PINNED_CUSTOMERS` è ora `[1,3,299,300,6]`).
