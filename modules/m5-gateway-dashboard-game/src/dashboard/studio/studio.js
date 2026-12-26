// DOM, Canvas, downloads and WebSocket bindings for the C99 Studio renderer.
import {mountViewer, scaleBindings} from './viewer.js';

const el = id => document.getElementById(id);
const encoder = new TextEncoder(), decoder = new TextDecoder();
let api, socket, feed, ctx, hover = -1;
const bytes = (p,n) => new Uint8Array(api.memory.buffer,p,n);
const text = (p,n) => decoder.decode(bytes(p,n));
function str(p) {
  const data = new Uint8Array(api.memory.buffer,p);
  return decoder.decode(data.subarray(0,data.indexOf(0)));
}
const node = p => el(str(p));
const content = (e,t) => { if (e.textContent !== t) e.textContent = t; };
const fields = [];
const env = {
  js_sin:Math.sin, js_cos:Math.cos, js_exp:Math.exp,
  js_ws_send(p,n) { if (socket?.readyState === WebSocket.OPEN) socket.send(text(p,n)); },
  js_stamp(p,n) {
    const date = new Date();
    const local = new Date(date.getTime()-date.getTimezoneOffset()*60000);
    return encoder.encodeInto(local.toISOString().slice(0,19).replace('T','_').replaceAll(':','-'),bytes(p,n)).written;
  },
  js_download(p,n,data,size,mime,length) {
    const a = document.createElement('a');
    a.download = text(p,n);
    a.href = URL.createObjectURL(new Blob([bytes(data,size).slice()],{type:text(mime,length)}));
    a.click();
    setTimeout(()=>URL.revokeObjectURL(a.href),5000);
  },
  ui_text(id,t) { content(node(id),str(t)); },
  ui_title(id,t) { const e=node(id), v=str(t); if(e.title!==v)e.title=v; },
  ui_class(id,name,on) { node(id).classList.toggle(str(name),!!on); },
  ui_hidden(id,hide) { const e=node(id); if(e.hidden!==!!hide)e.hidden=!!hide; },
  ui_disabled(id,off) { const e=node(id); if(e.disabled!==!!off)e.disabled=!!off; },
  ui_pressed(id,on) {
    const e=node(id);
    if(e.getAttribute('aria-pressed')!==String(!!on))e.setAttribute('aria-pressed',!!on);
  },
  ui_dialog(id,show) {
    const dialog=node(id);
    if(!!show!==dialog.open)show ? dialog.showModal() : dialog.close();
  },
  ui_led(i,p) { el('strip-'+i).style.setProperty('--led',str(p)); },
  ui_clear(id) { node(id).replaceChildren(); },
  ui_line(id,p) {
    const parent=node(id), line=document.createElement(parent.tagName==='OL'?'li':'div');
    line.textContent=str(p); parent.append(line);
  },
  ui_slider(i,owner,name,label,min,max,step,help) {
    const row=el('setting').content.firstElementChild.cloneNode(true);
    const input=row.querySelector('input'), caption=row.querySelector('label');
    const parent=el('params-'+str(owner));
    if(!parent)return;
    input.id='param-'+str(name);
    caption.htmlFor=input.id; caption.title=str(help); caption.textContent=str(label);
    Object.assign(input,{min,max,step});
    input.oninput=()=>api.studio_slider(i,+input.value,0,performance.now());
    input.onchange=()=>api.studio_slider(i,+input.value,1,performance.now());
    input.onpointercancel=input.onblur=()=>api.studio_slider(i,+input.value,-1,performance.now());
    fields[i]={row,input,output:row.querySelector('output'),badge:row.querySelector('small')};
    parent.append(row);
  },
  ui_value(i,v,fill,p,kind,reason,off) {
    if(!fields[i])return;
    const {row,input,output,badge}=fields[i], label=str(p), state=str(kind);
    if(input.disabled!==!!off)input.disabled=!!off;
    if(+input.value!==v)input.value=v;
    input.style.setProperty('--fill',fill+'%');
    if(output.textContent!==label){content(output,label);input.setAttribute('aria-valuetext',label);}
    row.classList.toggle('pending',state==='pending');
    content(badge,str(reason));
    if(badge.hidden!==!state)badge.hidden=!state;
  },
  ...scaleBindings(str),
  plot_hover() { return hover; },
  plot_begin(id) {
    const canvas=node(id), w=canvas.clientWidth, h=canvas.clientHeight, ratio=devicePixelRatio;
    if(canvas.width!==Math.round(w*ratio)||canvas.height!==Math.round(h*ratio)){
      canvas.width=Math.round(w*ratio);canvas.height=Math.round(h*ratio);
    }
    ctx=canvas.getContext('2d');
    ctx.setTransform(ratio,0,0,ratio,0,0);
    ctx.clearRect(0,0,w,h);
    ctx.font=w>500?'13px Consolas, monospace':'11px Consolas, monospace';
    return (w<<16)|h;
  },
  plot_line(x,y,u,v,color,dotted) {
    ctx.lineWidth=1; ctx.setLineDash(dotted?[2,5]:[]);
    ctx.beginPath();ctx.moveTo(x,y);ctx.lineTo(u,v);ctx.strokeStyle=str(color);ctx.stroke();
  },
  plot_text(x,y,p,align) {
    ctx.textAlign=align>0?'right':align<0?'left':'center';
    ctx.fillStyle='#a3aebd';ctx.fillText(str(p),x,y);
  },
  plot_path(p,n,color,fill,base) {
    const xy=new Float32Array(api.memory.buffer,p,n*2), stroke=str(color);
    ctx.lineWidth=fill?1.9:1.35;ctx.lineJoin='round';ctx.strokeStyle=stroke;
    ctx.setLineDash(fill?[]:[5,4]);
    ctx.beginPath();ctx.moveTo(xy[0],xy[1]);
    for(let i=2;i<xy.length;i+=2)ctx.lineTo(xy[i],xy[i+1]);
    ctx.stroke();
    if(fill){
      const shade=ctx.createLinearGradient(0,8,0,base);
      shade.addColorStop(0,stroke+'48');shade.addColorStop(1,stroke+'02');
      ctx.lineTo(xy[xy.length-2],base);ctx.lineTo(xy[0],base);ctx.closePath();ctx.fillStyle=shade;ctx.fill();
    }
  },
  plot_point(x,y,c,p) {
    const label=str(p);
    ctx.fillStyle=str(c);ctx.beginPath();ctx.arc(x,y,3.4,0,Math.PI*2);ctx.fill();
    if(!label)return;
    const width=ctx.measureText(label).width+12,tx=Math.max(39,Math.min(ctx.canvas.clientWidth-12-width,x+8));
    ctx.fillStyle='#303947';ctx.fillRect(tx,0,width,19);ctx.fillStyle='white';ctx.textAlign='left';
    ctx.fillText(label,tx+6,13);
  }
};

function input(value) {
  const data=encoder.encode(value), p=api.dash_wasm_inbuf(data.length+1);
  if(!p)throw Error('Dashboard input too large');
  const buffer=bytes(p,data.length+1);
  buffer.set(data);buffer[data.length]=0;
  return data.length;
}
function frame() {
  api.studio_frame(performance.now());
  el('run').dataset.action=str(api.studio_run());
}
function action(id) {
  input(id);api.studio_action(performance.now());frame();
}
function connect() {
  socket=new WebSocket((location.protocol==='https:'?'wss://':'ws://')+location.host+'/ws');
  socket.onopen=()=>{api.studio_init();api.dash_wasm_conn(1,performance.now());};
  socket.onmessage=e=>{
    api.dash_wasm_message(input(e.data),performance.now());
    feed?.(e.data);
  };
  socket.onclose=()=>{
    api.dash_wasm_conn(2,performance.now());
    frame();setTimeout(connect,1000);
  };
}
async function start() {
  const response=await fetch('studio.wasm');
  if(!response.ok)throw Error('Missing studio.wasm');
  api=(await WebAssembly.instantiate(await response.arrayBuffer(),{env})).instance.exports;
  api.studio_init();
  document.addEventListener('click',e=>{
    const b=e.target.closest('button');
    if(b?.dataset.action&&!b.disabled)action(b.dataset.action);
    if(b===el('export'))el('menu').hidden=!el('menu').hidden;
    else el('menu').hidden=true;
  });
  for(const canvas of document.querySelectorAll('article canvas')){
    canvas.onpointermove=e=>{hover=Math.max(0,Math.min(1,(e.offsetX-39)/(canvas.clientWidth-51)));};
    canvas.onpointerleave=()=>{hover=-1;};
  }
  el('confirm').oncancel=e=>{e.preventDefault();action('dlg-no');};
  el('log').onclick=()=>el('activity').showModal();
  el('dismiss').onclick=()=>el('activity').close();
  mountViewer(api).then(fn=>{feed=fn;}).catch(err=>{
    el('loading').hidden=false;
    el('loading').textContent='3D view unavailable · '+err.message;
  });
  connect();frame();
  setInterval(()=>{if(!document.hidden)frame();},100);
}
start().catch(error=>{el('loading').textContent='Studio could not start · '+error.message;console.error(error);});
