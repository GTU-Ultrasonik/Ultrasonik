"""Requirement catalogue and measured batch evidence. No firmware logic is duplicated."""
from __future__ import annotations
import argparse, csv, json, subprocess, sys, math
import uuid
from time import perf_counter
from pathlib import Path
from datetime import datetime

ROOT=Path(__file__).resolve().parents[1]
OUT=ROOT/'reports/generated'
VIRTUAL_CONFIG=ROOT/'config/hil_config.example.json'
REQS={
'R3.1':('PID arithmetic','Height, target, dt, gains','Wanted rpm','Native reference values; 0.1% tolerance','test_pid'),
'R3.2':('State and reset','Start/Stop/Reset, fan_state, height','State, enable, re-arm, ACK','All state transitions; no automatic fault recovery','test_fsm; fault HIL'),
'R3.3':('Real-time latency','New height, Wi-Fi load','fan_cmd, board diagnostics','Real ESP32: ≤5 ms, zero missed heights, 600 s','r33_latency'),
'R3.4':('Command scheduling','Height stream or interruption','fan_cmd sequence, interval','600 s: gap ≤12 ms; new sequence each command','fan_timing; physical UART still separate'),
'R3.5':('Height timeout','Lost, repeated or bridged heights; restart','Fault, disabled fan_cmd','≤200 ms after last real height; 20 repetitions per fault case; session recovery','camera_loss, bridged_only, repeated frames, session restart'),
'R3.6':('Height fallback','Invalid filtered height, raw, bridged','Selected height, wanted rpm','No jump beyond rate limit; at most 5 bridged frames','test_height_gate; HIL'),
'R3.7':('Target buffer','Timestamped targets, delay ≤150 ms','Played target','Max target error ≤5 mm (not ball tracking error)','targets'),
'R3.8':('Hold and step','Targets at 300/500/700 mm, step 300→500','Simulated true height','Mean error ≤20 mm; oscillation ±30 mm; overshoot <50 mm; settle ≤4 s','hold_300, hold_500, hold_700, step'),
'R3.9':('Robustness','Model ±30%, noise, dropped frames','Simulated true height','Mean error ≤30 mm, oscillation ±50 mm','robustness_07, robustness_10, robustness_13; native model corners'),
'R3.10':('Command validation','Valid/invalid SET, game messages','ACK, applied value, target','Refuse invalid/safety changes; ignore game outside game mode','commands; native game/config tests'),
'R3.11':('Faults and stuck ball','M1 fault, E-stop, fan_state loss; stuck ball','Fault, disabled fan_cmd, warning','≤100 ms for fault; 10 repetitions each; stuck warning ≤3.5 s once conditions hold','m1_fault, estop, fan_state_lost; native stuck'),
'R3.12':('Real-ball hold','Actual rig, three heights','Measured ball height','60 s each; mean error ≤30 mm, oscillation ±50 mm minimum','R level: rig needed'),
'R3.13':('Portability','Fresh clone on Windows/Linux','Builds, native/Python reports','One command, CI both operating systems','tests/run_all.py; CI artifacts')}

# These are measurement checks, not complete requirement certification. Conservative P2P
# checks follow existing runner; P2P is not identical to the specified ± oscillation.
SAFETY_COUNTS = {'camera_loss':20, 'bridged_only':20, 'repeated_frame':20, 'm2_restart':20,
                 'm1_fault':10, 'estop':10, 'fan_state_lost':10}
CAUSES = {name: 'no_height' for name in ('camera_loss','bridged_only','repeated_frame','m2_restart')}
CAUSES.update(m1_fault='m1_fault', estop='estop', fan_state_lost='fan_state_lost')

def safety_specs(name, r):
    req = 'R3.5' if CAUSES[name] == 'no_height' else 'R3.11'
    limit = 200 if req == 'R3.5' else 100
    specs = [(req,'off_after_loss_ms','<=',limit), (req,'fault_after_ms','<=',limit),
             (req,'disabled_command_zero','==',True), (req,'pre_fault_running','==',True),
             ('R3.2','in_fault_until_reset','==',True), ('R3.2','unexpected_reenable','==',False),
             (req,'fault_cause','==',CAUSES[name]), ('R3.2','final_state','==','Run')]
    # Only virtual lock-step arrival times are exact. For physical HIL, the
    # sender timestamps and received serial batches include transport delay.
    if r.get('mode') == 'virtual':
        if req == 'R3.5':
            specs.extend([(req,'last_real_to_disable_ms','<=',200),(req,'last_real_to_fault_ms','<=',200)])
        elif name == 'fan_state_lost':
            specs.extend([(req,'last_fan_state_to_disable_ms','<=',100),(req,'last_fan_state_to_fault_ms','<=',100)])
    if name == 'm2_restart': specs.append((req,'session_restarted','==',True))
    return specs

CHECKS={
    'step':[('R3.8','overshoot_mm','<',50),('R3.8','settle_s','<=',4),('R3.8','mean_err_mm','<=',20),('R3.8','p2p_mm','<=',30)],
    'targets':[('R3.7','target_err_max_mm','<=',5)]}

def checks(name,r):
    specs=safety_specs(name,r) if name in SAFETY_COUNTS else CHECKS.get(name,[])
    if name.startswith('hold_'): specs=[('R3.8','mean_err_mm','<=',20),('R3.8','p2p_mm','<=',30)]
    if name.startswith('robustness_') or name=='hold_bad_data': specs=[('R3.9','mean_err_mm','<=',30),('R3.9','p2p_mm','<=',50)]
    if name=='r33_latency':
        if r.get('mode') != 'serial': return []  # require explicitly identified ESP32 evidence
        d=r.get('board_diag') or {};r={**r,**d}
        specs=[('R3.3','lat_max_us','<=',5000),('R3.3','heights_lost','==',0),('R3.3','lat_over_5ms','==',0),
               ('R3.3','heights_used','>=',1),('R3.3','net_load_sent','>=',1),('R3.3','simulated_elapsed_s','>=',600)]
    if name=='commands':
        reasons=[a.get('reason') for a in r.get('acks',[])[2:]]
        return [{'requirement':'R3.10','metric':'ack reasons','value':reasons,'limit':'ok, read_only, out_of_range, wrong_state','result':'PASS' if reasons==['ok','read_only','out_of_range','wrong_state'] else 'FAIL'}]
    if name=='timing':
        timing_checks = checks('camera_loss', r)
        r={**r, **(r.get('fan_timing') or {})}
        specs=[('R3.4','max_interval_ms','<=',12),('R3.4','gaps_over_12ms','==',0),('R3.4','sequence_errors','==',0),('R3.4','crc_errors','==',0),('R3.4','session_changes','==',0),('R3.4','count','>=',60000),('R3.4','simulated_elapsed_s','>=',600)]
    out=[]
    for req,key,op,lim in specs:
        v=r.get(key)
        if v is None:
            result='NOT RUN'
        elif type(lim) in (int, float) and (
            type(v) not in (int, float) or v < 0 or (type(v) is float and not math.isfinite(v))
        ):
            result='FAIL'
        elif type(lim) in (bool, str) and type(v) is not type(lim):
            result='FAIL'
        else:
            result='PASS' if (v==lim if op=='==' else v<=lim if op=='<=' else v>=lim if op=='>=' else v<lim) else 'FAIL'
        out.append({'requirement':req,'metric':key,'value':v,'limit':f'{op} {lim}','result':result})
    return out + timing_checks if name == 'timing' else out

def extract_json(stdout):
    dec=json.JSONDecoder()
    for line in reversed([i for i,c in enumerate(stdout) if c=='{' and (i==0 or stdout[i-1]=='\n')]):
        try:
            d,_=dec.raw_decode(stdout[line:]);
            if isinstance(d,dict) and 'scenario' in d:return d
        except ValueError: pass
    raise ValueError('No HIL result JSON in output')


def check_traces(result, folder, duration):
    for key, required in (
        ("log", {"t_s", "true_h_mm", "board_target_mm", "ref_mm", "rpm", "board_state"}),
        ("fan_timing_log", {"t_s", "session", "seq", "interval_ms", "seq_delta", "batch_size"}),
    ):
        path = Path(result[key]).resolve()
        if path.parent != folder.resolve() or path.suffix != ".csv":
            raise ValueError(f"{key}: trace is outside this run's output directory or is not CSV")
        with path.open(encoding="utf-8", newline="") as stream:
            reader = csv.DictReader(stream)
            if not required.issubset(reader.fieldnames or []):
                raise ValueError(f"{key}: missing CSV columns")
            count, last = 0, None
            for row in reader:
                if None in row or None in row.values():
                    raise ValueError(f"{key}: malformed CSV row")
                count += 1
                last = row
        # Virtual traces end within one 10 ms sample of the requested duration.
        if last is None or not math.isclose(float(last["t_s"]), duration, rel_tol=0, abs_tol=0.010001):
            raise ValueError(f"{key}: trace does not reach the end of the run")
        expected = round(float(last["t_s"]) * 100) if key == "log" else result["fan_timing"]["count"]
        if count != expected or count == 0:
            raise ValueError(f"{key}: unexpected CSV row count {count} (expected {expected})")


def evidence_rows(path):
    data=json.loads(path.read_text(encoding='utf-8-sig'))
    if not isinstance(data,dict): return []
    if 'runs' in data and isinstance(data['runs'],list):
        if data.get('complete') is not True or (
            data.get('kind') != 'software' and len(data['runs']) != data.get('expected_runs')
        ):
            raise ValueError('Verification batch is incomplete')
        return [(x['name'] + (f" / seed {x['seed']}" if "seed" in x else ""), c)
                for x in data['runs'] for c in x.get('checks', [])]
    return [(name,c) for name,r in data.items() if isinstance(r,dict) for c in checks(name,r)]

def batch(kind,binary):
    started = perf_counter()
    OUT.mkdir(parents=True,exist_ok=True); path=OUT/f'verification_{kind}_virtual_{datetime.now():%Y-%m-%d_%H-%M-%S}_{uuid.uuid4().hex[:8]}.json'
    cases=[]
    if kind=='safety':
        for sc,n in SAFETY_COUNTS.items():
            cases.extend((sc,sc,seed,['--duration','16','--fault-at','10']) for seed in range(21,21+n))
    else:
        for h in (300,500,700):cases.append((f'hold_{h}','hold',21,['--target',str(h),'--duration','35']))
        cases.append(('step','step',21,[]))
        for k,v in [('07','0.7'),('10','1.0'),('13','1.3')]:cases.append((f'robustness_{k}','hold',21,['--model-scale',v,'--noise-mm','5','--drop','0.05','--duration','35']))
        cases.extend([('targets','targets',21,['--duration','40','--max-delay','0.15']),('commands','commands',21,['--duration','18']),('timing','camera_loss',21,['--duration','600','--fault-at','300'])])
    notes = ['Virtual timing uses the simulator clock. Physical UART verification is separate.']
    if kind == 'safety':
        notes.append('The 110 cases include 20 M2 restart cases.')
    else:
        notes.extend(['P2P thresholds follow the existing runner.',
                      'Model scale runs complement the independent coefficient corners in native tests.'])
    bundle={'source':'Virtual board','kind':kind,'notes':notes,'expected_runs':len(cases),'complete':False,'runs':[]}
    try: bundle['commit']=subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT,text=True).strip()
    except Exception: bundle['commit']='unknown'
    try: bundle['working_tree_dirty']=bool(subprocess.check_output(['git','status','--porcelain'],cwd=ROOT,text=True).strip())
    except Exception: bundle['working_tree_dirty']=None
    for i,(name,sc,seed,opts) in enumerate(cases,1):
        folder = path.with_suffix('') / f'{name}_{seed}'
        cmd=[sys.executable,str(ROOT/'standins/hil/hil_sim.py'),'--virtual',str(binary),
             '--config',str(VIRTUAL_CONFIG),'--scenario',sc,'--seed',str(seed),'--output-dir',str(folder),*opts]
        print(f'[{i}/{len(cases)}] {name}, seed {seed}',flush=True)
        r = {}
        try:
            p=subprocess.run(cmd,cwd=ROOT,capture_output=True,text=True,encoding='utf-8',errors='replace',timeout=300)
            if p.returncode: raise RuntimeError(p.stderr[-1500:] or p.stdout[-1500:])
            r=extract_json(p.stdout)
            if (r.get('mode') != 'virtual' or r.get('scenario') != sc or r.get('final_state') != 'Run'
                    or type(r.get('crc_errors')) is not int or r['crc_errors'] != 0):
                raise ValueError(f"Unexpected simulator identity, final state or CRC for {sc}")
            check_traces(r, folder, r['duration_s'])
            cs=checks(name,r)
        except Exception as e:
            cs=[{'requirement':'Run integrity','metric':'execution','value':str(e),'limit':'successful run','result':'FAIL'}]
        bundle['runs'].append({'name':name,'seed':seed,'result':r,'checks':cs})
        print(' | '.join(f"{c['metric']}: {c['value']} {c['result']}" for c in cs),flush=True)
    bundle['complete']=True
    bundle['execution_seconds'] = perf_counter() - started
    bundle['report'] = str(path.with_suffix('.md'))
    write_summary(path,bundle)
    path.write_text(json.dumps(bundle,indent=2),encoding='utf-8')
    print(f"Evidence: {path}",flush=True)
    return int(any(not x['checks'] or any(c['result']!='PASS' for c in x['checks']) for x in bundle['runs']))

def write_summary(path, bundle):
    groups={}
    for run in bundle['runs']:
        groups.setdefault(run['name'],[]).append(run)
    lines=[f"# M3 {bundle['kind']} virtual verification",'',
           f"- Commit: {bundle.get('commit')}",f"- Working tree dirty: {bundle.get('working_tree_dirty')}",
           f"- Completed: {len(bundle['runs'])}/{bundle['expected_runs']}",
           f"- Wall time: {bundle.get('execution_seconds', 'N/A')} s",
           '- Simulated time / plant; not real board or rig evidence.', '',
           '| Scenario | Runs | All checks pass | Failed / missing | Worst disable after injection (ms) |',
           '|---|---:|---:|---:|---:|']
    for name,runs in groups.items():
        passed=sum(bool(x['checks']) and all(c['result']=='PASS' for c in x['checks']) for x in runs)
        vals=[x['result'].get('off_after_loss_ms') for x in runs if x['result'].get('off_after_loss_ms') is not None]
        lines.append(f"| {name} | {len(runs)} | {passed} | {len(runs)-passed} | {max(vals) if vals else '-'} |")
    lines.extend(['','## Non-passing checks',''])
    for x in bundle['runs']:
        for c in x['checks']:
            if c['result']!='PASS': lines.append(f"- {x['name']} seed {x['seed']}: {c['metric']} = {c['value']}, expected {c['limit']} — {c['result']}")
    lines.extend(['','## Notes','',*['- '+n for n in bundle['notes']]])
    path.with_suffix('.md').write_text('\n'.join(lines)+'\n',encoding='utf-8')

if __name__=='__main__':
    ap=argparse.ArgumentParser();ap.add_argument('kind',choices=['safety','performance']);ap.add_argument('binary',type=Path);a=ap.parse_args();sys.exit(batch(a.kind,a.binary))
