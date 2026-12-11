#!/usr/bin/env python3
"""Messplan ausführen: mehrere bench-Läufe nacheinander, Ergebnisse je Lauf in ../messungen/<Zeitstempel>_<plan>/
Aufruf: python scripts/run_benchmarks.py --plan trial|full|rules [--dry-run] [--only E1]"""

import argparse
import csv
import datetime as dt
import hashlib
import itertools
import json
import os
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BENCH = ROOT / "build_rel" / "apps" / "bench" / ("bench.exe" if os.name == "nt" else "bench")

# full = Graphmodell der Vorlage, comp = komprimiert
GRAPHS = {
    "full": ("data/de_full_classes.srd", "data/de_full_classes.ch"),
    "comp": ("data/de_classes.srd", "data/de_classes.ch"),
}
LOCAL = "queries/de_local_40-50km_seed42.csv"
NONLOCAL = "queries/de_nonlocal_400-500km_seed43.csv"

TABLE2_SEQ = ["atm", "gas_station", "post_box", "supermarket"]   # Tabelle 2 der Vorlage
TABLE4_SEQ = ["post_box", "supermarket", "bakery", "bank", "pharmacy", "gas_station"]   # Tabelle 4: große Klassen absteigend
FREE_SEQ = ["atm", "gas_station", "post_box", "supermarket", "bank", "pharmacy", "bakery", "post_office"]   # freie Reihenfolge


def exp(name, graph, queries, limit, seq, methods, order="fixed", timeout=120, skip_after=0,
        repeat=3, warmup=3, d_start=600, repeat_below=1000, rules="", note=""):
    """Ein Experiment = ein bench-Aufruf"""
    return dict(name=name, graph=graph, queries=queries, limit=limit, seq=seq, methods=methods,
                order=order, timeout=timeout, skip_after=skip_after, repeat=repeat, warmup=warmup,
                d_start=d_start, repeat_below=repeat_below, rules=rules, note=note)


def plan_trial():
    """Probelauf mit kleinen Anfragezahlen"""
    p = []
    # E1 = Tabelle 2 auf beiden Graphen
    for g in ("full", "comp"):
        p.append(exp(f"E1_{g}_local", g, LOCAL, 40, TABLE2_SEQ, ["iterative", "ch-naive", "ch-iterative"],
                     note="Tabelle 2, lokal"))
        p.append(exp(f"E1_{g}_local_naive", g, LOCAL, 10, TABLE2_SEQ, ["naive"], warmup=1, repeat=1,
                     timeout=300, note="Tabelle 2, lokal, naive"))
        p.append(exp(f"E1_{g}_nonlocal", g, NONLOCAL, 20, TABLE2_SEQ, ["ch-naive", "ch-iterative"],
                     note="Tabelle 2, nicht lokal"))
        p.append(exp(f"E1_{g}_nonlocal_slow", g, NONLOCAL, 10, TABLE2_SEQ, ["naive", "iterative"], warmup=1,
                     repeat=1, timeout=300, note="Tabelle 2, nicht lokal, naive + iterative"))
    # E2 = Tabelle 3
    for perm in itertools.permutations(["atm", "post_box", "bank"]):
        tag = "-".join(perm)
        p.append(exp(f"E2_full_{tag}", "full", LOCAL, 30, list(perm), ["iterative", "ch-naive", "ch-iterative"],
                     note="Tabelle 3"))
    # E3 = Tabelle 4
    for k in range(1, 7):
        p.append(exp(f"E3_full_c{k}", "full", LOCAL, 30, TABLE4_SEQ[:k], ["ch-naive", "ch-iterative"],
                     note="Tabelle 4"))
    # E4 = freie Reihenfolge
    for m in range(3, 9):
        meth = []
        if m <= 5: meth.append("ch-iterative+enum")
        if m <= 6: meth.append("ch-iterative+bound")
        if m <= 7: meth.append("ch-iterative+prefix")
        meth += ["ch-iterative+subset", "ch-naive+subset"]
        if m <= 5: meth.append("iterative+subset")
        p.append(exp(f"E4_comp_free{m}", "comp", LOCAL, 15, FREE_SEQ[:m], meth, order="free",
                     timeout=30, skip_after=3, note="freie Reihenfolge"))
    # E5 = Einfluss von D'_0
    for d0 in (300, 450, 600, 900, 1200):
        p.append(exp(f"E5_full_d{d0}", "full", LOCAL, 40, TABLE2_SEQ, ["iterative", "ch-iterative"],
                     d_start=d0, note=f"D'_0 = {d0} s"))
    return p


def plan_full():
    """Hauptmessung: wie trial mit allen Anfragen"""
    R = dict(repeat=5, warmup=5, repeat_below=500)
    SLOW = dict(repeat=1, warmup=1, timeout=300)
    p = []
    for g in ("full", "comp"):
        p.append(exp(f"E1_{g}_local", g, LOCAL, 100, TABLE2_SEQ, ["iterative", "ch-naive", "ch-iterative"],
                     note="Tabelle 2, lokal", **R))
        p.append(exp(f"E1_{g}_local_naive", g, LOCAL, 20, TABLE2_SEQ, ["naive"], note="Tabelle 2, lokal, naive", **SLOW))
        p.append(exp(f"E1_{g}_nonlocal", g, NONLOCAL, 40, TABLE2_SEQ, ["ch-naive", "ch-iterative"],
                     note="Tabelle 2, nicht lokal", **R))
        p.append(exp(f"E1_{g}_nonlocal_slow", g, NONLOCAL, 20, TABLE2_SEQ, ["naive", "iterative"],
                     note="Tabelle 2, nicht lokal, naive + iterative", **SLOW))
    for perm in itertools.permutations(["atm", "post_box", "bank"]):
        p.append(exp(f"E2_full_{'-'.join(perm)}", "full", LOCAL, 100, list(perm), ["ch-naive", "ch-iterative"],
                     note="Tabelle 3", **R))
    for k in range(1, 7):
        p.append(exp(f"E3_full_c{k}", "full", LOCAL, 100, TABLE4_SEQ[:k], ["ch-naive", "ch-iterative"],
                     note="Tabelle 4", **R))
    for m in range(3, 9):
        meth = []
        if m <= 5: meth.append("ch-iterative+enum")
        if m <= 6: meth.append("ch-iterative+bound")
        if m <= 7: meth.append("ch-iterative+prefix")
        meth += ["ch-iterative+subset", "ch-naive+subset"]
        if m <= 5: meth.append("iterative+subset")
        p.append(exp(f"E4_comp_free{m}", "comp", LOCAL, 30, FREE_SEQ[:m], meth, order="free",
                     timeout=30, skip_after=3, note="freie Reihenfolge", **R))
    for d0 in (300, 450, 600, 900, 1200):
        p.append(exp(f"E5_full_d{d0}", "full", LOCAL, 100, TABLE2_SEQ, ["iterative", "ch-iterative"],
                     d_start=d0, note=f"D'_0 = {d0} s", **R))
    return p


def plan_rules():
    """E6: teilweise vorgegebene Reihenfolge (von frei bis fest)"""
    R = dict(repeat=5, warmup=5, repeat_below=500, timeout=30, skip_after=3)
    sets = [  # (Name, Regeln, erlaubte Reihenfolgen)
        ("free", "", 720),
        ("chain3", "0<1;1<2", 120),
        ("pairs3", "0<1;2<3;4<5", 90),
        ("chains2x3", "0<1;1<2;3<4;4<5", 20),
        ("fixed", "0<1;1<2;2<3;3<4;4<5", 1),
    ]
    p = []
    for name, rules, n_orders in sets:
        meth = ["ch-iterative+bound", "ch-iterative+prefix", "ch-iterative+subset", "ch-naive+subset"]
        if n_orders <= 120:   # sonst über Zeitlimit
            meth.insert(0, "ch-iterative+enum")
        p.append(exp(f"E6_comp_rules_{name}", "comp", LOCAL, 30, FREE_SEQ[:6], meth, order="free", rules=rules,
                     note=f"Teilordnung {name} ({n_orders} erlaubte Reihenfolgen)", **R))
    return p


def plan_extra():
    """Nachmessungen: naive ungestört, feinere D'_0-Reihe, subset bei fester Reihenfolge"""
    R = dict(repeat=5, warmup=5, repeat_below=500)
    SLOW = dict(repeat=1, warmup=1, timeout=300)
    fixed = "0<1;1<2;2<3"
    p = [
        exp("A_full_local_naive", "full", LOCAL, 20, TABLE2_SEQ, ["naive"], note="Tabelle 2, lokal, naive", **SLOW),
        exp("A_full_nonlocal_slow", "full", NONLOCAL, 20, TABLE2_SEQ, ["naive", "iterative"],
            note="Tabelle 2, nicht lokal, naive + iterative", **SLOW),
    ]
    for d0 in (700, 800, 1000, 1100):
        p.append(exp(f"B_full_d{d0}", "full", LOCAL, 100, TABLE2_SEQ, ["iterative", "ch-iterative"],
                     d_start=d0, note=f"D'_0 = {d0} s", **R))
    for g in ("full", "comp"):
        for q, tag, lim in ((LOCAL, "local", 100), (NONLOCAL, "nonlocal", 40)):
            p.append(exp(f"C_{g}_{tag}_subset", g, q, lim, TABLE2_SEQ,
                         ["ch-iterative+enum", "ch-naive+subset", "ch-iterative+subset"], order="free",
                         rules=fixed, note="Tabelle 2 mit subset (Reihenfolge per Regeln fest)", **R))
    return p


PLANS = {"trial": plan_trial, "full": plan_full, "rules": plan_rules, "extra": plan_extra}


def file_info(path: Path, hash_it: bool):
    """Größe und Änderungszeit bzw. SHA-256"""
    if not path.exists():
        return {"path": str(path), "missing": True}
    st = path.stat()
    info = {"path": str(path.relative_to(ROOT)) if path.is_relative_to(ROOT) else str(path),
            "bytes": st.st_size, "modified": dt.datetime.fromtimestamp(st.st_mtime).isoformat(timespec="seconds")}
    if hash_it:
        info["sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
    return info


def write_subset(src: Path, limit: int, dst: Path):
    """Kopfzeile + erste limit Anfragen"""
    lines = src.read_text(encoding="utf-8").splitlines()
    dst.write_text("\n".join(lines[: limit + 1]) + "\n", encoding="utf-8")


def command(e, run_dir: Path, qfile: Path, pin_core: int):
    data, ch = GRAPHS[e["graph"]]
    d = run_dir / e["name"]
    cmd = [str(BENCH), "--data", data, "--ch", ch, "--queries", str(qfile),
           "--seq", ";".join(e["seq"]), "--order", e["order"], "--route", ",".join(e["methods"]),
           "--warmup", str(e["warmup"]), "--repeat", str(e["repeat"]), "--repeat-below", str(e["repeat_below"]),
           "--timeout", str(e["timeout"]), "--d-start", str(e["d_start"]), "--out", str(d / "result.csv"), "--json", str(d / "summary.json"),
           "--label", e["name"]]
    if e.get("rules"):
        cmd += ["--rules", e["rules"]]
    if e["skip_after"]:
        cmd += ["--skip-after-timeouts", str(e["skip_after"])]
    if pin_core >= 0:
        cmd += ["--pin-core", str(pin_core)]
    return cmd


def overview(run_dir: Path, plan):
    """overview.csv aus allen vorhandenen summary.json"""
    rows = []
    for e in plan:
        f = run_dir / e["name"] / "summary.json"
        if not f.exists():
            continue
        j = json.loads(f.read_text(encoding="utf-8"))
        for name, m in j.get("methods", {}).items():
            t, tc, pops = m["time_ms"], m["time_ms_common"], m["pops"]
            rows.append({
                "experiment": e["name"], "graph": e["graph"], "queries": j["queries"]["count"],
                "stops": len(e["seq"]), "order": e["order"], "rules": e.get("rules", ""), "d_start_s": e["d_start"], "method": name,
                "status": " ".join(f"{k}:{v}" for k, v in m["status"].items()),
                "n_ok": t["n"], "time_mean_ms": round(t["mean"], 3), "time_sd_ms": round(t["sd"], 3),
                "time_median_ms": round(t["median"], 3), "time_p95_ms": round(t["p95"], 3),
                "n_common": tc["n"], "time_common_mean_ms": round(tc["mean"], 3),
                "pops_mean": round(pops["mean"]), "pops_common_mean": round(m["pops_common"]["mean"]),
                "phases_mean": round(m["phases"]["mean"], 2),
                "states_mean": round(m["states"]["mean"]) if "states" in m else "",
                "cost_mismatches": j["queries"]["cost_mismatches"],
            })
    if rows:
        with open(run_dir / "overview.csv", "w", newline="", encoding="utf-8") as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
            w.writeheader()
            w.writerows(rows)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--plan", choices=PLANS, default="trial")
    ap.add_argument("--only", default="", help="nur Experimente, deren Name so beginnt (Komma-Liste)")
    ap.add_argument("--pin-core", type=int, default=2, help="logischer Kern fuer bench (-1 = nicht binden)")
    ap.add_argument("--out", default="../messungen", help="Oberordner der Laeufe (relativ zu Bachelor-temp)")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()

    plan = PLANS[a.plan]()
    if a.only:
        pre = tuple(x for x in a.only.split(",") if x)
        plan = [e for e in plan if e["name"].startswith(pre)]
    stamp = dt.datetime.now().strftime("%Y%m%d_%H%M")
    run_dir = ROOT / a.out / f"{stamp}_{a.plan}"
    if not a.dry_run:
        (run_dir / "queries").mkdir(parents=True, exist_ok=True)

    manifest = {
        "plan": a.plan, "only": a.only, "started": dt.datetime.now().isoformat(timespec="seconds"),
        "driver_command": " ".join([sys.executable] + sys.argv), "pin_core": a.pin_core,
        "bench": file_info(BENCH, False),
        "graphs": {g: [file_info(ROOT / p, False) for p in v] for g, v in GRAPHS.items()},
        "query_sets": [file_info(ROOT / q, True) for q in (LOCAL, NONLOCAL)],
        "experiments": [],
    }
    t_plan = time.time()
    for i, e in enumerate(plan, 1):
        qfile = run_dir / "queries" / f"{Path(e['queries']).stem}_first{e['limit']}.csv"
        cmd = command(e, run_dir, qfile, a.pin_core)
        if a.dry_run:
            print(" ".join(f'"{c}"' if (" " in c or ";" in c) else c for c in cmd))
            continue
        write_subset(ROOT / e["queries"], e["limit"], qfile)
        d = run_dir / e["name"]
        d.mkdir(exist_ok=True)
        print(f"[{i}/{len(plan)}] {e['name']} ({e['note']}) ... ", end="", flush=True)
        t0 = time.time()
        with open(d / "bench.log", "w", encoding="utf-8") as out, open(d / "progress.log", "w", encoding="utf-8") as err:
            rc = subprocess.call(cmd, cwd=ROOT, stdout=out, stderr=err)
        secs = time.time() - t0
        print(f"exit {rc}, {secs:.0f} s (plan {(time.time() - t_plan) / 60:.1f} min)", flush=True)
        manifest["experiments"].append({**e, "command": cmd, "exit_code": rc, "seconds": round(secs, 1),
                                        "query_file": file_info(qfile, True)})
        manifest["finished"] = dt.datetime.now().isoformat(timespec="seconds")
        (run_dir / "manifest.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False), encoding="utf-8")
        try:
            overview(run_dir, plan)
        except Exception as ex:
            print(f"  (overview failed: {ex})", flush=True)
    if not a.dry_run:
        print(f"done: {run_dir}")


if __name__ == "__main__":
    main()
