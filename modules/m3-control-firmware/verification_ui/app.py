"""M3 verification launcher: additive UI over the existing M3 tools."""
from __future__ import annotations
import csv
import json
import math
import os
import queue
import subprocess
import sys
import threading
from pathlib import Path
import tkinter as tk
from tkinter import ttk, messagebox
from verification import REQS, evidence_rows
import custom

ROOT = Path(__file__).resolve().parents[1]
REPORTS = ROOT / 'reports'
GENERATED = REPORTS / 'generated'
HIL = ROOT / 'standins' / 'hil'
SCENARIOS = ('manual', 'hold', 'step', 'targets', 'commands', 'camera_loss', 'bridged_only', 'm1_fault', 'estop', 'fan_state_lost', 'repeated_frame', 'm2_restart')
CATEGORIES = ('All evidence', 'PID / robustness', 'Safety', 'Communication / timing', 'Network / commands', 'Reports')


def category(path: Path) -> str:
    n = path.stem.lower()
    if 'fan_timing' in n or 'uart' in n or 'latency' in n: return CATEGORIES[3]
    if any(s in n for s in ('fault', 'camera_loss', 'bridged', 'estop', 'fan_state_lost', 'repeated', 'm2_restart', 'safety')): return CATEGORIES[2]
    if any(s in n for s in ('hold', 'step', 'pid', 'robust', 'r38', 'r39', 'performance')): return CATEGORIES[1]
    if any(s in n for s in ('targets', 'network', 'commands')): return CATEGORIES[4]
    return CATEGORIES[5]


def evidence_files(root: Path | None = None) -> list[Path]:
    root = REPORTS if root is None else root
    if not root.exists(): return []
    return sorted((p for p in root.rglob('*') if p.is_file() and p.suffix.lower() in {'.png', '.csv', '.json', '.md', '.xml', '.log'} and 'verification_ui' not in p.relative_to(root).parts), key=lambda p: (-p.stat().st_mtime, str(p)))


def source_label(path: Path) -> str:
    n = str(path).lower()
    if 'virtual' in n: return 'Virtual board'
    if '_board' in n or 'board_' in n: return 'ESP32 HIL'
    return 'Source not identified by filename — inspect report'


def numeric(value):
    try:
        f = float(value)
        return f if math.isfinite(f) else None
    except (TypeError, ValueError): return None


def read_timing(path: Path):
    with path.open(encoding='utf-8-sig', newline='') as f: rows = list(csv.DictReader(f))
    values = [(numeric(r.get('t_s')), numeric(r.get('interval_ms')), numeric(r.get('seq_delta')), numeric(r.get('batch_size'))) for r in rows]
    return [r for r in values if r[0] is not None and r[1] is not None]


def build_command(binary: Path) -> list[str]:
    sources = [ROOT / 'standins/vboard/vboard.c', *sorted((ROOT / 'src/core/contract').glob('*.c')), *sorted((ROOT / 'src/core/m3_core').glob('*.c'))]
    return ['gcc', '-O2', '-std=gnu11', '-Isrc/core/contract', '-Isrc/core/m3_core', *map(str,sources), '-lm', '-o', str(binary)]


class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title('Ultrasonik | M3 Verification Center V0.3')
        self.geometry('1220x800'); self.minsize(900,620)
        self.style = ttk.Style(self)
        if 'clam' in self.style.theme_names(): self.style.theme_use('clam')
        self.configure(bg='#f1f5f9')
        self.style.configure('TFrame',background='#f1f5f9'); self.style.configure('TLabel',background='#f1f5f9',foreground='#172638')
        self.style.configure('TButton',background='#e2e8f0',foreground='#172638'); self.style.map('TButton',background=[('active','#cbd5e1')])
        self.style.configure('Nav.TButton',anchor='w',padding=(12,10)); self.style.configure('Hidden.TNotebook',background='#f1f5f9',borderwidth=0); self.style.layout('Hidden.TNotebook.Tab',[])
        self.style.configure('Treeview',rowheight=26,background='white',fieldbackground='white',foreground='#172638')
        self.style.configure('Title.TLabel', font=('Segoe UI', 20, 'bold'))
        self.style.configure('Heading.TLabel', font=('Segoe UI', 12, 'bold'))
        self.style.configure('TButton', padding=7)
        self.events = queue.Queue(); self.busy = False; self.files = []; self.canvas = None; self.figure = None
        self.protocol('WM_DELETE_WINDOW', self.close_app)
        header = ttk.Frame(self,padding=(18,14)); header.pack(fill='x')
        ttk.Label(header,text='ULTRASONIK / M3',style='Title.TLabel').pack(anchor='w')
        ttk.Label(header,text='Control Firmware  •  Stand-alone verification  •  Existing test tools and evidence').pack(anchor='w')
        self.status = tk.StringVar(value='Ready — no tests run by this session')
        ttk.Label(self,textvariable=self.status,padding=(18,8)).pack(side='bottom',fill='x')
        body=ttk.Frame(self,padding=(18,0,18,8));body.pack(fill='both',expand=True)
        nav=ttk.Frame(body,padding=(0,4,12,0));nav.pack(side='left',fill='y')
        self.nb=ttk.Notebook(body,style='Hidden.TNotebook');self.nb.pack(side='left',fill='both',expand=True)
        self.run_tab=ttk.Frame(self.nb,padding=16);self.req_tab=ttk.Frame(self.nb,padding=12);self.ev_tab=ttk.Frame(self.nb,padding=12);self.log_tab=ttk.Frame(self.nb,padding=12)
        for tab,label in [(self.run_tab,'Live & run tests'),(self.req_tab,'Requirements R3.1–13'),(self.ev_tab,'Evidence & graphs'),(self.log_tab,'Execution log')]:
            self.nb.add(tab,text=label);ttk.Button(nav,text=label,style='Nav.TButton',command=lambda t=tab:self.nb.select(t)).pack(fill='x',pady=3)
        self.make_run();self.make_requirements();self.make_evidence();self.log=self.make_text(self.log_tab)
        self.refresh(); self.after(100,self.poll)

    def make_text(self,parent):
        frame=ttk.Frame(parent); frame.pack(fill='both',expand=True)
        w=tk.Text(frame,wrap='word',font=('Consolas',10),padx=10,pady=10,state='disabled')
        s=ttk.Scrollbar(frame,command=w.yview); w.configure(yscrollcommand=s.set)
        s.pack(side='right',fill='y'); w.pack(side='left',fill='both',expand=True); return w

    def write(self,widget,text,append=False):
        widget.configure(state='normal')
        if not append: widget.delete('1.0','end')
        widget.insert('end',text)
        if append: widget.see('end')
        widget.configure(state='disabled')

    def make_run(self):
        p=self.run_tab
        ttk.Label(p,text='Live control — existing HIL panel',style='Heading.TLabel').pack(anchor='w')
        ttk.Label(p,text='Opens Rüya’s existing Matplotlib panel in a separate window. Close it to return.',wraplength=800).pack(anchor='w',pady=(2,12))
        row=ttk.Frame(p); row.pack(fill='x')
        self.mode=tk.StringVar(value='Virtual board'); self.scenario=tk.StringVar(value='manual')
        ttk.Label(row,text='Target').pack(side='left'); ttk.Combobox(row,textvariable=self.mode,values=('Virtual board','ESP32 HIL'),state='readonly',width=18).pack(side='left',padx=(8,20))
        ttk.Label(row,text='Scenario').pack(side='left'); ttk.Combobox(row,textvariable=self.scenario,values=SCENARIOS,state='readonly',width=18).pack(side='left',padx=8)
        self.buttons=[]; self.add_button(row,'Open live demo',self.live).pack(side='left',padx=8)
        self.add_button(p,'Manual demo + live PID parameters',lambda:self.live(True)).pack(anchor='w',pady=(10,0))
        ttk.Separator(p).pack(fill='x',pady=20)
        ttk.Label(p,text='Automated verification',style='Heading.TLabel').pack(anchor='w')
        ttk.Label(p,text='Runs the existing module test commands; no tests are duplicated or replaced.',wraplength=800).pack(anchor='w',pady=(2,10))
        row=ttk.Frame(p); row.pack(fill='x')
        self.add_button(row,'Run all software tests',lambda:self.launch([[sys.executable,'tests/run_all.py']])).pack(side='left',padx=(0,8))
        self.add_button(row,'Software tests (skip builds)',lambda:self.launch([[sys.executable,'tests/run_all.py','--no-firmware']])).pack(side='left',padx=8)
        row=ttk.Frame(p); row.pack(fill='x',pady=10)
        self.add_button(row,'ESP32 HIL suite',lambda:self.board_run(False)).pack(side='left',padx=(0,8))
        self.add_button(row,'ESP32 HIL + R3.3 (600 s)',lambda:self.board_run(True)).pack(side='left',padx=8)
        ttk.Label(p,text='Board HIL requires a flashed ESP32, configured ports and stand-ins. Never use these HIL commands with the physical rig connected.',wraplength=850).pack(anchor='w',pady=10)
        row=ttk.Frame(p);row.pack(fill='x',pady=6)
        self.add_button(row,'Virtual safety batch (110 runs)',lambda:self.batch('safety')).pack(side='left',padx=(0,8))
        self.add_button(row,'Virtual performance batch',lambda:self.batch('performance')).pack(side='left')
        ttk.Label(p,text='Batch runs save JSON and a Markdown summary. Includes repeated frames and M2 restart; strict timeout and reset checks.',wraplength=740).pack(anchor='w')
        self.add_button(p,'Custom virtual test / editable inputs',self.custom_test).pack(anchor='w',pady=(10,0))
        ttk.Label(p,text='Explore your own inputs without changing official acceptance limits.',wraplength=740).pack(anchor='w')
        ttk.Separator(p).pack(fill='x',pady=12)
        ttk.Label(p,text='Demo workflow',style='Heading.TLabel').pack(anchor='w')
        ttk.Label(p,text='1. Open the manual panel and demonstrate hold, target changes and fault recovery.\n2. Close the panel and open Evidence & reports to review saved runs.\n3. Use the execution log to see actual command output and exit codes.\n4. Distinguish virtual measurements, ESP32 HIL and rig tests; missing evidence is not PASS.',justify='left').pack(anchor='w',pady=8)

    def add_button(self,p,label,command):
        b=ttk.Button(p,text=label,command=command); self.buttons.append(b); return b

    def confirm_board(self):
        if not (ROOT/'config/hil_config.json').exists():
            messagebox.showerror('Configuration missing','Configure config/hil_config.json before running real-board HIL. See the module README.'); return False
        return messagebox.askyesno('ESP32 HIL only','Confirm the latest ESP32 firmware is flashed, the stand-in serial links are ready, and no real blowers or physical rig are connected.')

    def live(self,extended=False):
        argv=[sys.executable,str(Path(__file__).with_name('parameters.py') if extended else HIL/'hil_sim.py'),'--scenario','manual' if extended else self.scenario.get(),'--plot']
        if self.mode.get()=='Virtual board':
            folder=GENERATED/'verification_ui'; folder.mkdir(parents=True,exist_ok=True)
            binary=folder/('vboard.exe' if os.name=='nt' else 'vboard')
            self.launch([build_command(binary),argv+['--virtual',str(binary)]], show_log=False)
        elif self.confirm_board(): self.launch([argv],show_log=False)

    def batch(self,kind):
        folder=GENERATED/'verification_ui';folder.mkdir(parents=True,exist_ok=True)
        binary=folder/('vboard.exe' if os.name=='nt' else 'vboard')
        self.launch([build_command(binary),[sys.executable,str(Path(__file__).with_name('verification.py')),kind,str(binary)]])

    def custom_test(self):
        if self.busy:
            return
        win=tk.Toplevel(self.run_tab)
        win.title('Custom virtual test — exploratory only')
        win.geometry('620x650')
        frame=ttk.Frame(win,padding=14);frame.pack(fill='both',expand=True)
        scenario=tk.StringVar(value='hold')
        ttk.Label(frame,text='Scenario (virtual board only)').pack(anchor='w')
        sel=ttk.Combobox(frame,textvariable=scenario,values=custom.SCENARIOS,state='readonly')
        sel.pack(fill='x',pady=4)
        ttk.Label(frame,text='Inputs are simulation settings. Fixed firmware safety limits are unchanged. Results are not official PASS/FAIL.',wraplength=570).pack(anchor='w',pady=6)
        fields=ttk.Frame(frame);fields.pack(fill='x')
        entries={}
        def render(*_):
            for w in fields.winfo_children():w.destroy()
            entries.clear()
            for i,k in enumerate(custom.active_fields(scenario.get())):
                label,default,lo,hi=custom.FIELDS[k]
                ttk.Label(fields,text=label).grid(row=i,column=0,sticky='w',pady=3)
                v=tk.StringVar(value=str(default));entries[k]=v
                ttk.Entry(fields,textvariable=v,width=14).grid(row=i,column=1,padx=8)
                ttk.Label(fields,text=f'{lo:g} – {hi:g}').grid(row=i,column=2,sticky='w')
        def launch_custom():
            if self.busy:return
            try:
                values=custom.validate(scenario.get(),{k:v.get() for k,v in entries.items()})
            except ValueError as exc:
                messagebox.showerror('Invalid input',str(exc),parent=win);return
            folder=GENERATED/'verification_ui';folder.mkdir(parents=True,exist_ok=True)
            binary=folder/('vboard.exe' if os.name=='nt' else 'vboard')
            argv=[sys.executable,str(Path(__file__).with_name('custom.py')),str(binary),'--scenario',scenario.get()]
            for k,v in values.items():argv.extend(['--'+k,str(v)])
            win.destroy()
            self.launch([build_command(binary),argv])
        sel.bind('<<ComboboxSelected>>',render);render()
        ttk.Button(frame,text='Run custom test and save evidence',command=launch_custom).pack(anchor='w',pady=12)

    def board_run(self,long):
        if self.confirm_board(): self.launch([[sys.executable,str(HIL/'run_board_hil.py')]+(['--r33','600'] if long else [])])

    def launch(self, commands, show_log=True):
        if self.busy: return
        self.busy=True
        for b in self.buttons: b.state(['disabled'])
        self.status.set('Running existing tool — see Execution log')
        self.write(self.log,'')
        if show_log: self.nb.select(self.log_tab)
        def worker():
            rc=1
            try:
                for cmd in commands:
                    self.events.put(('line','\n$ '+subprocess.list2cmdline(cmd)+'\n'))
                    env=os.environ.copy(); env['PYTHONUNBUFFERED']='1'
                    # Do not inherit a headless backend for interactive plots.
                    if '--plot' in cmd: env.pop('MPLBACKEND',None)
                    with subprocess.Popen(cmd,cwd=ROOT,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT,text=True,encoding='utf-8',errors='replace') as proc:
                        assert proc.stdout is not None
                        for line in proc.stdout: self.events.put(('line',line))
                        rc=proc.wait()
                    self.events.put(('line',f'\nExit code: {rc}\n'))
                    if rc: break
            except Exception as exc: self.events.put(('line',f'\nERROR: {exc}\n')); rc=1
            finally: self.events.put(('done',rc))
        threading.Thread(target=worker,daemon=True).start()

    def poll(self):
        while True:
            try: kind,val=self.events.get_nowait()
            except queue.Empty: break
            if kind=='line': self.write(self.log,val,True)
            else:
                self.busy=False
                for b in self.buttons: b.state(['!disabled'])
                self.status.set(f'Tool exited with code {val}. Inspect report for requirement results; exit code alone is not proof.')
                self.refresh()
        self.after(100,self.poll)

    def make_requirements(self):
        p=self.req_tab
        ttk.Label(p,text='Requirement-based verification',style='Heading.TLabel').pack(anchor='w')
        ttk.Label(p,text='Select a requirement and a saved JSON run. Measurement checks are not full requirement certification.',wraplength=730).pack(anchor='w',pady=6)
        row=ttk.Frame(p);row.pack(fill='x',pady=6)
        self.req=tk.StringVar(value='R3.1'); c=ttk.Combobox(row,textvariable=self.req,values=list(REQS),state='readonly',width=10);c.pack(side='left');c.bind('<<ComboboxSelected>>',lambda _:self.show_requirement())
        self.dataset=tk.StringVar();self.dsbox=ttk.Combobox(row,textvariable=self.dataset,state='readonly',width=50);self.dsbox.pack(side='left',fill='x',expand=True,padx=8);self.dsbox.bind('<<ComboboxSelected>>',lambda _:self.show_requirement())
        ttk.Button(row,text='Refresh',command=self.refresh_requirements).pack(side='left')
        self.reqdetail=tk.StringVar();ttk.Label(p,textvariable=self.reqdetail,wraplength=750,justify='left').pack(anchor='w',pady=10)
        self.reqtree=ttk.Treeview(p,columns=('metric','measured','limit','result'),show='tree headings',height=11);self.reqtree.heading('#0',text='Scenario / seed');self.reqtree.column('#0',width=175)
        for key,w in [('metric',145),('measured',115),('limit',110),('result',90)]:self.reqtree.heading(key,text=key.title());self.reqtree.column(key,width=w)
        self.reqtree.tag_configure('FAIL',foreground='#b91c1c');self.reqtree.tag_configure('PASS',foreground='#166534')
        self.reqtree.pack(fill='both',expand=True)
        self.reqsummary=tk.StringVar();ttk.Label(p,textvariable=self.reqsummary,wraplength=750).pack(anchor='w',pady=8)
        self.req_paths={}

    def refresh_requirements(self):
        if not hasattr(self,'dsbox'):return
        self.req_paths={str(p.relative_to(REPORTS)):p for p in evidence_files() if p.suffix=='.json' and ('hil_virtual' in p.name or 'hil_board' in p.name or 'verification_' in p.name or p.name=='results.json')}
        self.dsbox['values']=list(self.req_paths)
        if self.dataset.get() not in self.req_paths:self.dataset.set(next(iter(self.req_paths),''))
        self.show_requirement()

    def show_requirement(self):
        rid=self.req.get();title,inputs,outputs,limit,tests=REQS[rid]
        self.reqdetail.set(f'{rid} — {title}\nInput: {inputs}\nOutput: {outputs}\nExpected: {limit}\nProcedure / evidence: {tests}')
        self.reqtree.delete(*self.reqtree.get_children());p=self.req_paths.get(self.dataset.get());matches=[]
        if p:
            try: matches=[(n,c) for n,c in evidence_rows(p) if c['requirement']==rid]
            except Exception as e:self.reqsummary.set(f'Cannot read evidence: {e}');return
        for name,c in matches:self.reqtree.insert('','end',text=name,values=(c['metric'],str(c['value']),c['limit'],c['result']),tags=(c['result'],))
        if not matches:self.reqsummary.set('No matching measurements in selected run. Inspect native/CI reports separately. NOT RUN here does not mean failure.')
        else:
            n=sum(c['result']=='PASS' for _,c in matches);self.reqsummary.set(f'{source_label(p)} | {n}/{len(matches)} individual checks PASS. Not full requirement status; review run notes, coverage and original reports.')

    def make_evidence(self):
        p=self.ev_tab
        top=ttk.Frame(p); top.pack(fill='x',pady=(0,8))
        ttk.Label(top,text='Category').pack(side='left')
        self.filter=tk.StringVar(value=CATEGORIES[0]); box=ttk.Combobox(top,textvariable=self.filter,values=CATEGORIES,state='readonly',width=24); box.pack(side='left',padx=8); box.bind('<<ComboboxSelected>>',lambda e:self.refresh())
        ttk.Button(top,text='Refresh saved evidence',command=self.refresh).pack(side='left',padx=6)
        ttk.Button(top,text='Replay selected HIL CSV',command=self.replay).pack(side='left',padx=6)
        split=ttk.Panedwindow(p,orient='horizontal'); split.pack(fill='both',expand=True)
        left=ttk.Frame(split); right=ttk.Frame(split); split.add(left,weight=1); split.add(right,weight=3)
        self.tree=ttk.Treeview(left,columns=('type',),show='tree headings',selectmode='browse'); self.tree.heading('#0',text='Saved evidence'); self.tree.heading('type',text='Type'); self.tree.column('#0',width=310); self.tree.column('type',width=65,stretch=False)
        sb=ttk.Scrollbar(left,command=self.tree.yview); self.tree.configure(yscrollcommand=sb.set); sb.pack(side='right',fill='y'); self.tree.pack(fill='both',expand=True); self.tree.bind('<<TreeviewSelect>>',self.select)
        self.meta=tk.StringVar(value='Select a file'); ttk.Label(right,textvariable=self.meta,wraplength=650,padding=8).pack(fill='x')
        self.preview=ttk.Frame(right); self.preview.pack(fill='both',expand=True)

    def refresh(self):
        if not hasattr(self,'tree'): return
        self.files=[p for p in evidence_files() if self.filter.get()==CATEGORIES[0] or category(p)==self.filter.get()]
        self.tree.delete(*self.tree.get_children())
        for i,p in enumerate(self.files): self.tree.insert('', 'end', iid=str(i), text=str(p.relative_to(REPORTS)),values=(p.suffix[1:].upper(),))
        self.refresh_requirements()
        self.clear_preview(); self.meta.set(f'{len(self.files)} saved files — select one. No evidence is fabricated.' if self.files else 'No matching files. Run tests or choose another category.')

    def clear_preview(self):
        if self.figure is not None: self.figure.clear(); self.figure=None
        for w in self.preview.winfo_children(): w.destroy()
        self.canvas=None

    def selected(self):
        ids=self.tree.selection(); return self.files[int(ids[0])] if ids else None

    def select(self,_event=None):
        p=self.selected()
        if p is None: return
        self.clear_preview(); self.meta.set(f'{p.relative_to(ROOT)}\n{source_label(p)} | Saved evidence (not a live run)')
        try:
            if p.suffix.lower()=='.png':
                from matplotlib.image import imread
                fig,ax=self.new_figure(); ax.imshow(imread(p)); ax.axis('off'); self.draw(fig)
            elif p.suffix.lower()=='.csv' and 'fan_timing' in p.stem:
                self.show_timing(p)
            elif p.suffix.lower()=='.csv':
                self.show_hil_csv(p)
            elif p.suffix.lower()=='.json':
                data=json.loads(p.read_text(encoding='utf-8-sig'))
                if isinstance(data,dict) and isinstance(data.get('runs'),list):
                    self.meta.set(self.meta.get()+f" | {len(data['runs'])}/{data.get('expected_runs','?')} runs | complete: {data.get('complete','unknown')}");self.show_batch(p,data);return
                self.write(self.make_text(self.preview),json.dumps(data,indent=2,ensure_ascii=False))
            else:
                self.write(self.make_text(self.preview),p.read_text(encoding='utf-8',errors='replace')[:500_000])
        except Exception as exc: self.write(self.make_text(self.preview),f'Cannot preview: {exc}')

    def show_batch(self,p,data):
        from collections import defaultdict
        from matplotlib.figure import Figure
        groups=defaultdict(list);limits={}
        for run in data['runs']:
            for c in run.get('checks',[]):
                expected={'camera_loss':'last_real_to_disable_ms','bridged_only':'last_real_to_disable_ms','repeated_frame':'last_real_to_disable_ms','m2_restart':'last_real_to_disable_ms','fan_state_lost':'last_fan_state_to_disable_ms'}.get(run['name'],'off_after_loss_ms')
                if c['metric']!=expected:continue
                v=numeric(c['value']);
                if v is not None:groups[run['name']].append(v);limits[run['name']]=float(c['limit'].split()[-1])
        if not groups:
            if data.get('kind')=='performance':
                fig=Figure(figsize=(8,6),layout='constrained'); axes=fig.subplots(2,2)
                for ax,metric,title in zip(axes.flat,('mean_err_mm','p2p_mm','overshoot_mm','settle_s'),('Mean error (mm)','Peak-to-peak (mm)','Step overshoot (mm)','Step settling (s)')):
                    points=[(x['name'],numeric(c['value']),float(c['limit'].split()[-1])) for x in data['runs'] for c in x.get('checks',[]) if c['metric']==metric and numeric(c['value']) is not None]
                    if points:
                        names,values,thresholds=zip(*points); xs=range(len(names));ax.bar(xs,values,color='#2563eb');ax.scatter(xs,thresholds,marker='_',s=160,color='#dc2626');ax.set_xticks(list(xs),names,rotation=30,ha='right',fontsize=8)
                    else: ax.text(.5,.5,'No measurement',ha='center',transform=ax.transAxes)
                    ax.set_title(title);ax.grid(axis='y',alpha=.2)
                fig.suptitle('Virtual performance — measured values / red limits');self.draw(fig);return
            self.write(self.make_text(self.preview),json.dumps(data,indent=2,ensure_ascii=False));return
        fig=Figure(figsize=(7,5),layout='constrained');ax=fig.add_subplot(111);names=list(groups);xs=list(range(len(names)))
        ax.bar(xs,[max(groups[n]) for n in names],label='Worst observed',color='#2563eb');ax.scatter(xs,[limits[n] for n in names],marker='_',s=350,color='#dc2626',label='Limit')
        for i,n in enumerate(names):ax.text(i,max(groups[n])+2,f'{max(groups[n]):g} ms\nn={len(groups[n])}',ha='center',fontsize=8)
        ax.set_xticks(xs,names,rotation=20,ha='right');ax.set_ylabel('Disable latency (ms)');ax.legend();ax.set_title('Virtual safety — worst case\nTimeouts: last valid frame; M1 fault/E-stop: injection');ax.grid(axis='y',alpha=.2);self.draw(fig)

    def new_figure(self):
        from matplotlib.figure import Figure
        fig=Figure(figsize=(7,5),layout='constrained'); return fig,fig.add_subplot(111)

    def draw(self,fig):
        from matplotlib.backends.backend_tkagg import FigureCanvasTkAgg, NavigationToolbar2Tk
        self.figure=fig; self.canvas=FigureCanvasTkAgg(fig,master=self.preview); self.canvas.draw()
        toolbar=NavigationToolbar2Tk(self.canvas,self.preview,pack_toolbar=False); toolbar.update(); toolbar.pack(side='bottom',fill='x')
        self.canvas.get_tk_widget().pack(fill='both',expand=True)

    def show_timing(self,p):
        values=read_timing(p)
        if not values: raise ValueError('No interval samples')
        from matplotlib.figure import Figure
        fig=Figure(figsize=(7,5),layout='constrained'); a,b=fig.subplots(2,1)
        t,dt,seq,batch=zip(*values); a.plot(t,dt,lw=.7); a.axhline(12,ls='--',color='red',label='12 ms limit'); a.set(ylabel='Interval (ms)',xlabel='Time (s)'); a.legend(); a.grid(alpha=.2)
        b.hist(dt,bins=40); b.axvline(12,ls='--',color='red'); b.set(xlabel='Interval (ms)',ylabel='Count'); b.grid(alpha=.2)
        violations=sum(v>12+1e-6 for v in dt); seq_errors=sum(v!=1 for v in seq if v is not None); batched=sum(v is not None and v>1 for v in batch)
        fig.suptitle(f'Max {max(dt):.3f} ms | >12 ms: {violations} | sequence errors: {seq_errors}\nBatched observations: {batched} — physical UART timing needs independent verification')
        self.draw(fig)

    def show_hil_csv(self,p):
        with p.open(encoding='utf-8-sig',newline='') as f: rows=list(csv.DictReader(f))
        if not rows or 't_s' not in rows[0]: raise ValueError('Not a supported HIL time-series CSV')
        from matplotlib.figure import Figure
        fig=Figure(figsize=(7,5),layout='constrained'); a,b=fig.subplots(2,1,sharex=True)
        for ax,keys in [(a,('true_h_mm','meas_mm','board_target_mm','ref_mm')),(b,('rpm_cmd','rpm'))]:
            for key in keys:
                pts=[(numeric(r.get('t_s')),numeric(r.get(key))) for r in rows]; pts=[(x,y) for x,y in pts if x is not None and y is not None]
                if pts: x,y=zip(*pts); ax.plot(x,y,lw=1,label=key)
            if ax.lines: ax.legend(fontsize=8)
            ax.grid(alpha=.2)
        a.set_ylabel('Height (mm)'); b.set_ylabel('Speed (rpm)'); b.set_xlabel('Time (s)'); self.draw(fig)

    def replay(self):
        p=self.selected()
        if p is None or p.suffix.lower()!='.csv' or 'fan_timing' in p.stem:
            messagebox.showinfo('Replay','Select a HIL scenario CSV (not a fan timing CSV).'); return
        self.launch([[sys.executable,str(HIL/'live_plot.py'),str(p)]],show_log=False)

    def close_app(self):
        if self.busy: messagebox.showinfo('Tool running','Close the live plot or let the current test command finish first.'); return
        self.destroy()

if __name__=='__main__':
    if not (ROOT/'tests/run_all.py').is_file() or not (HIL/'hil_sim.py').is_file():
        raise SystemExit('Copy verification_ui/ into modules/m3-control-firmware/ before launching.')
    App().mainloop()
