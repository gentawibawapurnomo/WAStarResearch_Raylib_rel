"""Revision 2 analysis. Python 3.9+, standard library only. No timing data is imported."""
import csv
import hashlib
import html
import math
import statistics
import sys
from collections import defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
mean = statistics.fmean
geo = statistics.geometric_mean


def check(value, reason):
    if not value:
        raise ValueError(reason)


def load(path):
    with path.open(encoding="utf-8-sig", newline="") as f:
        return list(csv.DictReader(f))


def write(name, rows):
    rows = list(rows)
    if not rows:
        return
    with (dest / name).open("w", newline="", encoding="utf-8") as f:
        out = csv.DictWriter(f, fieldnames=rows[0])
        out.writeheader()
        out.writerows(rows)


def group(rows, *cols):
    groups = defaultdict(list)
    for r in rows:
        groups[tuple(r[k] for k in cols)].append(r)
    return groups


def average(rows, key):
    return mean(float(r[key]) for r in rows)


def table(title, rows):
    if not rows:
        return ""
    def cell(v):
        return f"{v:,.3f}" if isinstance(v, float) else html.escape(str(v))
    head = "".join(f"<th>{html.escape(k.replace('_', ' '))}</th>" for k in rows[0])
    body = "".join("<tr>" + "".join(f"<td>{cell(v)}</td>" for v in r.values()) + "</tr>" for r in rows)
    return f"<h2>{title}</h2><div><table><thead><tr>{head}</tr></thead><tbody>{body}</tbody></table></div>"


def review(plan):
    bb, ww, jobs, rr = [], [], {}, []
    ref = {r["job"]: r["sha256"] for r in load(ROOT / "config/expected_work.csv")}
    bfs = load(root/"bfs.csv") if (root/"bfs.csv").exists() else []
    check(all(x["reference"] == x["bfs"] for x in bfs), "BFS cost mismatch")
    fields = ("id", "optimal", "cost", "expanded", "reexpanded", "messages", "rounds")
    fingerprints = {}
    for job in plan:
        key = job["batch_id"]
        d = root/"batches"/key
        if not (d/"DONE").exists():
            continue
        b, = load(d/"batch.csv")
        q = load(d/"requests.csv")
        check(b["job"] == key and len(q) == int(job["npc_count"]), key)
        check(all(r["job"] == key and r["valid"] == "1" and int(r["id"]) == i
                  and 10*int(r["optimal"]) <= 10*int(r["cost"]) <= 12*int(r["optimal"])
                  and int(r["expanded"]) == int(r["unique_expanded"])+int(r["reexpanded"])
                  for i,r in enumerate(q,1)), "Invalid request in " + key)
        if b["mode"] in ("N", "QN"):
            check(all(r["reexpanded"] == "0" for r in q), "Closed state expanded twice")
        if b["mode"] == "P" and b["set"] != "plain":
            w = load(d/"workers.csv")
            check(len(w) == 8 and sum(int(r["expanded"]) for r in w) ==
                  sum(int(r["expanded"]) for r in q), "Worker count mismatch")
            check(sum(int(r["candidates"]) for r in w) == int(b["candidates"]), "Candidate mismatch")
            for worker in w:
                ww.append(dict(worker, set=b["set"], map=b["map"], quantum=b["quantum"],
                               barrier_pct=100*float(worker["barrier_ms"])/float(b["ms"]),
                               idle_pct=100*float(worker["idle_ms"])/float(b["ms"])))
        payload = "".join(",".join(row[k] for k in fields)+"\n" for row in q)
        digest = hashlib.sha256(payload.encode()).hexdigest()
        if profile == "REVIEW":
            check(digest == ref.get(key), "Deterministic work differs from S1 for " + key)
        fkey = (b["map"], b["n"], b["mode"].lstrip("Q") or "S", b["quantum"])
        check(fingerprints.setdefault(fkey, digest) == digest, "Serial / queue / plain mismatch")
        check(float(b["ms"]) > 0, "Nonpositive makespan")
        bb.append(b)
        rr.extend(q)
        jobs[key] = b
    complete = len(bb) == len(plan)
    if complete:
        check(len(bfs) == (525 if profile == "REVIEW" else 100), "BFS checks incomplete")
        check(len(rr) == (3450 if profile == "REVIEW" else 250), "Request total incomplete")
        check(len(ww) == (336 if profile == "REVIEW" else 32), "Worker logs incomplete")
    check(bb, "No completed batches to analyze yet")
    summary, per_map, ratios, detail, workers = [], [], [], [], []
    cols = ["ms","wait_ms","search_ms","p95","expanded","reexpanded","excess","peak_MiB","above_map_MiB","throughput_rps"]
    for (st,mode,cap,mp), runs in sorted(group(bb,"set","mode","quantum","map").items()):
        per_map.append(dict(set=st,mode=mode,cap=cap,map=mp,runs=len(runs),
                            **{k:average(runs,k) for k in cols}))
    for (st,mode,cap), maps in sorted(group(per_map,"set","mode","cap").items()):
        summary.append(dict(set=st,mode=mode,cap=cap,maps=len(maps),
                            **{k:average(maps,k) for k in cols}))
    for (st,mp,rep), rows in group(bb,"set","map","rep").items():
        if st=="sensitivity":
            continue
        t = {r["mode"]:float(r["ms"]) for r in rows}
        for x,y in [("S","P"),("S","N"),("S","Q"),("N","QN"),("N","P")]:
            if x in t and y in t:
                detail.append(dict(set=st,map=mp,rep=rep,ratio=x+"/"+y,speedup=t[x]/t[y]))
    by_map = [dict(set=st,map=mp,ratio=ratio,speedup=geo(r["speedup"] for r in rows))
              for (st,mp,ratio),rows in sorted(group(detail,"set","map","ratio").items())]
    for (st,ratio),rows in sorted(group(by_map,"set","ratio").items()):
        values=[r["speedup"] for r in rows]
        ratios.append(dict(set=st,ratio=ratio,maps=len(rows),geomean=geo(values),minimum=min(values),maximum=max(values)))
    for (st,cap,worker),rows in sorted(group(ww,"set","quantum","worker").items()):
        workers.append(dict(set=st,cap=cap,worker=worker,
            **{k:average(rows,k) for k in ["barrier_ms","idle_ms","gap_ms","empty_ms","barrier_pct","idle_pct","candidates","expanded","empty_rounds"]}))
    shares=[]
    for (st,cap),rows in group([b for b in bb if b["share"]],"set","quantum").items():
        cand=sum(int(r["candidates"]) for r in rows)
        msg=sum(int(r["messages"]) for r in rows)
        shares.append(dict(set=st,cap=cap,candidates=cand,messages=msg,share_pct=100*msg/cand))
    for name,data in [("modes",summary),("by_map",per_map),("ratios",ratios),("ratios_by_map",by_map),
                      ("sensitivity",[r for r in per_map if r["set"]=="sensitivity"]),
                      ("workers",workers),("worker_detail",ww),("communication",shares)]:
        write(name+".csv",data)
    status=[f"BFS costs checked: {len(bfs)}",f"Worker records: {len(ww)}",
            "S1 work fingerprints matched" if profile=="REVIEW" else "Test only. Exclude from paper."]
    page=("<p>S and N are serial, with and without reopening. Q and QN run separate requests with those same policies. P shares one search. Plain runs omit worker timers. A ratio above one favours the denominator.</p>"
          +table("Geometric speedups",ratios)
          +"<p>Times are milliseconds. P95 is end-to-end latency. Excess is a percentage. Counts are per route. Cap applies only to P.</p>"
          +table("Equal-map averages",summary)+table("Transfers before duplicate filtering",shares)
          +table("Worker intervals",workers)+table("Individual maps",per_map))
    return len(bb),len(rr),status,page


def frontier_plot(rows):
    # Self-contained SVG, using the same transformations as the article.
    parts=[]
    for (w,h,n),v in sorted(group(rows,"width","height","n").items(),key=lambda x:tuple(map(int,x[0]))):
        lo=math.floor(min(math.log10(r["seconds"]) for r in v))
        hi=math.ceil(max(math.log10(r["seconds"]) for r in v))
        hi=max(hi,lo+1)
        mx=max(25,max(r["excess_pct"] for r in v))
        def x(a):return 72+505*math.asinh(a)/math.asinh(mx)
        def y(a):return 242-205*(math.log10(a)-lo)/(hi-lo)
        s=f'<svg viewBox="0 0 620 285"><text x="70" y="18" font-weight="bold">{w} × {h} · {n} requests</text>'
        for i in range(lo,hi+1):
            yy=y(10**i)
            s+=f'<path stroke="#d6e0e7" d="M72 {yy}H580"/><text x="62" y="{yy+4}" text-anchor="end">{10**i:g} s</text>'
        for i in (0,1,2,4,8,15,25):
            s+=f'<text x="{x(i)}" y="263" text-anchor="middle">{i}%</text>'
        pts=sorted((x(r["excess_pct"]),y(r["seconds"])) for r in v if r["pareto"])
        path="M"+"".join(f"{a} {b}" if not i else f"H{a}V{b}" for i,(a,b) in enumerate(pts))
        s+=f'<path d="{path}H580" fill="none" stroke="#627385" stroke-width="1.5"/>'
        for r in v:
            a,b=x(r["excess_pct"]),y(r["seconds"])
            shape='<circle r="5" fill="#056681"/>' if r["mode"]=="serial" else '<path d="M0 -6L6 5H-6Z" fill="#c55017"/>'
            s+=f'<g transform="translate({a} {b})"><title>{r["mode"]} w={r["weight"]}, {r["seconds"]:.4f} s, +{r["excess_pct"]:.3f}%</title>{shape}</g>'
        parts.append(s+"</svg>")
    return '<p>Blue circles show serial search. Orange triangles show shared search. Hover over each marker for its weight. Steps show the fastest feasible configuration by mean excess cost. The axes use logarithmic time and inverse hyperbolic sine cost.</p><section>'+"".join(parts)+"</section>"


def original(plan):
    from legacy_analysis import main
    main()
    (dest/"CHECK_RESULTS.txt").unlink(missing_ok=True)
    b=load(dest/"all_batches.csv")
    q=load(dest/"all_requests.csv")
    check(all(r["valid"]=="1" and r["found"]=="1" for r in q),"Invalid paths")
    keys=["width","height","npc_count","weight"]
    pairs=[]
    for key,v in group(b,*keys,"seed","repeat").items():
        if len(v)!=2:continue
        check(len({(r["map_hash"],r["requests_hash"]) for r in v})==1,"Mismatched paired inputs")
        t={r["mode"]:float(r["makespan_ms"]) for r in v}
        pairs.append(dict(zip(keys+["seed","repeat"],key),speedup=t["serial"]/t["parallel"]))
    seeds=[dict(zip(keys+["seed"],k),geomean=geo(r["speedup"] for r in v)) for k,v in group(pairs,*keys,"seed").items()]
    ratios=[]
    for k,v in sorted(group(seeds,*keys).items()):
        g=geo(r["geomean"] for r in v)
        ratios.append(dict(zip(keys,k),geomean=g,eff_pct=100*g/8,**{"seed_"+r["seed"]:r["geomean"] for r in v}))
    conditions=[]
    z=group(q,*keys,"mode")
    for k,v in sorted(group(b,*keys,"mode").items()):
        w,h,n,wt,mode=k
        e=sum(int(r["total_expanded"]) for r in v)
        re=sum(int(r["total_reexpanded"]) for r in v)
        conditions.append(dict(width=w,height=h,n=n,weight=wt,mode=mode,
           seconds=average(v,"makespan_ms")/1000,excess_pct=average(v,"mean_suboptimality_pct"),
           max_pct=max(float(r["suboptimality_pct"]) for r in z[k]),
           pops=e/len(z[k]),reexpanded=re/len(z[k]),repeat_pct=100*re/e,
           p95_ms=average(v,"p95_latency_ms"),throughput=average(v,"throughput_rps")))
    for _,v in group(conditions,"width","height","n").items():
        for r in v:
            t,c=r["seconds"],r["excess_pct"]
            r["pareto"]=int(not any(p["seconds"]<=t and p["excess_pct"]<=c and
                        (p["seconds"]<t or p["excess_pct"]<c) for p in v))
    write("speedups.csv",ratios)
    write("conditions.csv",conditions)
    page=frontier_plot(conditions)+table("Geometric serial / shared speedups",ratios)+table("All configurations",conditions)
    return len(b),len(q),[f"Paired batches: {len(pairs)}", "Within-batch P95 averaged", "Use speedups.csv for ratios"],page


if __name__=="__main__":
    if len(sys.argv)!=2:
        raise SystemExit("Usage: python tools/analyze.py RESULTS_DIRECTORY")
    root=Path(sys.argv[1])
    dest=root/"analysis"
    dest.mkdir(exist_ok=True,parents=True)
    statusfile=dest/"CHECK_RESULTS.txt"
    statusfile.unlink(missing_ok=True)
    profile=(root/"profile.txt").read_text().strip()
    plan=load(root/"plan.csv")
    nb,nq,extra,page=(review if profile.startswith("REVIEW") else original)(plan)
    expected=sum(int(j["npc_count"]) for j in plan)
    complete=nb==len(plan) and nq==expected
    verdict="PARTIAL" if not complete else "TEST ONLY" if "SMOKE" in profile else "PASS"
    lines=[verdict+" / "+profile,f"Batches: {nb} / {len(plan)}",f"Requests: {nq} / {expected}","Invalid routes: 0"]+extra
    env=html.escape((root/"environment.txt").read_text())
    content="""<!doctype html><html lang=en><meta charset=utf-8><title>WAStar Research Lab | Report</title>
<style>body{max-width:1250px;margin:auto;padding:34px;font:15px/1.55 Segoe UI,Arial;color:#172f47;background:#f5f9fb}
h1,h2{line-height:1.2}h2{margin-top:2em;font-size:21px}div{overflow:auto}table{width:100%;background:white;border-collapse:collapse;font-size:14px;font-variant-numeric:tabular-nums}
td,th{white-space:nowrap;padding:9px 12px;text-align:right;border-bottom:1px solid #dde5ed}th{color:white;background:#14415b}td:first-child,th:first-child{text-align:left}pre{padding:18px;background:#e1f0f1;white-space:pre-wrap}
section{display:grid;grid-template-columns:repeat(auto-fit,minmax(min(510px,100%),1fr));gap:16px}svg{background:white;width:100%;font:14px Segoe UI,Arial;fill:#163653}tr:hover{background:#eaf5fa}</style>
<h1>WAStar Research Lab</h1>"""
    content+="<pre>"+html.escape("   ·   ".join(lines))+"</pre>"+page+"<h2>Environment</h2><pre>"+env+"</pre></html>"
    (dest/"report.html").write_text(content,encoding="utf-8")
    statusfile.write_text("\n".join(lines)+"\n",encoding="utf-8")
    print(*lines,sep="\n")
