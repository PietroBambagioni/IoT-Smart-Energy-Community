#!/usr/bin/env python3
"""
export_model.py — addestra l'albero di bordo (Fase 3.6 / §5.3) ed esporta model.h
con **emlearn** (lo stesso strumento del LAB 02 di Vallati: "train in Python, infer
in C").

La decisione di classe (surplus/neutro/deficit) del prossimo intervallo è presa SUL
NODO. Qui si addestra un albero poco profondo in Python e lo si converte con
emlearn (metodo 'inline', dtype 'float') in un header C autocontenuto: la funzione
`energy_model_predict(const float *features, int n)` valuta l'albero con soli
confronti, senza dipendenze runtime.

Pipeline (coerente col piano §5 e col workflow del LAB 02):
  - feature per nodo: lag1, lag48, roll6, hour (calcolabili a bordo da node_data.h);
  - target a 3 classi su net_load[t] con soglia EPS;
  - split TEMPORALE (mai casuale): train < 2012-07-01, test >=;
  - albero max_depth piccolo -> portabile e interpretabile;
  - conversione con emlearn -> model.h.

Le stesse funzioni sono usate dal notebook ml/train.ipynb (unica sorgente di verità).

Uso:
  pip install pandas scikit-learn emlearn
  python3 ml/export_model.py --csv data/processed/nodes.csv \
      --out-h ml/model.h --also firmware/prosumer/model.h
"""
from __future__ import annotations
import argparse
from pathlib import Path
import numpy as np
import pandas as pd
from sklearn.metrics import accuracy_score, confusion_matrix
from sklearn.tree import DecisionTreeClassifier
import emlearn

EPS_KWH = 0.05            # == EPS_WH=50 in prosumer.c
FEATURES = ["lag1", "lag48", "roll6", "hour"]
SPLIT_DATE = "2012-07-01"
SURPLUS, NEUTRO, DEFICIT = 0, 1, 2   # ordine classi = indice ritornato da emlearn


def label(net, eps=EPS_KWH):
    out = np.full(len(net), NEUTRO, dtype=int)
    a = net.to_numpy()
    out[a < -eps] = SURPLUS
    out[a > eps] = DEFICIT
    return pd.Series(out, index=net.index)


def build_features(df, eps=EPS_KWH):
    parts = []
    for _, g in df.sort_values("timestamp").groupby("node"):
        g = g.copy()
        net = g["net_load"]
        g["lag1"] = net.shift(1)
        g["lag48"] = net.shift(48)
        g["roll6"] = net.shift(1).rolling(6).mean()
        g["hour"] = g["timestamp"].dt.hour
        g["target"] = label(net, eps).to_numpy()
        parts.append(g)
    return pd.concat(parts, ignore_index=True).dropna(subset=FEATURES).reset_index(drop=True)


def temporal_split(feat, split=SPLIT_DATE):
    cut = pd.Timestamp(split)
    return feat[feat["timestamp"] < cut], feat[feat["timestamp"] >= cut]


def train_tree(tr, max_depth=4, seed=42):
    clf = DecisionTreeClassifier(max_depth=max_depth, random_state=seed,
                                 class_weight="balanced")
    clf.fit(tr[FEATURES], tr["target"])
    return clf


def baseline_lag48(df):
    return label(df["lag48"]).to_numpy()


def export_header(clf, out_h, meta):
    """Converte l'albero con emlearn -> out_h, con un header di metadati."""
    cm = emlearn.convert(clf, method="inline", dtype="float")
    cm.save(file=out_h, name="energy_model")
    body = Path(out_h).read_text()
    hdr = (
        "/* model.h - classificatore ML di bordo (Fase 3.6).\n"
        " * Generato da ml/export_model.py via emlearn (come LAB 02 Vallati) - NON modificare a mano.\n"
        " * Dataset: Ausgrid Solar home electricity data (CC BY 3.0 AU).\n"
        f" * Modello: DecisionTree max_depth={meta['max_depth']}; feature {FEATURES} (in QUEST'ordine).\n"
        f" * Accuratezza test: albero={meta['acc_tree']:.3f} (baseline lag48={meta['acc_base']:.3f}).\n"
        " * Inferenza: int32_t energy_model_predict(const float *features, int32_t n)\n"
        " *   -> 0=surplus, 1=neutro, 2=deficit.\n"
        " */\n"
    )
    Path(out_h).write_text(hdr + body)


def run(csv, max_depth=4, split=SPLIT_DATE):
    df = pd.read_csv(csv, parse_dates=["timestamp"])
    feat = build_features(df)
    tr, te = temporal_split(feat, split)
    clf = train_tree(tr, max_depth=max_depth)
    yp = clf.predict(te[FEATURES])
    meta = dict(max_depth=max_depth, split=split,
                acc_tree=accuracy_score(te["target"], yp),
                acc_base=accuracy_score(te["target"], baseline_lag48(te)),
                n_test=len(te),
                confusion=confusion_matrix(te["target"], yp, labels=[SURPLUS, NEUTRO, DEFICIT]))
    return clf, te, meta


def main():
    ap = argparse.ArgumentParser(description="Addestra ed esporta model.h via emlearn (Fase 3.6).")
    ap.add_argument("--csv", default="data/processed/nodes.csv")
    ap.add_argument("--out-h", default="ml/model.h")
    ap.add_argument("--also", default="firmware/prosumer/model.h")
    ap.add_argument("--max-depth", type=int, default=4)
    ap.add_argument("--split", default=SPLIT_DATE)
    args = ap.parse_args()
    clf, te, meta = run(args.csv, args.max_depth, args.split)
    for path in [args.out_h, args.also]:
        if path:
            Path(path).parent.mkdir(parents=True, exist_ok=True)
            export_header(clf, path, meta)
            print(f"scritto {path}")
    print(f"\nTest={meta['n_test']}  acc albero={meta['acc_tree']:.3f}  baseline lag48={meta['acc_base']:.3f}")
    print("confusione [righe=vero, col=pred] (surplus,neutro,deficit):")
    print(meta["confusion"])


if __name__ == "__main__":
    main()
