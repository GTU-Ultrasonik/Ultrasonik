// A rolling five-minute window. Each sample uses the gateway's receive time.
const lines=[
  ['position','height','target','#58e4c3','Ball height · cm'],
  ['speed','rpm','wanted','#a999ff','Bottom blower · rpm'],
  ['delta','error',null,'#ffbb76','Tracking error · cm']
];
const fmt=v=>Number.isFinite(v)?String(+v.toFixed(1)):'—';
export function charts(){
  const el=id=>document.getElementById(id);
  let windowSec=10, samples=[], last={}, times={}, markers=[], hover=null;
  const clear=()=>{samples=[];last={};times={};markers=[];};
  const visible=()=>samples.filter(s=>s.t>=samples.at(-1).t-windowSec);
  function ingest(items){
    if(!items.length)return;
    const t=Math.max(...items.map(i=>i.rx))/1000;
    if(t<samples.at(-1)?.t)clear();
    for(const {msg:m,rx} of items){
      const value=(k,v)=>{last[k]=v;times[k]=rx/1000;};
      if(m.type==='height'){
        value('height',m.filt_valid?m.filt_mm/10:null);
        value('raw',m.raw_valid?m.raw_mm/10:null);
      }
      if(m.type==='model_height') value('model',m.valid?m.h_mm/10:null);
      if(m.type==='status'){
        value('target',m.target_valid?m.target_mm/10:null);
        value('rpm',m.rpm);value('wanted',m.n_wanted_rpm);
      }
    }
    const row={t};
    for(const k in last)row[k]=t-times[k]<.5?last[k]:null;
    if(row.target!=null&&row.height!=null) row.error=row.target-row.height;
    samples.push(row);
    while(samples.length&&samples[0].t<t-300)samples.shift();
    while(markers.length&&markers[0].t<t-300)markers.shift();
  }
  function draw([id,key,ref,color],data,end){
    const canvas=el(id),ctx=canvas.getContext('2d'),ratio=devicePixelRatio;
    const W=canvas.clientWidth,H=canvas.clientHeight;
    const left=39,top=8,bottom=H-21,right=W-12;
    if(right<70||bottom<30)return;
    if(canvas.width!==Math.round(W*ratio)||canvas.height!==Math.round(H*ratio)){
      canvas.width=Math.round(W*ratio);canvas.height=Math.round(H*ratio);
    }
    ctx.setTransform(ratio,0,0,ratio,0,0);
    ctx.clearRect(0,0,W,H);
    const start=end-windowSec;
    let low=Infinity,high=-Infinity;
    for(const s of data)for(const k of [key,ref]){
      if(k&&Number.isFinite(s[k])){low=Math.min(low,s[k]);high=Math.max(high,s[k]);}
    }
    if(!Number.isFinite(low))low=high=0;
    if(key==='error'){
      high=Math.max(1,Math.ceil(Math.max(-low,high)*1.14));low=-high;
    }else{
      const pad=Math.max(key==='rpm'?200:5,(high-low)*.16);
      const tick=key==='rpm'?100:1;
      high=Math.ceil((high+pad)/tick)*tick;low=Math.max(0,Math.floor((low-pad)/tick)*tick);
    }
    const x=t=>left+(t-start)/windowSec*(right-left), y=v=>top+(high-v)/(high-low)*(bottom-top);
    function path(x1,y1,x2,y2,stroke){
      ctx.beginPath();ctx.moveTo(x1,y1);ctx.lineTo(x2,y2);ctx.strokeStyle=stroke;ctx.stroke();
    }
    ctx.font=W>500?'13px Consolas, monospace':'11px Consolas, monospace'; ctx.fillStyle='#a3aebd';ctx.textAlign='right';
    ctx.lineWidth=1;
    for(let i=0;i<=2;i++){
      const v=low+i*(high-low)/2;
      path(left,y(v),right,y(v),'#2a303a');ctx.fillText(fmt(v),left-8,y(v)+4);
    }
    for(let i=0;i<=5;i++){
      const dt=windowSec*i/5,px=x(end-dt);
      path(px,top,px,bottom,'#212832');
      ctx.textAlign=i===5?'left':'center';ctx.fillText(i?'-'+dt+'s':'now',px,H-3);
    }
    ctx.save();ctx.beginPath();ctx.rect(left,0,right-left+5,bottom+2);ctx.clip();
    ctx.setLineDash([2,5]);
    for(const m of markers)if(m.t>=start)path(x(m.t),0,x(m.t),bottom,'#8492a9');
    ctx.setLineDash([]);
    function plot(k,stroke,fill){
      ctx.lineWidth=fill?1.9:1.35;ctx.lineJoin='round';ctx.strokeStyle=stroke;
      ctx.setLineDash(fill?[]:[5,4]);
      const shade=ctx.createLinearGradient(0,top,0,bottom);
      shade.addColorStop(0,stroke+'48');shade.addColorStop(1,stroke+'02');
      let first=null,prev=null;
      function finish(){
        if(!prev)return;
        ctx.stroke();
        if(fill){
          ctx.lineTo(x(prev.t),bottom);ctx.lineTo(x(first.t),bottom);
          ctx.closePath();ctx.fillStyle=shade;ctx.fill();
        }
        prev=null;
      }
      for(const s of data){
        if(!Number.isFinite(s[k])){finish();continue;}
        if(prev&&s.t-prev.t>.5)finish();
        if(!prev){first=s;ctx.beginPath();ctx.moveTo(x(s.t),y(s[k]));}
        else ctx.lineTo(x(s.t),y(s[k]));
        prev=s;
      }
      finish();
    }
    plot(key,color,true);
    if(ref)plot(ref,'#ffc477',false);
    ctx.setLineDash([]);
    const chosen=hover===null?data.at(-1):data.reduce((a,b)=>Math.abs(b.t-hover)<Math.abs(a.t-hover)?b:a,data[0]);
    if(chosen&&Number.isFinite(chosen[key])){
      const px=x(chosen.t),py=y(chosen[key]);
      if(hover!==null)path(px,top,px,bottom,'#758092');
      ctx.fillStyle=color;ctx.beginPath();ctx.arc(px,py,3.4,0,Math.PI*2);ctx.fill();
      if(hover!==null){
        const label=fmt(chosen[key])+'  −'+(end-chosen.t).toFixed(1)+'s';
        ctx.textAlign='left';const width=ctx.measureText(label).width+12,tx=Math.max(left,Math.min(right-width,px+8));
        ctx.fillStyle='#303947';ctx.fillRect(tx,0,width,19);ctx.fillStyle='white';ctx.fillText(label,tx+6,13);
      }
    }
    ctx.restore();
  }
  for(const [id] of lines){
    el(id).onpointermove=e=>{
      if(samples.length)hover=samples.at(-1).t-windowSec*(1-Math.max(0,Math.min(1,(e.offsetX-39)/(el(id).clientWidth-51))));
    };
    el(id).onpointerleave=()=>{hover=null;};
  }
  for(const b of document.querySelectorAll('[data-sec]')) b.onclick=()=>{
    windowSec=Number(b.dataset.sec);
    for(const c of el('ranges').children)c.setAttribute('aria-pressed',c===b);
  };
  function render(){
    const data=visible(),s=data.at(-1)||{};
    for(const k of ['height','rpm','error'])el(k).textContent=Number.isFinite(s[k])?(Math.abs(s[k])<.05?0:s[k]).toFixed(k==='rpm'?0:1):'—';
    el('target').textContent='Target '+fmt(s.target)+' cm';
    el('wanted').textContent='Target '+fmt(s.wanted)+' rpm';
    let n=0,sum=0;
    for(const r of data)if(Number.isFinite(r.error)){sum+=Math.abs(r.error);n++;}
    el('mean').textContent='Mean |error| '+(n?(sum/n).toFixed(2):'—')+' cm';
    for(const line of lines)draw(line,data,s.t||0);
  }
  const download=(file,blob)=>{
    const a=document.createElement('a');a.href=URL.createObjectURL(blob);
    a.download='ultrasonik-'+Date.now()+file;a.click();setTimeout(()=>URL.revokeObjectURL(a.href),3000);
  };
  el('export').onclick=()=>{el('menu').hidden=!el('menu').hidden;};
  document.addEventListener('click',e=>{if(!e.target.closest('#export'))el('menu').hidden=true;});
  el('csv').onclick=()=>{
    const rows=['rx_s,target_cm,filtered_cm,raw_cm,model_cm,rpm,wanted_rpm,error_cm'];
    for(const s of visible())rows.push([s.t,s.target,s.height,s.raw,s.model,s.rpm,s.wanted,s.error?.toFixed(3)].join(','));
    for(const m of markers)if(m.t>=samples.at(-1)?.t-windowSec)rows.push('# marker,'+m.t+',"'+m.label.replaceAll('"','""')+'"');
    download('.csv',new Blob([rows.join('\n')],{type:'text/csv'}));
  };
  el('png').onclick=()=>{
    const c=document.createElement('canvas'),g=c.getContext('2d');
    c.width=el('position').width+64;c.height=lines.reduce((n,[id])=>n+el(id).height+75,0)+30;
    g.fillStyle='#13171d';g.fillRect(0,0,c.width,c.height);g.font='bold 20px Segoe UI';g.fillStyle='white';
    let y=0;for(const [id,,,,label] of lines){g.fillText(label,32,y+39);g.drawImage(el(id),32,y+58);y+=el(id).height+75;}
    c.toBlob(blob=>download('.png',blob));
  };
  return {clear,ingest,render,mark:(rx,label)=>markers.push({t:rx/1000,label})};
}
