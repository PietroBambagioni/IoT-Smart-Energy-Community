#!/usr/bin/env python3
"""
export_model.py — addestra l'albero decisionale "a bordo" (Fase 3.6 / §5.3) ed
esporta model.h come cascata di if/else C.

La decisione di classe (surplus / neutro / deficit) del *prossimo* intervallo è
presa SUL NODO (requisito del bando "ML a bordo che prende decisioni autonome").
Qui si addestra in Python un albero poco profondo e lo si traduce in C puro
(nessuna dipendenza runtime), così il mote `cooja`/nRF52840 lo valuta con
quattro `if`.

Pipeline (coerente col piano §5):
  - feature per nodo: lag1, lag48, roll6, hour  (calcolabili a bordo da node_data.h);
  - target a 3 classi su net_load[t] con soglia EPS (== EPS_WH=50 sul nodo);
  - split TEMPORALE (mai casuale): train < 2012-07-01, test >=;
  - albero poco profondo (max_depth piccolo) → portabilità + difendibilità.

Le funzioni sono importate anche da train.ipynb (un'unica sorgente di verità →
parità garantita tra notebook, script ed header).

Uso:
  python3 ml/export_model.py --csv data/processed/nodes.csv \
      --out-h ml/model.h --also firmware/prosumer/model.h
"""
from __future__ import annotations

import argparse
import datetime as _dt
from pathlib import Path

import numpy as np
import pandas as pd
from sklearn.metrics import accuracy_score, confusion_matrix
from sklearn.tree import DecisionTreeClassifier

# --- Convenzioni condivise col nodo (NON cambiare senza aggiornare prosumer.c) ---
# Segno: net = cons - gen  (net<0 => surplus/offre, net>0 => deficit/chiede).
EPS_KWH = 0.05            # == EPS_WH=50 in prosumer.c
FEATURES = ["lag1", "lag48", "roll6", "hour"]
SPLIT_DATE = "2012-07-01"  # train < split, test >= split
# Codici classe: stessi interi usati nelle macro C e nelle stringhe di telemetria.
SURPLUS, NEUTRO, DEFICIT = 0, 1, 2
CLASS_MACRO = {SURPLUS: "CLS_SURPLUS", NEUTRO: "CLS_NEUTRO", DEFICIT: "CLS_DEFICIT"}
CLASS_NAME = {SURPLUS: "surplus", NEUTRO: "neutro", DEFICIT: "deficit"}


def label(net: pd.Series, eps: float = EPS_KWH) -> pd.Series:
    """net<-eps => surplus, net>+eps => deficit, altrimenti neutro."""
    out = np.full(len(net), NEUTRO, dtype=int)
    out[net.to_numpy() < -eps] = SURPLUS
    out[net.to_numpy() > eps] = DEFICIT
    return pd.Series(out, index=net.index)


def build_features(df: pd.DataFrame, eps: float = EPS_KWH) -> pd.DataFrame:
    """Costruisce le feature di bordo per ciascun nodo e il target a 3 classi.

    Per la riga (slot) t, predetto t: lag1=net[t-1], lag48=net[t-48],
    roll6=media(net[t-6..t-1]), hour=ora di t. Identico a ciò che il nodo
    calcola a runtime da node_data.h per lo slot da prevedere.
    """
    parts = []
    for node, g in df.sort_values("timestamp").groupby("node"):
        g = g.copy()
        net = g["net_load"]
        g["lag1"] = net.shift(1)
        g["lag48"] = net.shift(48)              # 48 slot semiorari = 1 giorno
        g["roll6"] = net.shift(1).rolling(6).mean()  # media degli ultimi 6 slot (3h)
        g["hour"] = g["timestamp"].dt.hour
        g["target"] = label(net, eps).to_numpy()
        parts.append(g)
    feat = pd.concat(parts, ignore_index=True)
    return feat.dropna(subset=FEATURES).reset_index(drop=True)


def temporal_split(feat: pd.DataFrame, split: str = SPLIT_DATE):
    """Split temporale: train < split, test >= split (mai casuale, §5.1)."""
    cut = pd.Timestamp(split)
    tr = feat[feat["timestamp"] < cut]
    te = feat[feat["timestamp"] >= cut]
    return tr, te


def train_tree(tr: pd.DataFrame, max_depth: int = 4, seed: int = 42):
    clf = DecisionTreeClassifier(max_depth=max_depth, random_state=seed,
                                 class_weight="balanced")
    clf.fit(tr[FEATURES], tr["target"])
    return clf


def baseline_lag48(df_eval: pd.DataFrame) -> np.ndarray:
    """Baseline naïve (§5.2): la classe di lag48 (persistenza giornaliera)."""
    return label(df_eval["lag48"]).to_numpy()


def _tree_to_c(clf: DecisionTreeClassifier) -> str:
    """Traduce l'albero sklearn in cascata di if/else C (ramo `<=` a sinistra).

    Ottimizzazione *prediction-preserving*: se da un nodo tutte le foglie
    raggiungibili danno la stessa classe, si collassa in un solo `return` (lo
    split sarebbe inutile). Non cambia alcuna predizione → la parità Python↔C
    resta esatta, ma l'header risultante è compatto e leggibile.
    """
    t = clf.tree_
    classes = clf.classes_
    lines: list[str] = []

    def leaf_class(node: int) -> int:
        return int(classes[int(np.argmax(t.value[node][0]))])

    def reachable(node: int) -> set:
        if t.children_left[node] == t.children_right[node]:
            return {leaf_class(node)}
        return reachable(t.children_left[node]) | reachable(t.children_right[node])

    used: set = set()

    def recurse(node: int, depth: int):
        pad = "  " * (depth + 1)
        only = reachable(node)
        if len(only) == 1:                       # foglia o sotto-albero a classe unica
            lines.append(f"{pad}return {CLASS_MACRO[only.pop()]};")
            return
        feat = FEATURES[t.feature[node]]
        used.add(feat)
        thr = t.threshold[node]
        lines.append(f"{pad}if({feat} <= {thr:.6f}f) {{")
        recurse(t.children_left[node], depth + 1)
        lines.append(f"{pad}}} else {{")
        recurse(t.children_right[node], depth + 1)
        lines.append(f"{pad}}}")

    recurse(0, 0)
    # Le feature non selezionate dall'albero restano nella firma (set di feature
    # documentato e stabile) ma vanno "consumate" per non far scattare -Wall.
    unused = [f"  (void){f};" for f in FEATURES if f not in used]
    body = "\n".join(lines)
    if unused:
        body = "\n".join(unused) + "\n" + body
    return body


def emit_header(clf: DecisionTreeClassifier, meta: dict) -> str:
    """Compone il contenuto di model.h."""
    body = _tree_to_c(clf)
    info = (
        f" * Generato da ml/export_model.py — NON modificare a mano.\n"
        f" * Dataset: Ausgrid Solar home electricity data (CC BY 3.0 AU).\n"
        f" * Albero: max_depth={meta['max_depth']}, feature={FEATURES}, eps={EPS_KWH} kWh.\n"
        f" * Split temporale: train<{meta['split']} / test>={meta['split']}.\n"
        f" * Accuratezza test: albero={meta['acc_tree']:.3f} "
        f"(baseline lag48={meta['acc_base']:.3f}).\n"
        f" * Convenzione segno: net=cons-gen (<0 surplus, >0 deficit)."
    )
    return f"""/*
 * model.h — classificatore ML di bordo (Fase 3.6).
{info}
 */
#ifndef MODEL_H
#define MODEL_H

#define CLS_SURPLUS 0
#define CLS_NEUTRO  1
#define CLS_DEFICIT 2

/* Classifica la classe net del prossimo slot dalle feature di bordo.
 * lag1  = net dello slot precedente (kWh)
 * lag48 = net dello stesso slot di ieri (48 slot semiorari fa)
 * roll6 = media del net degli ultimi 6 slot (3h)
 * hour  = ora del giorno [0..23] dello slot da prevedere */
static inline int
predict_class(float lag1, float lag48, float roll6, int hour)
{{
{body}
}}

/* Stringa di classe per la telemetria (§4.1: campo "cls"). */
static inline const char *
class_name(int cls)
{{
  switch(cls) {{
  case CLS_SURPLUS: return "surplus";
  case CLS_DEFICIT: return "deficit";
  default:          return "neutro";
  }}
}}

#endif /* MODEL_H */
"""


def run(csv: str, max_depth: int = 4, split: str = SPLIT_DATE, eps: float = EPS_KWH):
    """Esegue l'intera pipeline e ritorna (clf, test_df, meta). Riusato dal notebook."""
    df = pd.read_csv(csv, parse_dates=["timestamp"])
    feat = build_features(df, eps)
    tr, te = temporal_split(feat, split)
    clf = train_tree(tr, max_depth=max_depth)

    y_pred = clf.predict(te[FEATURES])
    acc_tree = accuracy_score(te["target"], y_pred)
    acc_base = accuracy_score(te["target"], baseline_lag48(te))
    cm = confusion_matrix(te["target"], y_pred, labels=[SURPLUS, NEUTRO, DEFICIT])
    meta = dict(max_depth=max_depth, split=split, eps=eps,
                acc_tree=acc_tree, acc_base=acc_base,
                n_train=len(tr), n_test=len(te), confusion=cm)
    return clf, te, meta


def main():
    ap = argparse.ArgumentParser(description="Addestra ed esporta model.h (Fase 3.6).")
    ap.add_argument("--csv", default="data/processed/nodes.csv")
    ap.add_argument("--out-h", default="ml/model.h")
    ap.add_argument("--also", default="firmware/prosumer/model.h",
                    help="copia aggiuntiva dell'header (per la build firmware)")
    ap.add_argument("--max-depth", type=int, default=4)
    ap.add_argument("--split", default=SPLIT_DATE)
    args = ap.parse_args()

    clf, te, meta = run(args.csv, args.max_depth, args.split)
    header = emit_header(clf, meta)

    for path in [args.out_h, args.also]:
        if path:
            Path(path).parent.mkdir(parents=True, exist_ok=True)
            Path(path).write_text(header)
            print(f"scritto {path}")

    print(f"\nTrain={meta['n_train']} Test={meta['n_test']}  "
          f"acc albero={meta['acc_tree']:.3f}  baseline lag48={meta['acc_base']:.3f}")
    print("matrice di confusione [righe=vero, col=pred] (surplus,neutro,deficit):")
    print(meta["confusion"])


if __name__ == "__main__":
    main()
