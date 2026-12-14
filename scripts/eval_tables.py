#!/usr/bin/env python3
"""LaTeX-Tabellen fuer Kapitel 8 (Evaluation) aus den Messordnern erzeugen.

    python scripts/eval_tables.py --full ../messungen/20261211_1256_full \
                                  --rules ../messungen/20261211_1541_rules \
                                  [--extra ../messungen/<Zeitstempel>_extra] \
                                  --out ../Ausarbeitung/tabellen

Liest je Experiment summary.json (bench --json) und schreibt je Tabelle eine Datei
eval_*.tex, die 08_evaluation.tex mit \\input einbindet. Nach einer Nachmessung: Skript erneut
ausfuehren (die .tex-Dateien nicht von Hand aendern, sondern hier).
Werte der Vorlage (Eisner & Funke 2012, Tabellen 2-4) sind unten fest eingetragen.
"""

import argparse
import json
from pathlib import Path

# ---- Vorlage (Eisner & Funke 2012) ----
EF_NODES = 15_015_877
EF = {  # Tabelle 2: (Zeit-Mittel ms, sd ms, Pops)
    "local": {"naive": (23449, 272, 61.49e6), "iterative": (650, 398, 1.960e6),
              "ch-naive": (1404, 14, 1.782e6), "ch-iterative": (43, 28, 59189)},
    "nonlocal": {"naive": (26855, 1043, 71.36e6), "iterative": (21365, 4206, 57.67e6),
                 "ch-naive": (1565, 52, 2.012e6), "ch-iterative": (1259, 249, 1.637e6)},
}
EF_T3 = {  # Tabelle 3: je Permutation (ch-naive ms, sd, ch-iterative ms, sd)
    ("atm", "post_box", "bank"): (1031, 16, 33, 22), ("atm", "bank", "post_box"): (898, 17, 31, 21),
    ("post_box", "atm", "bank"): (1097, 19, 34, 23), ("post_box", "bank", "atm"): (1152, 23, 34, 22),
    ("bank", "atm", "post_box"): (957, 18, 32, 21), ("bank", "post_box", "atm"): (1143, 20, 35, 23),
}
EF_T4 = {"ch-naive": [491, 1177, 1769, 2279, 2636, 2981],             # Tabelle 4
         "ch-iterative": [19, 37, 52, 65, 75, 85]}

METHODS4 = ["naive", "iterative", "ch-naive", "ch-iterative"]
CLASS_TEX = {"atm": "atm", "post_box": "post box", "bank": "bank", "gas_station": "gas station",
             "supermarket": "supermarket", "bakery": "bakery", "pharmacy": "pharmacy",
             "post_office": "post office"}


def load(d: Path, name: str):
    f = d / name / "summary.json"
    return json.loads(f.read_text(encoding="utf-8")) if f.exists() else None


def method(j, m):
    return j["methods"].get(m) if j else None


def n(x, dec=0):
    """Zahl fuer siunitx: \\num{...}."""
    return f"\\num{{{x:.{dec}f}}}"


def t_ms(x):
    """Zeit in ms: ab 100 ganzzahlig, darunter eine Nachkommastelle."""
    return n(x, 0 if x >= 100 else 1)


def mio(x):
    """Pops in Millionen mit passender Genauigkeit."""
    v = x / 1e6
    return n(v, 1 if v >= 10 else 2 if v >= 1 else 3)


def mean_sd(st):
    return f"{t_ms(st['mean'])} ({t_ms(st['sd'])})"


def write(out: Path, name: str, body: str, source: str):
    # Tabellen hoechstens so breit wie die Zeile: \resizebox nur, wenn die natuerliche Breite
    # (\width) groesser ist als \linewidth (sonst Originalgroesse).
    body = body.replace("\\begin{tabular}{", "\\resizebox{\\ifdim\\width>\\linewidth\\linewidth\\else\\width\\fi}{!}{%\n  \\begin{tabular}{")
    body = body.replace("\\end{tabular}", "\\end{tabular}}")
    out.mkdir(parents=True, exist_ok=True)
    (out / name).write_text(f"% generiert von Bachelor-temp/scripts/eval_tables.py - nicht von Hand aendern\n"
                            f"% Quelle: {source}\n{body}", encoding="utf-8")


# ---------------------------------------------------------------------------------------
def table_setup(full: Path, out: Path):
    j = load(full, "E1_full_local")
    m = j["measurement"]
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Experimental setup}
  \label{tab:eval_setup}
  \begin{tabularx}{\textwidth}{lX}
    \toprule
    CPU & AMD Ryzen 7 3800X (8 cores, 16 threads), 15.9\,GB RAM, Windows 11 \\
    Build & """ + j["build"].split(" | git")[0].replace("_", r"\_").replace("|", ",") + r""" \\
    Execution & single thread, pinned to one logical core, high process priority \\
    Road network & OpenStreetMap, Geofabrik extract of Germany (file date 2026-06-09) \\
    Graphs & uncompressed: \num{34305521} nodes, \num{68360639} edges; compressed: \num{8523352} nodes, \num{18997217} edges (\cref{tab:graphgroessen}) \\
    Queries & local: 100 random queries, network distance 40--50\,km (seed 42);
              non-local: 40 queries, 400--500\,km (seed 43); generated as in \textcite{EisnerFunke2012} \\
    Protocol & per method """ + str(m["warmup"]) + r""" warm-up queries, then all queries in one pass;
               runs below """ + f"{m['repeat_below_ms']:.0f}" + r"""\,ms repeated """ + str(m["repeat"]) + r""" times (median);
               time = search including route reconstruction, without query preparation \\
    Metric & travel time \\
    \bottomrule
  \end{tabularx}
\end{table}
"""
    write(out, "eval_setup.tex", body, f"{full}/E1_full_local/summary.json (build, machine, measurement)")


# ---------------------------------------------------------------------------------------
def table_fixed(full: Path, out: Path, extra: Path | None):
    """Tabelle 2 der Vorlage: feste Reihenfolge, lokal / nicht lokal."""
    def ours(graph, kind, m):
        fast = load(full, f"E1_{graph}_{kind}")
        slow_name = f"{graph}_{kind}_naive" if kind == "local" else f"{graph}_{kind}_slow"
        slow = (load(extra, f"A_{slow_name}") if extra else None) or load(full, f"E1_{slow_name}")
        return method(fast, m) or method(slow, m)

    rows = []
    for kind, title in (("local", "local (40--50\\,km)"), ("nonlocal", "non-local (400--500\\,km)")):
        rows.append(f"    \\multicolumn{{5}}{{l}}{{\\emph{{{title}}}}} \\\\")
        for label, graph in (("time [ms], uncompressed", "full"), ("time [ms], compressed", "comp")):
            cells = [mean_sd(ours(graph, kind, m)["time_ms"]) for m in METHODS4]
            rows.append(f"    \\quad {label} & " + " & ".join(cells) + r" \\")
        rows.append("    \\quad time [ms], E\\&F & " + " & ".join(
            f"{n(EF[kind][m][0])} ({n(EF[kind][m][1])})" for m in METHODS4) + r" \\")   # Vorlage: ganze ms
        for label, graph in (("PQ pops [$10^6$], uncompressed", "full"), ("PQ pops [$10^6$], compressed", "comp")):
            rows.append(f"    \\quad {label} & " + " & ".join(
                mio(ours(graph, kind, m)["pops"]["mean"]) for m in METHODS4) + r" \\")
        rows.append("    \\quad PQ pops [$10^6$], E\\&F & " + " & ".join(mio(EF[kind][m][2]) for m in METHODS4) + r" \\")
        if kind == "local":
            rows.append("    \\midrule")
    nq = lambda e: load(full, e)["queries"]["count"]
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Fixed order with the class vector $\seqvec$ = (atm, gas station, post box,
    supermarket): mean query time (standard deviation) and PQ pops, compared with
    \textcite[Table~2]{EisnerFunke2012} (E\&F). """ + \
        f"{nq('E1_full_local')} local / {nq('E1_full_nonlocal')} non-local queries; " + \
        f"\\verfahren{{naive}} and non-local \\verfahren{{iterative}} on the first {nq('E1_full_local_naive')} of them." + r"""}
  \label{tab:eval_fest}
  \small
  \begin{tabular}{lrrrr}
    \toprule
    & {\verfahren{naive}} & {\verfahren{iterative}} & {\verfahren{ch-naive}} & {\verfahren{ch-iterative}} \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "eval_fest.tex", body, f"{full}/E1_*/summary.json" + (f"; naive/slow full: {extra}/A_*" if extra else "") +
          "; E&F: Eisner & Funke 2012, Table 2")

    # Normiert: Pops je Knoten, us je Pop, Speedup gegenueber naive (unkomprimiert vs. Vorlage)
    rows = []
    for kind, title in (("local", "local"), ("nonlocal", "non-local")):
        rows.append(f"    \\multicolumn{{5}}{{l}}{{\\emph{{{title}}}}} \\\\")
        o = {m: ours("full", kind, m) for m in METHODS4}
        rows.append("    \\quad pops per node, ours & " + " & ".join(
            n(o[m]["pops"]["mean"] / 34305521, 4) for m in METHODS4) + r" \\")
        rows.append("    \\quad pops per node, E\\&F & " + " & ".join(
            n(EF[kind][m][2] / EF_NODES, 4) for m in METHODS4) + r" \\")
        rows.append("    \\quad \\si{\\micro\\second} per pop, ours & " + " & ".join(
            n(o[m]["time_ms"]["mean"] * 1000 / o[m]["pops"]["mean"], 2) for m in METHODS4) + r" \\")
        rows.append("    \\quad \\si{\\micro\\second} per pop, E\\&F & " + " & ".join(
            n(EF[kind][m][0] * 1000 / EF[kind][m][2], 2) for m in METHODS4) + r" \\")
        rows.append("    \\quad speed-up over naive, ours & " + " & ".join(
            n(o["naive"]["time_ms"]["mean"] / o[m]["time_ms"]["mean"], 1) for m in METHODS4) + r" \\")
        rows.append("    \\quad speed-up over naive, E\\&F & " + " & ".join(
            n(EF[kind]["naive"][0] / EF[kind][m][0], 1) for m in METHODS4) + r" \\")
        if kind == "local":
            rows.append("    \\midrule")
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Values of \cref{tab:eval_fest} normalized to the graph size (uncompressed graph,
    \num{34.3} million nodes, against \num{15.0} million in E\&F): PQ pops per graph node,
    time per pop and speed-up over \verfahren{naive}.}
  \label{tab:eval_fest_normiert}
  \small
  \begin{tabular}{lrrrr}
    \toprule
    & {\verfahren{naive}} & {\verfahren{iterative}} & {\verfahren{ch-naive}} & {\verfahren{ch-iterative}} \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "eval_fest_normiert.tex", body, f"{full}/E1_full_*/summary.json; E&F Table 2, 15 015 877 nodes")


# ---------------------------------------------------------------------------------------
def table_permutations(full: Path, out: Path):
    """Tabelle 3 der Vorlage: Permutationen von (atm, post box, bank)."""
    import itertools
    res = []
    for perm in itertools.permutations(["atm", "post_box", "bank"]):
        j = load(full, f"E2_full_{'-'.join(perm)}")
        if j:
            res.append((perm, j))
    sizes = {}
    for perm, j in res:
        for c, s in zip(perm, j["queries"]["stop_sizes"]):
            sizes[c] = s
    rows = []
    for perm, j in res:
        a, b = method(j, "ch-naive"), method(j, "ch-iterative")
        ef = EF_T3[tuple(perm)]
        rows.append("    (" + ", ".join(CLASS_TEX[c] for c in perm) + ") & " +
                    f"{mean_sd(a['time_ms'])} & {mio(a['pops']['mean'])} & {n(ef[0])} ({n(ef[1])}) & "
                    f"{mean_sd(b['time_ms'])} & {mio(b['pops']['mean'])} & {n(ef[2])} ({n(ef[3])}) \\\\")
    efn = [v[0] for v in EF_T3.values()]
    efi = [v[2] for v in EF_T3.values()]
    tn = [method(j, "ch-naive")["time_ms"]["mean"] for _, j in res]
    ti = [method(j, "ch-iterative")["time_ms"]["mean"] for _, j in res]
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Influence of the class order: all permutations of (atm, post box, bank), """ + \
        f"{res[0][1]['queries']['count']} local queries, uncompressed graph. Class sizes: " + \
        ", ".join(f"{CLASS_TEX[c]} \\num{{{s}}}" for c, s in sorted(sizes.items(), key=lambda x: x[1])) + \
        r""" nodes. Mean time [ms] (standard deviation) and PQ pops [$10^6$]; E\&F: times from
    \textcite[Table~3]{EisnerFunke2012}, class sizes there atm \num{4201}, bank \num{18425}, post box \num{40857}.}
  \label{tab:eval_reihenfolge}
  \small
  \begin{tabular}{lrrrrrr}
    \toprule
    & \multicolumn{3}{c}{\verfahren{ch-naive}} & \multicolumn{3}{c}{\verfahren{ch-iterative}} \\
    \cmidrule(lr){2-4}\cmidrule(lr){5-7}
    class vector & {time} & {pops} & {E\&F} & {time} & {pops} & {E\&F} \\
    \midrule
""" + "\n".join(rows) + r"""
    \midrule
    slowest / fastest & \multicolumn{2}{c}{""" + n(max(tn) / min(tn), 2) + r"""} & """ + n(max(efn) / min(efn), 2) + \
        r""" & \multicolumn{2}{c}{""" + n(max(ti) / min(ti), 2) + r"""} & """ + n(max(efi) / min(efi), 2) + r""" \\
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "eval_reihenfolge.tex", body, f"{full}/E2_full_*/summary.json; E&F Table 3")


# ---------------------------------------------------------------------------------------
def table_numstops(full: Path, out: Path):
    """Tabelle 4 der Vorlage: Laenge des Klassenvektors 1..6."""
    js = [load(full, f"E3_full_c{k}") for k in range(1, 7)]
    seq = js[-1]["queries"]["sequence"].split(";")
    sizes = js[-1]["queries"]["stop_sizes"]
    rows = []
    for m in ("ch-naive", "ch-iterative"):
        rows.append(f"    \\verfahren{{{m}}}, ours & " + " & ".join(t_ms(method(j, m)["time_ms"]["mean"]) for j in js) + r" \\")
        rows.append(f"    \\verfahren{{{m}}}, E\\&F & " + " & ".join(n(x) for x in EF_T4[m]) + r" \\")
        rows.append(f"    \\verfahren{{{m}}}, pops [$10^6$] & " + " & ".join(mio(method(j, m)["pops"]["mean"]) for j in js) + r" \\")
        if m == "ch-naive":
            rows.append("    \\midrule")
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Influence of the number of stops $l$: mean time [ms] and PQ pops, """ + \
        f"{js[0]['queries']['count']}" + r""" local queries, uncompressed graph, compared with
    \textcite[Table~4]{EisnerFunke2012}, with the classes parking~65282, restaurant~53073, post box~40857,
    supermarket~21411, bakery~18527, bank~18425 POIs there. Our class
    vector of length $l$ consists of the first $l$ classes of (""" + \
        ", ".join(f"{CLASS_TEX[c]}~{s}" for c, s in zip(seq, sizes)) + r""" nodes).}
  \label{tab:eval_anzahl}
  \small
  \begin{tabular}{lrrrrrr}
    \toprule
    $l$ & {1} & {2} & {3} & {4} & {5} & {6} \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "eval_anzahl.tex", body, f"{full}/E3_full_c*/summary.json; E&F Table 4")

    # Diagramm (pgfplots), log. y-Achse
    def coords(vals):
        return " ".join(f"({k},{v:.1f})" for k, v in enumerate(vals, 1))
    ours = {m: [method(j, m)["time_ms"]["mean"] for j in js] for m in ("ch-naive", "ch-iterative")}
    body = r"""\begin{figure}[htbp]
  \centering
  \begin{tikzpicture}
    \begin{semilogyaxis}[width=0.8\textwidth, height=6cm, xlabel={number of stops $l$},
        ylabel={mean query time [ms]}, xtick={1,...,6}, legend style={at={(0.5,-0.3)}, anchor=north, legend columns=2},
        legend cell align=left, grid=major]
      \addplot[mark=*, thick] coordinates {""" + coords(ours["ch-naive"]) + r"""};
      \addlegendentry{\verfahren{ch-naive}}
      \addplot[mark=o, thick, dashed] coordinates {""" + coords(EF_T4["ch-naive"]) + r"""};
      \addlegendentry{\verfahren{ch-naive}, E\&F}
      \addplot[mark=square*, thick, blue] coordinates {""" + coords(ours["ch-iterative"]) + r"""};
      \addlegendentry{\verfahren{ch-iterative}}
      \addplot[mark=square, thick, dashed, blue] coordinates {""" + coords(EF_T4["ch-iterative"]) + r"""};
      \addlegendentry{\verfahren{ch-iterative}, E\&F}
    \end{semilogyaxis}
  \end{tikzpicture}
  \caption{Query time over the number of stops (data of \cref{tab:eval_anzahl}).}
  \label{fig:eval_anzahl}
\end{figure}
"""
    write(out, "eval_anzahl_plot.tex", body, f"{full}/E3_full_c*/summary.json; E&F Table 4")


# ---------------------------------------------------------------------------------------
FREE_METHODS = [("ch-iterative+enum", "enum"), ("ch-iterative+bound", "bound"), ("ch-iterative+prefix", "prefix"),
                ("ch-iterative+subset", "subset"), ("ch-naive+subset", "subset, naive bound"),
                ("iterative+subset", "subset, no CH")]


def cell_median(mm, total):
    """Median [ms]; nicht alle geloest -> Median der geloesten mit Anzahl; nicht gemessen -> --."""
    if mm is None:
        return "--"
    ok = mm["status"].get("ok", 0)
    v = t_ms(mm["time_ms"]["median"])
    return v if ok == total else f"{v}\\textsuperscript{{{ok}/{total}}}"


def table_free(full: Path, out: Path):
    rows, plot = [], {k: [] for k, _ in FREE_METHODS}
    total = None
    for m in range(3, 9):
        j = load(full, f"E4_comp_free{m}")
        if not j:
            continue
        total = j["queries"]["count"]
        cells = [cell_median(method(j, k), total) for k, _ in FREE_METHODS]
        sub = method(j, "ch-naive+subset")
        rows.append(f"    {m} & {n(__import__('math').factorial(m))} & " + " & ".join(cells) +
                    f" & {mio(sub['states']['mean'])} \\\\")
        for k, _ in FREE_METHODS:
            mm = method(j, k)
            if mm and mm["status"].get("ok", 0) == total:
                plot[k].append((m, mm["time_ms"]["median"]))
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Free order: median query time [ms] of the order strategies (all with CH and
    iterative bound unless stated), """ + f"{total}" + r""" local queries, compressed graph,
    classes in this order: atm, gas station, post box, supermarket, bank, pharmacy, bakery,
    post office. A superscript $a/b$ means only $a$ of $b$ queries finished (time limit
    \SI{30}{\second}, method skipped after three time-outs); -- = not measured. Last column:
    reached states of \verfahren{subset} (mean, $10^6$).}
  \label{tab:eval_frei}
  \small
  \setlength{\tabcolsep}{4pt}
  \begin{tabular}{rr""" + "r" * len(FREE_METHODS) + r"""r}
    \toprule
    $l$ & {orders} & """ + " & ".join(f"{{{lbl}}}" for _, lbl in FREE_METHODS) + r""" & {states} \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "eval_frei.tex", body, f"{full}/E4_comp_free*/summary.json (time_ms.median, status, states)")

    styles = ["mark=*", "mark=square*", "mark=triangle*", "mark=o, thick", "mark=diamond*", "mark=x, dashed"]
    plots = []
    for (k, lbl), st in zip(FREE_METHODS, styles):
        if plot[k]:
            plots.append(f"      \\addplot[{st}] coordinates {{" + " ".join(f"({a},{b:.1f})" for a, b in plot[k]) + "};\n"
                         f"      \\addlegendentry{{{lbl}}}")
    body = r"""\begin{figure}[htbp]
  \centering
  \begin{tikzpicture}
    \begin{semilogyaxis}[width=0.8\textwidth, height=7cm, xlabel={number of stops $l$ (free order)},
        ylabel={median query time [ms]}, xtick={3,...,8}, legend style={at={(0.5,-0.22)}, anchor=north, legend columns=2},
        legend cell align=left, grid=major]
""" + "\n".join(plots) + r"""
    \end{semilogyaxis}
  \end{tikzpicture}
  \caption{Free order: query time over the number of stops (data of \cref{tab:eval_frei};
    only points where all queries finished).}
  \label{fig:eval_frei}
\end{figure}
"""
    write(out, "eval_frei_plot.tex", body, f"{full}/E4_comp_free*/summary.json")


# ---------------------------------------------------------------------------------------
def table_dstart(full: Path, out: Path, extra: Path | None):
    rows = []
    for d0 in (300, 450, 600, 700, 800, 900, 1000, 1100, 1200):
        j = load(full, f"E5_full_d{d0}") or (load(extra, f"B_full_d{d0}") if extra else None)
        if not j:
            continue
        it, ch = method(j, "iterative"), method(j, "ch-iterative")
        ladder = ", ".join(str(d0 * 2 ** k) for k in range(6) if d0 * 2 ** k <= 7200)
        rows.append(f"    {d0} & {ladder} & {n(it['rounds']['mean'], 2)} & {n(it['final_cap_s']['mean'])} & "
                    f"{mean_sd(it['time_ms'])} & {mio(it['pops']['mean'])} & {mean_sd(ch['time_ms'])} & {mio(ch['pops']['mean'])} \\\\")
    rt = load(full, "E5_full_d600")["route_time_s"]
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Influence of the first bound $\schranke_0$ of the iterative doubling (factor 2),
    fixed order as in \cref{tab:eval_fest}, 100 local queries, uncompressed graph. Optimal
    route time: mean """ + n(rt["mean"]) + r"""\,s, median """ + n(rt["median"]) + r"""\,s. Time [ms] mean (standard
    deviation), pops [$10^6$].}
  \label{tab:eval_dstart}
  \small
  \setlength{\tabcolsep}{4pt}
  \begin{tabular}{rlrrrrrr}
    \toprule
    & & & & \multicolumn{2}{c}{\verfahren{iterative}} & \multicolumn{2}{c}{\verfahren{ch-iterative}} \\
    \cmidrule(lr){5-6}\cmidrule(lr){7-8}
    $\schranke_0$ [s] & bounds [s] & {rounds} & {final $\schranke$ [s]} & {time} & {pops} & {time} & {pops} \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "eval_dstart.tex", body, f"{full}/E5_full_d*/summary.json" + (f"; {extra}/B_full_d*" if extra else ""))


# ---------------------------------------------------------------------------------------
def table_fixed_subset(extra: Path, out: Path):
    """Tabelle 2 mit subset: feste Reihenfolge ueber Regeln, Phasenverfahren (enum) vs. subset."""
    meths = [("ch-iterative+enum", "phase method"), ("ch-naive+subset", "subset, naive bound"),
             ("ch-iterative+subset", r"subset, iter.\ bound")]
    rows = []
    for kind, title in (("local", "local"), ("nonlocal", "non-local")):
        for graph, gl in (("full", "uncompressed"), ("comp", "compressed")):
            j = load(extra, f"C_{graph}_{kind}_subset")
            if not j:
                continue
            rows.append(f"    {title}, {gl} & " + " & ".join(
                f"{mean_sd(method(j, k)['time_ms'])} & {mio(method(j, k)['pops']['mean'])}" for k, _ in meths) + r" \\")
    if not rows:
        return
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Fixed order as in \cref{tab:eval_fest}, solved with the template's phase method
    (\verfahren{ch-iterative}) and with \verfahren{subset} (order prescribed by precedence rules);
    mean time [ms] (standard deviation) and PQ pops [$10^6$], same queries as in \cref{tab:eval_fest}.}
  \label{tab:eval_fest_subset}
  \small
  \setlength{\tabcolsep}{4pt}
  \begin{tabular}{l""" + "rr" * len(meths) + r"""}
    \toprule
    & """ + " & ".join(f"\\multicolumn{{2}}{{c}}{{{lbl}}}" for _, lbl in meths) + r""" \\
    """ + "".join(f"\\cmidrule(lr){{{2 + 2 * i}-{3 + 2 * i}}}" for i in range(len(meths))) + r"""
    & """ + " & ".join("{time} & {pops}" for _ in meths) + r""" \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "eval_fest_subset.tex", body, f"{extra}/C_*_subset/summary.json")


# ---------------------------------------------------------------------------------------
def table_rules(rules: Path, out: Path):
    sets = [("free", "none (free)", 720), ("chain3", "$s_1 < s_2 < s_3$", 120),
            ("pairs3", "$s_1 < s_2$, $s_3 < s_4$, $s_5 < s_6$", 90),
            ("chains2x3", "$s_1 < s_2 < s_3$, $s_4 < s_5 < s_6$", 20), ("fixed", "$s_1 < \\dots < s_6$ (fixed)", 1)]
    meths = FREE_METHODS[:5]
    rows, total = [], None

    def route_times(key):  # optimale Routenzeit je Anfrage [s]
        import csv
        f = rules / f"E6_comp_rules_{key}" / "result.csv"
        with open(f, encoding="utf-8") as fh:
            return {r["id"]: float(r["ch-naive+subset_time_s"]) for r in csv.DictReader(fh)}
    fixed_t = route_times("fixed")
    for key, label, orders in sets:
        j = load(rules, f"E6_comp_rules_{key}")
        if not j:
            continue
        total = j["queries"]["count"]
        sub = method(j, "ch-naive+subset")
        rt = route_times(key)
        gain = sum((fixed_t[q] - rt[q]) / fixed_t[q] for q in fixed_t) / len(fixed_t) * 100
        rows.append(f"    {label} & {n(orders)} & " + " & ".join(cell_median(method(j, k), total) for k, _ in meths) +
                    f" & {mio(sub['states']['mean'])} & {n(gain, 1)} \\\\")
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Partially prescribed order: six stops $s_1, \dots, s_6$ = (atm, gas station, post box,
    supermarket, bank, pharmacy) with different precedence rules; median query time [ms],
    """ + f"{total}" + r""" local queries, compressed graph; notation as in \cref{tab:eval_frei}.
    Last column: mean reduction of the optimal route time against the fixed order [\%].}
  \label{tab:eval_regeln}
  \small
  \setlength{\tabcolsep}{4pt}
  \begin{tabular}{lr""" + "r" * len(meths) + r"""rr}
    \toprule
    rules & {orders} & """ + " & ".join(f"{{{lbl}}}" for _, lbl in meths) + r""" & {states} & {gain} \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "eval_regeln.tex", body, f"{rules}/E6_comp_rules_*/summary.json")


# ---------------------------------------------------------------------------------------
# Anhang: ausfuehrliche Tabellen
CLASS_TAGS = {"atm": "amenity=atm", "gas_station": "amenity=fuel", "post_box": "amenity=post_box",
              "supermarket": "shop=supermarket", "bank": "amenity=bank", "pharmacy": "amenity=pharmacy",
              "bakery": "shop=bakery", "post_office": "amenity=post_office"}


def appendix_queries(full: Path, out: Path):
    rows = []
    for kind, title in (("local", "local"), ("nonlocal", "non-local")):
        j = load(full, f"E1_full_{kind}")
        rt, rl = j["route_time_s"], j["route_length_km"]
        rows.append(f"    {title} & {j['queries']['count']} & {n(rt['mean'] / 60, 1)} & {n(rt['min'] / 60, 1)}--{n(rt['max'] / 60, 1)} & "
                    f"{n(rl['mean'], 1)} & {n(rl['min'], 1)}--{n(rl['max'], 1)} \\\\")
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Query sets: optimal routes for the class vector (atm, gas station, post box,
    supermarket), uncompressed graph.}
  \label{tab:anh_anfragen}
  \small
  \begin{tabular}{lrrrrr}
    \toprule
    & & \multicolumn{2}{c}{route time [min]} & \multicolumn{2}{c}{route length [km]} \\
    \cmidrule(lr){3-4}\cmidrule(lr){5-6}
    query set & {queries} & {mean} & {range} & {mean} & {range} \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "anh_anfragen.tex", body, f"{full}/E1_full_*/summary.json (route_time_s, route_length_km)")

    # Klassen: Groessen aus stop_sizes
    sizes = {}
    for m in range(3, 9):
        j = load(full, f"E4_comp_free{m}")
        if j:
            sizes.update(zip(j["queries"]["sequence"].split(";"), j["queries"]["stop_sizes"]))
    rows = [f"    {CLASS_TEX[c]} & \\osmtag{{{CLASS_TAGS[c].replace('_', chr(92) + '_')}}} & {n(sz)} \\\\"
            for c, sz in sorted(sizes.items(), key=lambda x: -x[1])]
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Facility classes used in the experiments: OSM tag and number of POIs in Germany
    (all classes: \cref{anh:konfiguration}).}
  \label{tab:anh_klassen}
  \small
  \begin{tabular}{llr}
    \toprule
    class & OSM tag & {POIs} \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "anh_klassen.tex", body, f"{full}/E4_comp_free*/summary.json (stop_sizes)")

    # Speicher und Ladezeit
    rows = []
    for g, gl in (("full", "uncompressed"), ("comp", "compressed")):
        j = load(full, f"E1_{g}_local")
        d = j["dataset"]
        rows.append(f"    {gl} & {n(d['nodes'])} & {n(d['memory_total_mb'] / 1024, 2)} & {n(d['memory_hot_path_mb'] / 1024, 2)} & "
                    f"{n(j['workspace_mb'] / 1024, 2)} & {n(d['load_s'], 1)} \\\\")
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Memory of the loaded data set (graph, POIs, CH) and of the search workspace for the
    fixed order with four classes, and load time from disk.}
  \label{tab:anh_speicher}
  \small
  \begin{tabular}{lrrrrr}
    \toprule
    graph & {nodes} & {data set [GB]} & {of which search [GB]} & {workspace [GB]} & {load [s]} \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "anh_speicher.tex", body, f"{full}/E1_*_local/summary.json (dataset, workspace_mb)")


def detail_cells(mm):
    t = mm["time_ms"]
    return (f"{t_ms(t['mean'])} & {t_ms(t['sd'])} & {t_ms(t['min'])} & {t_ms(t['median'])} & {t_ms(t['p95'])} & "
            f"{t_ms(t['max'])} & {mio(mm['pops']['mean'])}")


DETAIL_HEAD = r"{mean} & {sd} & {min} & {median} & {p95} & {max} & {pops [$10^6$]}"


def appendix_fixed(full: Path, out: Path):
    rows = []
    for kind, title in (("local", "local"), ("nonlocal", "non-local")):
        for graph, gl in (("full", "uncompressed"), ("comp", "compressed")):
            rows.append(f"    \\multicolumn{{9}}{{l}}{{\\emph{{{title}, {gl}}}}} \\\\")
            fast = load(full, f"E1_{graph}_{kind}")
            slow = load(full, f"E1_{graph}_{kind}_naive" if kind == "local" else f"E1_{graph}_{kind}_slow")
            for m in METHODS4:
                mm = method(fast, m) or method(slow, m)
                rows.append(f"    \\quad \\verfahren{{{m}}} & {mm['time_ms']['n']} & {detail_cells(mm)} \\\\")
    body = r"""\begin{table}[htbp]
  \centering
  \caption{Distribution of the query times [ms] for \cref{tab:eval_fest}: mean, standard
    deviation, minimum, median, 95th percentile, maximum and mean PQ pops; $n$ = number of
    queries.}
  \label{tab:anh_fest}
  \small
  \setlength{\tabcolsep}{4pt}
  \begin{tabular}{lrrrrrrrr}
    \toprule
    method & {$n$} & """ + DETAIL_HEAD + r""" \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, "anh_fest.tex", body, f"{full}/E1_*/summary.json")


def appendix_free(d: Path, out: Path, names, label, caption, fname):
    rows = []
    for name, title in names:
        j = load(d, name)
        if not j:
            continue
        total = j["queries"]["count"]
        rows.append(f"    \\multicolumn{{9}}{{l}}{{\\emph{{{title}}}}} \\\\")
        for k, lbl in FREE_METHODS:
            mm = method(j, k)
            if not mm:
                continue
            ok = mm["status"].get("ok", 0)
            if ok == 0:
                rows.append(f"    \\quad {lbl} & 0/{total} & \\multicolumn{{7}}{{c}}{{--}} \\\\")
                continue
            rows.append(f"    \\quad {lbl} & {ok}/{total} & {detail_cells(mm)} \\\\")
    body = r"""\begin{table}[htbp]
  \centering
  \caption{""" + caption + r""" Query times [ms] over the solved queries; first column: solved
    queries within the time limit.}
  \label{""" + label + r"""}
  \small
  \setlength{\tabcolsep}{4pt}
  \begin{tabular}{lrrrrrrrr}
    \toprule
    strategy & {solved} & """ + DETAIL_HEAD + r""" \\
    \midrule
""" + "\n".join(rows) + r"""
    \bottomrule
  \end{tabular}
\end{table}
"""
    write(out, fname, body, f"{d}/{names[0][0].rsplit('_', 1)[0]}*/summary.json")


def appendix(full: Path, rules: Path, out: Path):
    appendix_queries(full, out)
    appendix_fixed(full, out)
    appendix_free(full, out, [(f"E4_comp_free{m}", f"$l = {m}$") for m in range(3, 9)], "tab:anh_frei",
                  r"Distribution of the query times for \cref{tab:eval_frei} (free order, compressed graph).",
                  "anh_frei.tex")
    appendix_free(rules, out, [("E6_comp_rules_free", "none (free)"), ("E6_comp_rules_chain3", "$s_1 < s_2 < s_3$"),
                               ("E6_comp_rules_pairs3", "$s_1 < s_2$, $s_3 < s_4$, $s_5 < s_6$"),
                               ("E6_comp_rules_chains2x3", "$s_1 < s_2 < s_3$, $s_4 < s_5 < s_6$"),
                               ("E6_comp_rules_fixed", "$s_1 < \\dots < s_6$ (fixed)")], "tab:anh_regeln",
                  r"Distribution of the query times for \cref{tab:eval_regeln} (partially prescribed order).",
                  "anh_regeln.tex")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--full", required=True, type=Path, help="Messordner des Plans full")
    ap.add_argument("--rules", required=True, type=Path, help="Messordner des Plans rules (E6)")
    ap.add_argument("--extra", type=Path, help="Messordner des Plans extra (Nachmessungen A/B/C)")
    ap.add_argument("--out", required=True, type=Path, help="Zielordner der .tex-Dateien")
    a = ap.parse_args()
    table_setup(a.full, a.out)
    table_fixed(a.full, a.out, a.extra)
    table_permutations(a.full, a.out)
    table_numstops(a.full, a.out)
    table_free(a.full, a.out)
    table_dstart(a.full, a.out, a.extra)
    if a.extra:
        table_fixed_subset(a.extra, a.out)
    table_rules(a.rules, a.out)
    appendix(a.full, a.rules, a.out)
    print("written:", ", ".join(sorted(p.name for p in a.out.glob("*.tex"))))


if __name__ == "__main__":
    main()
