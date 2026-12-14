#!/usr/bin/env python3
"""Standard-library-only analysis; run with Python 3.9+ (no pip)."""
import argparse, csv, collections, math, statistics as st
from pathlib import Path

def read(path):
    with path.open(encoding='utf-8-sig', newline='') as f: return list(csv.DictReader(f))
def write(path, rows):
    if not rows: return
    with path.open('w', encoding='utf-8-sig', newline='') as f:
        w=csv.DictWriter(f,fieldnames=list(rows[0]));w.writeheader();w.writerows(rows)
def groups(rows, keys):
    out=collections.defaultdict(list)
    for r in rows: out[tuple(r[k] for k in keys)].append(r)
    return out
def nums(rows,k): return [float(r[k]) for r in rows if r.get(k,'')!='']
def mean(v): return st.mean(v) if v else ''
def q(v,p):
    if not v:return ''
    a=sorted(v);i=(len(a)-1)*p;k=int(i);return a[k]+(i-k)*(a[min(k+1,len(a)-1)]-a[k])
def ci(v):
    # 95% two-sided t interval over independent map seed summaries (not requests/repeats).
    if len(v)<2:return ('','')
    t=[0,12.7062,4.3027,3.1824,2.7764,2.5706,2.4469,2.3646,2.3060,2.2622,2.2281,2.2010,2.1788,2.1604,2.1448,2.1315,2.1199,2.1098,2.1009,2.0930,2.0860,2.0796,2.0739,2.0687,2.0639,2.0595,2.0555,2.0518,2.0484,2.0452,2.0423]
    critical=t[min(len(v)-1,30)];m=st.mean(v);e=critical*st.stdev(v)/math.sqrt(len(v));return m-e,m+e

def summarize(rows, keys, metrics):
    out=[]
    for key, rr in sorted(groups(rows,keys).items()):
        seeds=groups(rr,['seed']);r=dict(zip(keys,key));r.update(n_rows=len(rr),n_seeds=len(seeds))
        for k in metrics:
            v=nums(rr,k);sm=[mean(nums(s,k)) for s in seeds.values() if nums(s,k)];sp=[q(nums(s,k),.95) for s in seeds.values() if nums(s,k)];lo,hi=ci(sm);plo,phi=ci(sp)
            r.update({k+'_n':len(v),k+'_mean':mean(v),k+'_median':q(v,.5),k+'_p95':q(v,.95),k+'_sd':st.stdev(v) if len(v)>1 else '',k+'_seed_mean':mean(sm),k+'_seed_mean_ci95_low':lo,k+'_seed_mean_ci95_high':hi,k+'_seed_p95_mean':mean(sp),k+'_seed_p95_ci95_low':plo,k+'_seed_p95_ci95_high':phi})
        out.append(r)
    return out

def pairs(rows, keys, metrics):
    out=[]
    for key, rr in sorted(groups(rows,keys).items()):
        modes={r['mode']:r for r in rr}
        if len(rr)!=2 or set(modes)!={'serial','parallel'}:continue
        s,p=modes['serial'],modes['parallel'];r=dict(zip(keys,key));r['map_hash']=s['map_hash'];r['requests_hash']=s['requests_hash'];assert s['map_hash']==p['map_hash'] and s['requests_hash']==p['requests_hash']
        if 'npc_id' in r:
            assert all(s[k]==p[k] for k in ('start_x','start_y','goal_x','goal_y','distance_class','optimal_cost'))
            r['distance_class']=s['distance_class'];r['both_valid']=int(s['valid']=='1' and p['valid']=='1' and s['found']=='1' and p['found']=='1')
        else:r['both_valid']=int(s['invalid_count']=='0' and p['invalid_count']=='0' and s['success_count']==s['npc_count'] and p['success_count']==p['npc_count'])
        for m in metrics:
            x,y=s[m],p[m];r['serial_'+m]=x;r['parallel_'+m]=y;r['delta_'+m]=float(y)-float(x) if x!='' and y!='' else ''
        time='search_ms' if 'npc_id' in r else 'makespan_ms';a,b=float(s[time]),float(p[time]);r['speedup']=a/b if b>0 else '';r['parallel_efficiency']=a/b/8 if b>0 else '';out.append(r)
    return out

def interactions(rows, keys, metric):
    out=[]
    for key,rr in sorted(groups(rows,keys).items()):
        w={float(r['weight']):r for r in rr};base=w.get(1.)
        if not base:continue
        for wt,r in sorted(w.items()):
            if wt==1:continue
            v=r['delta_'+metric];b=base['delta_'+metric]
            if v=='' or b=='':continue
            out.append(dict(zip(keys,key),weight=wt,interaction_delta=float(v)-float(b)))
    return out

def scale(rows):
    keys=['width','height','seed','repeat','weight','mode'];out=[]
    for key, rr in sorted(groups(rows,keys).items()):
        d={r['npc_count']:r for r in rr};base=d.get('25')
        if not base:continue
        for n,r in sorted(d.items(),key=lambda x:int(x[0])):
            a=dict(zip(keys,key),npc_count=n)
            for k in ('makespan_ms','throughput_rps','p95_latency_ms','peak_rss_bytes'):
                b=float(base[k]);a[k+'_ratio_vs25']=float(r[k])/b if b else ''
            out.append(a)
    return out

def main():
    ap=argparse.ArgumentParser();ap.add_argument('folder',type=Path);a=ap.parse_args();root=a.folder;dest=root/'analysis';dest.mkdir(exist_ok=True)
    plan=read(root/'plan.csv');rr=[];bb=[];missing=[]
    # Read committed batches directly: works even after interruption before merged CSV.
    for j in plan:
        p=root/'batches'/j['batch_id']
        if not (p/'DONE').exists():missing.append(j);continue
        rows=read(p/'requests.csv');batch=read(p/'batch.csv');assert len(rows)==int(j['npc_count']) and len(batch)==1
        assert all(r['batch_id']==j['batch_id'] for r in rows+batch)
        assert len({r['npc_id'] for r in rows})==len(rows)
        rr.extend(rows);bb.extend(batch)
    if not bb:raise SystemExit('No completed batches.')
    write(dest/'missing_batches.csv',missing) if missing else (dest/'missing_batches.csv').unlink(missing_ok=True)
    write(dest/'all_requests.csv',rr);write(dest/'all_batches.csv',bb)
    base=['width','height','npc_count','weight','mode'];rk=base+['distance_class'];pairkey=['width','height','npc_count','weight','seed','repeat']
    rm=['search_ms','wait_ms','latency_ms','expanded','unique_expanded','reexpanded','path_cost','cost_ratio','suboptimality_pct','found','valid']
    bm=['makespan_ms','throughput_rps','success_pct','mean_search_ms','median_wait_ms','p95_latency_ms','total_expanded','mean_suboptimality_pct','peak_rss_bytes','peak_minus_map_rss_bytes']
    # Pooled request p95 across repeats/seeds, not an average of batch p95.
    write(dest/'summary_by_distance.csv',summarize(rr,rk,rm));write(dest/'summary_requests.csv',summarize(rr,base,rm));write(dest/'summary_batches.csv',summarize(bb,base,bm))
    pr=pairs(rr,pairkey+['npc_id'],['search_ms','latency_ms','expanded','path_cost','suboptimality_pct']);pb=pairs(bb,pairkey,['makespan_ms','throughput_rps','peak_rss_bytes','p95_latency_ms','mean_suboptimality_pct'])
    write(dest/'paired_requests.csv',pr);write(dest/'paired_batches.csv',pb)
    pv=['speedup','parallel_efficiency','delta_search_ms','delta_latency_ms','delta_expanded','delta_path_cost','delta_suboptimality_pct'];bv=['speedup','parallel_efficiency','delta_makespan_ms','delta_throughput_rps','delta_peak_rss_bytes','delta_p95_latency_ms','delta_mean_suboptimality_pct']
    pg=['width','height','npc_count','weight'];write(dest/'summary_paired_distance.csv',summarize(pr,pg+['distance_class'],pv));write(dest/'summary_paired_batches.csv',summarize(pb,pg,bv))
    ir=interactions(pr,['width','height','npc_count','seed','repeat','npc_id','distance_class'],'search_ms');ib=interactions(pb,['width','height','npc_count','seed','repeat'],'makespan_ms');write(dest/'interaction_requests.csv',ir);write(dest/'interaction_batches.csv',ib);write(dest/'summary_interaction_distance.csv',summarize(ir,pg+['distance_class'],['interaction_delta']));write(dest/'summary_interaction_batches.csv',summarize(ib,pg,['interaction_delta']))
    sc=scale(bb);write(dest/'scalability_vs25.csv',sc);write(dest/'summary_scalability.csv',summarize(sc,base,['makespan_ms_ratio_vs25','throughput_rps_ratio_vs25','p95_latency_ms_ratio_vs25','peak_rss_bytes_ratio_vs25']))
    # Compact, article-facing tables. Keep the wide statistical tables for audit.
    ps={tuple(r[k] for k in pg):r for r in summarize(pb,pg,bv)}
    ds={tuple(r[k] for k in pg+['distance_class']):r for r in summarize(pr,pg+['distance_class'],pv)}
    rs={tuple(r[k] for k in base):r for r in summarize(rr,base,rm)}
    table=[]
    for b in summarize(bb,base,bm):
        r=rs[tuple(b[k] for k in base)];pair=ps.get(tuple(b[k] for k in pg),{}) if b['mode']=='parallel' else {}
        a={k:b[k] for k in base};a.update(n_batches=b['n_rows'],n_requests=r['n_rows'],makespan_mean_ms=b['makespan_ms_mean'],makespan_ci95_low=b['makespan_ms_seed_mean_ci95_low'],makespan_ci95_high=b['makespan_ms_seed_mean_ci95_high'],throughput_mean_rps=b['throughput_rps_mean'],search_mean_ms=r['search_ms_mean'],search_median_ms=r['search_ms_median'],wait_p95_ms=r['wait_ms_p95'],latency_p95_ms=r['latency_ms_p95'],expanded_mean=r['expanded_mean'],peak_rss_mean_mib=b['peak_rss_bytes_mean']/1048576,success_pct=b['success_pct_mean'],path_cost_mean=r['path_cost_mean'],suboptimality_mean_pct=r['suboptimality_pct_mean'],paired_batch_speedup_mean=pair.get('speedup_mean',''),paired_efficiency_mean=pair.get('parallel_efficiency_mean',''))
        table.append(a)
    write(dest/'article_table_batch.csv',table)
    table=[]
    for r in summarize(rr,rk,rm):
        pair=ds.get(tuple(r[k] for k in pg+['distance_class']),{}) if r['mode']=='parallel' else {}
        a={k:r[k] for k in rk};a.update(n_requests=r['n_rows'],search_mean_ms=r['search_ms_mean'],search_median_ms=r['search_ms_median'],search_p95_ms=r['search_ms_p95'],search_ci95_low=r['search_ms_seed_mean_ci95_low'],search_ci95_high=r['search_ms_seed_mean_ci95_high'],wait_median_ms=r['wait_ms_median'],wait_p95_ms=r['wait_ms_p95'],latency_p95_ms=r['latency_ms_p95'],expanded_mean=r['expanded_mean'],unique_expanded_mean=r['unique_expanded_mean'],reexpanded_mean=r['reexpanded_mean'],path_cost_mean=r['path_cost_mean'],suboptimality_mean_pct=r['suboptimality_pct_mean'],paired_search_speedup_mean=pair.get('speedup_mean',''))
        table.append(a)
    write(dest/'article_table_distance.csv',table)
    write(dest/'seed_summary_requests.csv',summarize(rr,rk+['seed'],rm));write(dest/'seed_summary_batches.csv',summarize(bb,base+['seed'],bm))
    invalid=sum(r['valid']!='1' or r['found']!='1' for r in rr);profile=(root/'profile.txt').read_text().strip();expected=sum(int(j['npc_count']) for j in plan)
    status=f'Profile: {profile}\nCompleted batches: {len(bb)}/{len(plan)}\nRequests: {len(rr)}/{expected}\nInvalid or failed routes: {invalid}\nPaired batches: {len(pb)}\nPaired requests: {len(pr)}\n'
    status+=('PASS: full design complete, no invalid routes; review protocol and hardware before article.\n' if profile=='FULL' and not missing and not invalid and len(plan)==648 and len(rr)==37800 else 'NOT FINAL ARTICLE DATA (smoke, partial or invalid).\n')
    status+='CI: Student t over map-seed means; only 3 seeds in full design, interpret cautiously. Pooled p95 is separate from seed-p95 mean CI. Blank CI means insufficient seeds.\n'
    (dest/'CHECK_RESULTS.txt').write_text(status,encoding='utf-8');print(status)
if __name__=='__main__':main()
