from __future__ import annotations

import argparse
import glob
import re
from pathlib import Path

import pandas as pd

ID_COLS = ["Customer", "Postcode", "Generator Capacity", "Consumption Category", "date"]
CATEGORIES = ["GC", "CL", "GG"]
TIME_RE = re.compile(r"^\d{1,2}:\d{2}$")

PINNED_CUSTOMERS = [157, 75, 24, 300, 3]
DEFAULT_START = "2012-01-05"

def _find_header_row(path: Path) -> int:
    with open(path, "r", encoding="utf-8", errors="replace") as fh:
        for i, line in enumerate(fh):
            if line.lstrip().startswith("Customer"):
                return i
    raise ValueError(f"Header non trovato (nessuna riga 'Customer') in {path}")

def load_raw(raw_dir: Path) -> pd.DataFrame:
    """Concatena i CSV annuali Ausgrid, saltando l'eventuale banner pre-header."""
    files = sorted(glob.glob(str(raw_dir / "*.csv")))
    if not files:
        raise FileNotFoundError(f"Nessun CSV in {raw_dir}. Scaricare i file annuali Ausgrid.")
    frames = []
    for f in files:
        header_row = _find_header_row(Path(f))
        df = pd.read_csv(f, skiprows=header_row, dtype={"Postcode": "string"})
        print(f"[load] {Path(f).name}: header a riga {header_row}, raw.shape={df.shape}")
        frames.append(df)
    raw = pd.concat(frames, ignore_index=True)
    print(f"[load] concatenati {len(files)} file → {raw.shape}")
    return raw

def to_long(raw: pd.DataFrame) -> pd.DataFrame:
    """wide→long: una riga per (Customer, categoria, date, intervallo)."""
    time_cols = [c for c in raw.columns if TIME_RE.match(str(c).strip())]
    if len(time_cols) != 48:
        print(f"[warn] attese 48 colonne orarie, trovate {len(time_cols)}: {time_cols[:3]}...")
    id_present = [c for c in ID_COLS if c in raw.columns]
    missing = set(ID_COLS) - set(id_present)
    if missing:
        raise KeyError(f"Colonne identificative mancanti: {missing}. Colonne file: {list(raw.columns)}")

    long = raw.melt(
        id_vars=id_present,
        value_vars=time_cols,
        var_name="interval",
        value_name="kwh",
    )
    pos = {c: i for i, c in enumerate(time_cols)}
    long["interval_pos"] = long["interval"].map(pos)
    long["kwh"] = pd.to_numeric(long["kwh"], errors="coerce").fillna(0.0)
    return long

def build_timestamp(long: pd.DataFrame) -> pd.DataFrame:
    """timestamp = date (giorno) + interval_pos * 30 min. Naive, senza fuso."""
    day = pd.to_datetime(long["date"], dayfirst=True, errors="coerce")
    long = long.assign(timestamp=day + pd.to_timedelta(long["interval_pos"] * 30, unit="m"))
    long = long.dropna(subset=["timestamp"])
    return long

def pivot_categories(long: pd.DataFrame) -> pd.DataFrame:
    """Pivot GC/CL/GG su colonne; net_load = GC + CL − GG."""
    wide = long.pivot_table(
        index=["Customer", "timestamp"],
        columns="Consumption Category",
        values="kwh",
        aggfunc="sum",
    ).reset_index()
    wide.columns.name = None

    for cat in CATEGORIES:
        if cat not in wide.columns:
            wide[cat] = 0.0
    wide[CATEGORIES] = wide[CATEGORIES].fillna(0.0)

    wide["net_load"] = wide["GC"] + wide["CL"] - wide["GG"]
    wide = wide.sort_values(["Customer", "timestamp"]).reset_index(drop=True)
    return wide

def select_customers(raw: pd.DataFrame, customers: list[int]) -> pd.DataFrame:
    """Filtra il raw ai soli Customer scelti PRIMA del melt."""
    present = set(raw["Customer"].unique())
    missing = [c for c in customers if c not in present]
    if missing:
        raise KeyError(
            f"Customer richiesti ma assenti nei CSV: {missing}. "
            f"({len(present)} Customer disponibili)."
        )
    out = raw[raw["Customer"].isin(customers)].copy()
    print(f"[select] {len(customers)} Customer filtrati prima del melt: {customers} → raw {out.shape}")
    return out

def assign_nodes(wide: pd.DataFrame, customers: list[int]) -> pd.DataFrame:
    """Mappa i Customer scelti sui nodi 1..N nell'ordine dato (deterministico)."""
    node_map = {cust: i + 1 for i, cust in enumerate(customers)}
    out = wide[wide["Customer"].isin(customers)].copy()
    out["node"] = out["Customer"].map(node_map)
    print(f"[nodes] Customer→node: {node_map}")
    return out.sort_values(["node", "timestamp"]).reset_index(drop=True)

def sanity_checks(df: pd.DataFrame) -> None:
    """Assert minimi: net_load finito, no NaN, timestamp monotòno per nodo."""
    assert df["net_load"].notna().all(), "net_load contiene NaN"
    assert df[["GC", "CL", "GG"]].notna().all().all(), "GC/CL/GG contengono NaN"
    for node, g in df.groupby("node"):
        assert g["timestamp"].is_monotonic_increasing, f"timestamp non monotòno per node {node}"
    print("[check] sanity OK (net_load finito, no NaN, timestamp monotòno per nodo)")

def export_header(df: pd.DataFrame, n_slots: int, header_path: Path,
                  start: str | None = None) -> None:
    """
    Genera node_data.h
    """
    nodes = sorted(df["node"].unique())
    df = df.assign(cons=df["GC"] + df["CL"], gen=df["GG"])

    gen_pv = df.pivot_table(index="timestamp", columns="node", values="gen")
    cons_pv = df.pivot_table(index="timestamp", columns="node", values="cons")
    common = gen_pv.dropna(how="any").index.intersection(cons_pv.dropna(how="any").index)
    common = common.sort_values()
    if start is not None:
        common = common[common >= pd.Timestamp(start)]
    if len(common) < n_slots:
        raise ValueError(f"Solo {len(common)} slot comuni a tutti i nodi"
                         f"{f' da {start}' if start else ''}, richiesti {n_slots}.")
    window = common[:n_slots]

    def fmt(values) -> str:
        return ", ".join(f"{v:.4f}f" for v in values)

    lines = [
        "/* node_data.h — GENERATO da data/prepare.py. Non modificare a mano. */",
        "/* Serie PV/consumo Ausgrid embeddata, periodo rappresentativo accelerato. */",
        "#ifndef NODE_DATA_H",
        "#define NODE_DATA_H",
        "",
        f"#define N_SLOTS {n_slots}",
        f"#define N_NODES {len(nodes)}",
        "",
    ]
    for node in nodes:
        gen_arr = gen_pv.loc[window, node].to_numpy()
        cons_arr = cons_pv.loc[window, node].to_numpy()
        lines.append(f"static const float gen_n{node}[N_SLOTS]  = {{ {fmt(gen_arr)} }};")
        lines.append(f"static const float cons_n{node}[N_SLOTS] = {{ {fmt(cons_arr)} }};")
        lines.append("")

    gen_ptrs = ", ".join(f"gen_n{n}" for n in nodes)
    cons_ptrs = ", ".join(f"cons_n{n}" for n in nodes)
    lines += [
        f"static const float *const gen_data[N_NODES]  = {{ {gen_ptrs} }};",
        f"static const float *const cons_data[N_NODES] = {{ {cons_ptrs} }};",
        "",
        "#endif /* NODE_DATA_H */",
        "",
    ]
    header_path.parent.mkdir(parents=True, exist_ok=True)
    header_path.write_text("\n".join(lines))
    print(f"[header] scritto {header_path} (N_NODES={len(nodes)}, N_SLOTS={n_slots}, "
          f"finestra {window[0]} → {window[-1]})")

def main() -> None:
    ap = argparse.ArgumentParser(description="Pipeline dati Ausgrid → parquet + node_data.h")
    ap.add_argument("--raw", type=Path, default=Path("data/raw"), help="dir con i CSV Ausgrid")
    ap.add_argument("--out", type=Path, default=Path("data/processed"), help="dir output parquet")
    ap.add_argument("--header", type=Path, default=Path("firmware/prosumer/node_data.h"))
    ap.add_argument("--customers", type=str, default=",".join(map(str, PINNED_CUSTOMERS)),
                    help="Customer Ausgrid da usare come nodi, in ordine (nodo 1..N). "
                         "Default fissato per riproducibilità; filtrati prima del melt per evitare l'OOM.")
    ap.add_argument("--n-slots", type=int, default=672, help="campioni per nodo nell'header (672 = 2 settimane)")
    ap.add_argument("--start", type=str, default=DEFAULT_START,
                    help="data di inizio finestra YYYY-MM-DD (default: finestra estiva con molto "
                         "PV); passa '' per partire dall'inizio dell'asse comune")
    ap.add_argument("--csv", action="store_true", help="salva anche data/processed/nodes.csv (oltre al parquet)")
    args = ap.parse_args()

    customers = [int(x) for x in args.customers.split(",") if x.strip() != ""]

    raw = load_raw(args.raw)
    raw = select_customers(raw, customers)
    long = to_long(raw)
    long = build_timestamp(long)
    wide = pivot_categories(long)
    nodes = assign_nodes(wide, customers)
    sanity_checks(nodes)

    args.out.mkdir(parents=True, exist_ok=True)
    parquet_path = args.out / "nodes.parquet"
    nodes[["Customer", "node", "timestamp", "GC", "CL", "GG", "net_load"]].to_parquet(
        parquet_path, index=False
    )
    print(f"[parquet] scritto {parquet_path} → {nodes.shape}")

    if args.csv:
        csv_path = args.out / "nodes.csv"
        nodes[["Customer", "node", "timestamp", "GC", "CL", "GG", "net_load"]].round(
            {"GC": 3, "CL": 3, "GG": 3, "net_load": 3}
        ).to_csv(csv_path, index=False)
        print(f"[csv] scritto {csv_path}")

    export_header(nodes, args.n_slots, args.header, start=args.start or None)

if __name__ == "__main__":
    main()
