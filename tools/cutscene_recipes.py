#!/usr/bin/env python3
"""Resolve how each authored cutscene (ANIMCUTSCENE_* Kismet sequence) is reached in LE1.

Reads LexDump output under reference/extracted (kismet/, streams/streams.tsv) and writes
reference/extracted/cutscenes/recipes.json + recipes.tsv: for every cutscene, the events that start
it, the remote events and who fires them, the plot checks on the way (with plot DB names), and the
persistent map + streaming states that make its level visible.

    python tools/cutscene_recipes.py
"""
import csv, json, re, collections
from pathlib import Path

REF = Path(__file__).resolve().parent.parent / "reference" / "extracted"
OP = re.compile(r"^(\s*)#(\d+) (\S+) ?(.*)$")
SEQ = re.compile(r"^(\s*)=== #(\d+) (\S+) (\S+)$")
OUT = re.compile(r"^\s+out '(.*)' -> (.*)$")
PLOT_OPS = ("BioSeqAct_PMCheckState", "BioSeqAct_PMCheckConditional", "BioSeqAct_PMCheckInt",
            "BioSeqAct_PMCheckFloat", "BioSeqAct_PMExecuteTransition")
EVENT_HINT = ("SeqEvent", "BioSeqEvt")


def parse(path):
    """objects: id -> dict(cls, props, outs[(desc,[ids])], seq=owning sequence id); seqs: id -> path."""
    objs, seqs, stack, cur = {}, {}, [], None
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        m = SEQ.match(line)
        if m:
            depth = len(m.group(1)) // 2
            stack = stack[:depth] + [int(m.group(2))]
            seqs[int(m.group(2))] = m.group(4)
            continue
        m = OUT.match(line)
        if m and cur is not None:
            objs[cur]["outs"].append((m.group(1), [int(t.split(":")[0][1:]) for t in m.group(2).split(", ") if t[1:].split(":")[0].isdigit()]))
            continue
        m = OP.match(line)
        if m and not line.lstrip().startswith(("var ", "evt ", "out ", "->")):
            cur = int(m.group(2))
            objs.setdefault(cur, {"cls": m.group(3), "props": m.group(4), "outs": [], "seq": stack[-1] if stack else None})
    return objs, seqs


def prop(props, name):
    m = re.search(rf"\b{name}=(\"[^\"]*\"|\S+)", props)
    return m.group(1).strip('"') if m else None


def main():
    plotdb = json.loads((REF / "plotdb" / "le1.json").read_text(encoding="utf-8"))
    names = {}
    for kind in ("Bools", "Ints", "Floats", "Conditionals", "Transitions"):
        for e in plotdb.get(kind.lower(), []):
            names[(kind, e.get("plotid"))] = e.get("label")

    files = {p.stem: parse(p) for p in sorted((REF / "kismet").glob("*.txt"))}
    # remote event name -> [(package, firing op, owning sequence path)]
    fired = collections.defaultdict(list)
    for pkg, (objs, seqs) in files.items():
        for i, o in objs.items():
            if o["cls"] == "SeqAct_ActivateRemoteEvent":
                fired[(prop(o["props"], "EventName") or "").lower()].append((pkg, i))

    streams = list(csv.DictReader(open(REF / "streams" / "streams.tsv", encoding="utf-8"), delimiter="\t"))

    def plot_desc(o):
        idx = prop(o["props"], "m_nIndex")
        kind = {"BioSeqAct_PMCheckState": "Bools", "BioSeqAct_PMCheckConditional": "Conditionals",
                "BioSeqAct_PMCheckInt": "Ints", "BioSeqAct_PMCheckFloat": "Floats",
                "BioSeqAct_PMExecuteTransition": "Transitions"}[o["cls"]]
        comment = prop(o["props"], "m_aObjComment")
        return {"op": o["cls"].replace("BioSeqAct_PM", ""), "id": int(idx) if idx else None,
                "name": names.get((kind, int(idx) if idx else None)), "comment": comment}

    def upstream(objs, target, hops=12):
        """Walk backward from target; return (events, plot ops) feeding it inside one package."""
        rev = collections.defaultdict(list)
        for i, o in objs.items():
            for desc, tos in o["outs"]:
                for t in tos:
                    rev[t].append((i, desc))
        events, plots, seen, frontier = [], [], {target}, [target]
        for _ in range(hops):
            nxt = []
            for f in frontier:
                for src, desc in rev.get(f, []):
                    if src in seen:
                        continue
                    seen.add(src)
                    o = objs[src]
                    if o["cls"] in PLOT_OPS:
                        d = plot_desc(o); d["branch"] = desc; plots.append(d)
                    if o["cls"].startswith(EVENT_HINT):
                        events.append({"cls": o["cls"], "event": prop(o["props"], "EventName"),
                                       "comment": prop(o["props"], "m_aObjComment"), "id": src})
                    nxt.append(src)
            frontier = nxt
        return events, plots

    recipes = []
    for pkg, (objs, seqs) in files.items():
        for sid, path in seqs.items():
            leaf = path.split(".")[-1]
            if not re.match(r"(REF_)?ANIMCUTSCENE_", leaf, re.I) or pkg.upper().endswith("_LOC_INT"):
                continue
            # The sequence's entry is the parent's links into it, so walk up from the Sequence op.
            events, plots = upstream(objs, sid)
            remote = [e["event"] for e in events if e["cls"] == "SeqEvent_RemoteEvent" and e["event"]]
            callers = []
            for r in remote:
                for cpkg, cid in fired.get(r.lower(), []):
                    if cpkg == pkg:
                        continue
                    cobjs, cseqs = files[cpkg]
                    ce, cp = upstream(cobjs, cid)
                    callers.append({"event": r, "package": cpkg, "sequence": cseqs.get(cobjs[cid]["seq"]),
                                    "events": ce, "plots": cp})
            vis = [s for s in streams if pkg.lower() in s["visible"].lower().split(",")]
            interp_len = sum(float(prop(o["props"], "InterpLength") or 0) for o in objs.values()
                             if o["cls"] == "InterpData" and o["seq"] == sid)
            recipes.append({"cutscene": leaf, "package": pkg, "sequence": path, "seconds": round(interp_len, 1),
                            "events": events, "plots": plots, "callers": callers,
                            "persistent": sorted({s["package"] for s in vis}),
                            "states": sorted({s["state"] for s in vis})})

    out = REF / "cutscenes"
    out.mkdir(exist_ok=True)
    (out / "recipes.json").write_text(json.dumps(recipes, indent=1), encoding="utf-8")
    with open(out / "recipes.tsv", "w", encoding="utf-8") as f:
        f.write("cutscene\tpackage\tseconds\tentry\tfired_from\tplot_checks\tpersistent\tstates\n")
        for r in sorted(recipes, key=lambda r: r["package"]):
            entry = ",".join(sorted({e["event"] or e["cls"] for e in r["events"]}))
            fired_from = ",".join(sorted({c["package"] for c in r["callers"]}))
            pl = {p["id"] for p in r["plots"]} | {p["id"] for c in r["callers"] for p in c["plots"]}
            f.write(f"{r['cutscene']}\t{r['package']}\t{r['seconds']}\t{entry}\t{fired_from}\t{len(pl)}\t"
                    f"{','.join(r['persistent'])}\t{','.join(r['states'][:4])}\n")
    print(f"{len(recipes)} cutscenes -> {out}")


if __name__ == "__main__":
    main()
