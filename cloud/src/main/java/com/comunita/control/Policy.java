package com.comunita.control;

/**
 * Politica di priorità del matching (Fase 3.2), commutabile a runtime via CLI
 * (`set-policy`). Determina l'ordine in cui si servono i richiedenti quando il
 * surplus è scarso → con lo stesso input cambia l'allocazione (done-when 3.2).
 *
 * - FAIRNESS: priorità al deficit maggiore (chi ha più bisogno prima).
 * - SOC:      priorità alla batteria più scarica (soc crescente).
 * - RECIPROCITY: placeholder (non implementata, opzionale §10); si comporta come
 *   FAIRNESS finché non c'è il credito di reciprocità.
 */
public enum Policy {
    FAIRNESS,
    RECIPROCITY,
    SOC
}
