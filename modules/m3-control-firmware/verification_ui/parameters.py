"""Additive manual HIL extension. Existing simulator, plot, and core are not edited."""
from __future__ import annotations
import json, math, queue, subprocess, sys, time, uuid
from pathlib import Path
from datetime import datetime
from functools import partial
import tkinter as tk
from tkinter import ttk

ROOT = Path(__file__).resolve().parents[1]
HIL = ROOT / 'standins' / 'hil'
PARAMS = {'kp': (0,200,'rpm/mm'), 'ki': (0,200,'rpm/(mm·s)'), 'kd': (0,50,'rpm·s/mm'),
          'hover_rpm': (500,6000,'rpm'), 'rate_rpm_s': (100,20000,'rpm/s'),
          'n_min_rpm': (0,3000,'rpm'), 'n_max_rpm': (1000,6000,'rpm')}
READONLY = {'height_timeout_ms':200,'fan_state_timeout_ms':100,'abs_max_rpm':6000,'max_power_pm':900,'launch_push_ms':1500}

def validate(name, value):
    if name not in PARAMS and name not in READONLY: raise ValueError('Unknown parameter')
    v=float(value)
    if not math.isfinite(v): raise ValueError('Finite numbers only')
    return v

class Bridge:
    def __init__(self, path):
        self.requests=queue.Queue(); self.events=queue.Queue(); self.path=path
        self.pending={}; self.active=False
    def record(self, kind, **fields):
        row={'kind':kind,'wall_time':datetime.now().isoformat(timespec='milliseconds'),**fields}
        with self.path.open('a',encoding='utf-8') as f: f.write(json.dumps(row,ensure_ascii=False)+'\n')
        self.events.put(row)
    def attach(self, original):
        bridge=self
        class ExtendedOperator(original):
            def step(self, now):
                out=super().step(now)
                bridge.active=True
                # At most one operator change per iteration; real command encoder owns the request ID.
                try: name,value=bridge.requests.get_nowait()
                except queue.Empty: pass
                else:
                    rid=self.next_id
                    out.append(self.command(now,'set',param=name,value=value))
                    bridge.pending[rid]=(name,value,time.monotonic())
                    bridge.record('sent',request_id=rid,param=name,value=value,sim_t_s=now)
                for rid,(name,value,ts) in list(bridge.pending.items()):
                    if time.monotonic()-ts>0.5:
                        del bridge.pending[rid]
                        bridge.record('unconfirmed',request_id=rid,param=name,value=value,sim_t_s=now)
                return out
            def receive(self,now,datagrams):
                before=len(self.acks)
                super().receive(now,datagrams)
                for ack in self.acks[before:]:
                    rid=ack.get('request_id')
                    if rid not in bridge.pending: continue
                    name,value,_=bridge.pending.pop(rid)
                    if ack.get('cmd')!='set' or ack.get('param')!=name:
                        bridge.record('unconfirmed',request_id=rid,param=name,value=value,reason='mismatched_ack',sim_t_s=now)
                    else:
                        bridge.record('ack',request_id=rid,param=name,value=value,ok=ack.get('ok') is True,applied=ack.get('applied'),reason=ack.get('reason'),sim_t_s=now)
        return ExtendedOperator

class ParameterWindow:
    def __init__(self,parent,bridge):
        self.bridge=bridge; self.window=tk.Toplevel(parent); self.window.title('M3 • Live parameter commands (HIL only)'); self.window.geometry('730x540')
        self.window.protocol('WM_DELETE_WINDOW',self.window.withdraw)
        self.window.minsize(520, 365)
        p=ttk.Frame(self.window,padding=16); p.pack(fill='both',expand=True)
        ttk.Label(p,text='Live controller parameters',font=('Segoe UI',16,'bold')).pack(anchor='w')
        ttk.Label(p,text='Sends real SET messages through the existing M5 stand-in. Confirmed values come only from firmware ACKs.',wraplength=650).pack(anchor='w',pady=8)
        row=ttk.Frame(p);row.pack(fill='x',pady=4)
        self.name=tk.StringVar(value='kp');self.value=tk.StringVar(value='1.8'); self.info=tk.StringVar(); self.state=tk.StringVar(value='No request sent')
        cmb=ttk.Combobox(row,textvariable=self.name,values=list(PARAMS),state='readonly',width=17);cmb.pack(side='left');cmb.bind('<<ComboboxSelected>>',lambda _:self.update_range())
        entry=ttk.Entry(row,textvariable=self.value,width=14)
        entry.pack(side='left',padx=8)
        entry.bind('<Return>',lambda _:self.apply())
        self.send=ttk.Button(row,text='Apply',command=self.apply);self.send.pack(side='left')
        ttk.Label(p,textvariable=self.info).pack(anchor='w'); self.update_range()
        ttk.Label(p,textvariable=self.state,wraplength=650).pack(anchor='w',pady=8)
        table_frame=ttk.Frame(p)
        self.table=ttk.Treeview(table_frame,columns=('sent','result','applied','reason'),show='tree headings',height=7)
        self.table.heading('#0',text='Parameter');self.table.column('#0',width=105)
        for c in ('sent','result','applied','reason'):
            self.table.heading(c,text=c.title());self.table.column(c,width=95,minwidth=65)
        scrollbar=ttk.Scrollbar(table_frame,command=self.table.yview)
        self.table.configure(yscrollcommand=scrollbar.set)
        scrollbar.pack(side='right',fill='y')
        self.table.pack(side='left',fill='both',expand=True)
        table_frame.pack(fill='both',expand=True)
        ttk.Label(p,text='Fixed safety limits (read-only): 200 ms height, 100 ms fan state, 6000 rpm absolute, 900‰ power, 1500 ms launch.',wraplength=650).pack(anchor='w',pady=8)
        ttk.Button(p,text='Test read-only rejection (abs_max_rpm)',command=lambda:self.submit('abs_max_rpm',6000)).pack(anchor='w')
        self.waiting=False;self.window.after(100,self.poll)
    def update_range(self):
        lo,hi,u=PARAMS[self.name.get()];self.info.set(f'Firmware range: {lo:g}–{hi:g} {u}. Out-of-range values may be submitted to demonstrate rejection.')
    def apply(self):
        try: self.submit(self.name.get(),validate(self.name.get(),self.value.get()))
        except ValueError as e: self.state.set(str(e))
    def submit(self,name,value):
        if self.waiting or not self.bridge.active: self.state.set('Wait for the running HIL session / previous ACK.');return
        self.waiting=True;self.state.set(f'Pending: {name} = {value:g}');self.bridge.requests.put((name,value))
    def poll(self):
        while True:
            try: e=self.bridge.events.get_nowait()
            except queue.Empty: break
            if e['kind']=='sent': continue
            self.waiting=False
            result='ACCEPTED' if e.get('ok') else 'REFUSED' if e['kind']=='ack' else 'UNCONFIRMED'
            applied=e.get('applied')
            shown='Unavailable' if applied is None else applied
            reason=e.get('reason') or 'no ACK within 500 ms'
            self.table.insert('',0,text=e['param'],values=(e['value'],result,shown,reason))
            self.state.set(f"{e['param']}: {result} | applied: {shown} | {reason}")
        self.window.after(100,self.poll)

def main(args=None, *, demo=None):
    sys.path.insert(0,str(HIL))
    import matplotlib
    matplotlib.use('TkAgg')
    import hil_sim, live_plot
    from matplotlib.widgets import Button
    if args is None:
        args = hil_sim.parse_args()
    args.scenario='manual';args.realtime=True
    out=ROOT/'reports/generated';out.mkdir(parents=True,exist_ok=True)
    mode='virtual' if args.virtual else 'board'
    base=out/f'live_{mode}_{datetime.now():%Y-%m-%d_%H-%M-%S}_{uuid.uuid4().hex[:8]}'
    args.output_dir = args.output_dir or base
    args.output_dir.mkdir(parents=True,exist_ok=True)
    bridge=Bridge(args.output_dir/f'parameter_commands_{mode}.log')
    record={'kind':'live','source':'Virtual board' if args.virtual else 'ESP32 HIL',
            'scenario':'manual','execution':'failed'}
    for key, git in (('commit',['rev-parse','HEAD']),('working_tree',['status','--porcelain'])):
        try:
            record[key]=subprocess.check_output(['git',*git],cwd=ROOT,text=True).strip()
        except (OSError, subprocess.CalledProcessError):
            record[key]='unknown'
    started=time.perf_counter()
    operator = demo.operator(hil_sim.Operator) if demo else hil_sim.Operator
    factories = {"operator_factory": bridge.attach(operator)}
    if demo:
        factories.update(hold_targets_factory=demo.targets(), virtual_board_factory=demo.board())
    def panel(fig,control,level0):
        widgets=live_plot._panel(fig,control,level0)
        if demo:
            demo.add_controls(widgets, fig)
        holder=[]
        def open_parameters(_):
            if not holder: holder.append(ParameterWindow(fig.canvas.manager.window,bridge))
            else: holder[0].window.deiconify();holder[0].window.lift()
        ax=fig.add_axes((.735,.025,.25,.045));b=Button(ax,'Live PID / parameters');b.on_clicked(open_parameters);widgets['parameters']=b
        def close(_):
            if holder:
                try: holder[0].window.destroy()
                except tk.TclError: pass
        fig.canvas.mpl_connect('close_event',close)
        return widgets
    try:
        result=live_plot.run_with_plot(partial(hil_sim.run, **factories), args, panel_factory=panel)
        record.update(execution='completed',inputs=result.inputs,measurements=result.__dict__)
        print(json.dumps(result.__dict__,indent=2))
    except Exception as exc:
        record['error'] = str(exc)
        raise
    finally:
        record['execution_seconds']=time.perf_counter()-started
        if bridge.path.is_file():
            record['artifacts']=[str(bridge.path)]
        manifest=base.with_suffix('.json')
        manifest.write_text(json.dumps(record,indent=2),encoding='utf-8')
        print(f'Evidence: {manifest}',flush=True)

if __name__=='__main__': main()
