package com.comunita.model;

/**
 * Abbinamento surplus→deficit prodotto dalla control logic (Fase 3.1).
 *
 * Un'allocazione dice "il donatore `from` cede `amount` kWh al richiedente `to`".
 * È il risultato del matching greedy: in Fase 3.3 diventerà il comando inviato
 * agli attuatori (`community/<to>/status = {get_from:from, amount}` → il nodo
 * esegue GET /surplus + POST /allocate verso `from`).
 *
 * `amount` è in kWh, arrotondato a 3 decimali (milli-kWh) come la convenzione di
 * encoding del nodo (fmt_kwh), così gli importi sono stabili e confrontabili.
 */
public record Allocation(int from, int to, double amount) {
}
