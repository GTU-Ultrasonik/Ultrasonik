import {mountViewer} from './viewer.js';
import {charts} from './charts.js';

const $=id=>document.getElementById(id);
const shapes={
  sliders:'M3 6h5m4 0h9M3 12h11m4 0h3M3 18h3m4 0h11M8 4v4h4V4zM14 10v4h4v-4zM6 16v4h4v-4z',
  undo:'M4 11a8 8 0 1 1 2 7M4 4v7h7',
  hold:'M2 12h7m6 0h7 M9 12a3 3 0 1 0 6 0a3 3 0 1 0-6 0',
  sine:'M1 12C4-1 9-1 12 12S20 25 23 12',asym:'M1 18L8 5l6 13h3l5-13',
  game:'M7 6h10c4 0 7 14 3 14l-5-4H9l-5 4C0 20 3 6 7 6ZM6 11h4M8 9v4m7-1h.2M18 10h.2',
  cube:'M12 2l9 5v10l-9 5-9-5V7zM3 7l9 5 9-5M12 12v10',
  expand:'M4 9V4h5m6 0h5v5m0 6v5h-5m-6 0H4v-5',
  home:'M3 10l9-8 9 8M5 9v12h14V9M10 21v-7h4v7',
  pulse:'M1 12h5l4-9 5 18 3-9h5',download:'M12 3v12m-5-5 5 5 5-5M4 15v5h16v-5',
  log:'M4 12a8 8 0 1 1 2 5M4 6v6h5m3-5v5l3 2',
  start:'M6 4v16l13-8z',stop:'M5 5h14v14H5z'
};
function icon(name){
  const i=document.createElement('i');
  i.innerHTML='<svg aria-hidden="true" width="18" height="18" viewBox="0 0 24 24" fill="'+
    (['stop','start'].includes(name)?'currentColor':'none')+'" stroke="currentColor" stroke-width="1.8" stroke-linejoin="round" stroke-linecap="round"><path d="'+shapes[name]+'"/></svg>';
  return i;
}
for(const i of document.querySelectorAll('[data-icon]'))i.replaceWith(icon(i.dataset.icon));
for(let n=1;n<=7;n++){
  const strip=document.createElement('span');strip.textContent=n;strip.title='Strip '+n+(n===1?' · lowest':n===7?' · highest':'');
  $('strips').append(strip);
}

const plots=charts();
let feed=null;
mountViewer().then(fn=>{feed=fn;}).catch(err=>{
  $('loading').hidden=false;$('loading').textContent='3D view unavailable · '+err.message;
});
let socket,hello,status,controller,req=0,mode='hold',fps,online={},lastData=0,restoring=false;
const fields=new Map(),pending=new Map();
const isOwner=()=>Boolean(hello&&hello.client===controller);
const fresh=key=>performance.now()-(online[key]??-Infinity)<1500;
const live=()=>isOwner()&&!hello.replay&&socket.readyState===WebSocket.OPEN&&fresh('m3');
function report(text,bad=false){
  const line=document.createElement('li'),time=document.createElement('time');
  time.textContent=new Date().toLocaleTimeString('en-GB');
  line.append(time,text);$('events').prepend(line);
  if($('events').childElementCount>80)$('events').lastChild.remove();
  $('notice').textContent=text;$('notice').classList.toggle('bad',bad);
}
function send(msg){if(socket.readyState===WebSocket.OPEN)socket.send(JSON.stringify(msg));}
function command(cmd,args={}){
  if(!live())return Promise.resolve(false);
  const id=++req;
  if(args.param)fields.get(args.param)?.row.classList.add('pending');
  return new Promise(resolve=>{
    const timer=setTimeout(()=>finish({client:hello?.client,client_req:id,state:'unconfirmed',cmd,...args}),1600);
    pending.set(id,{cmd,...args,done:ok=>{clearTimeout(timer);resolve(ok);}});
    send({ws:'cmd',client_req:id,cmd,...args});
  });
}
function finish(f){
  const mine=f.client===hello?.client||f.client==null;
  const p=mine?pending.get(f.client_req):null;
  const key=f.param||p?.param,item=fields.get(key);
  if(f.state==='pending'){item?.row.classList.add('pending');return;}
  const ok=f.state==='confirmed';
  if(ok&&f.mode)mode=f.mode;
  if(item){
    if(Number.isFinite(f.applied))item.value=f.applied;
    else if(ok&&Number.isFinite(f.value))item.value=f.value;
    item.paint(item.value);
    item.row.classList.remove('pending');
  }
  if(p){pending.delete(f.client_req);p.done(ok);}
  const what=item?.param.label||f.mode||f.cmd||p?.cmd||'Command';
  report(what+' · '+f.state+(f.reason&&f.reason!=='ok'?' ('+f.reason+')':''),!ok);
}
function controls(h){
  fields.clear();$('params').replaceChildren();
  for(const [owner,name] of [['m4','Trajectory'],['m3','Control loop'],['m2','Vision']]){
    const details=document.createElement('details'),summary=document.createElement('summary');
    summary.innerHTML=name+'<small>'+owner.toUpperCase()+'</small>';details.append(summary);
    details.open=owner==='m4';$('params').append(details);
    for(const p of h.parameters.filter(p=>p.owner===owner)){
      const row=document.createElement('div'),top=document.createElement('div'),label=document.createElement('label');
      const output=document.createElement('output'),input=document.createElement('input');
      row.className='setting';top.append(label,output);row.append(top,input);details.append(row);
      label.textContent=p.label;label.htmlFor=input.id='param-'+p.name;
      label.title=[p.help?.what,p.help?.up&&'↑ '+p.help.up,p.help?.down&&'↓ '+p.help.down].filter(Boolean).join('\n');
      input.type='range';input.min=p.min;input.max=p.max;input.step=p.step;input.disabled=true;
      const scale=p.display?.scale||1,unit=p.display?.unit||p.unit;
      const digits=Math.max(0,Math.min(3,Math.ceil(-Math.log10(p.step*scale))));
      const field={param:p,row,input,value:h.params[p.name]??p.default,paint(v){
        input.value=v;input.style.setProperty('--fill',(v-p.min)*100/(p.max-p.min)+'%');
        output.textContent=p.name==='ff_enable'?(v?'On':'Off'):(v*scale).toFixed(digits)+(unit?' '+unit:'');
        input.setAttribute('aria-valuetext',output.textContent);
      }};
      fields.set(p.name,field);field.paint(field.value);
      input.oninput=()=>field.paint(+input.value);
      input.onchange=()=>{if(live())command('set',{param:p.name,value:+input.value});else field.paint(field.value);};
    }
    if(owner==='m2'){
      const b=document.createElement('button');b.textContent='Recalibrate camera';b.id='recal';b.disabled=true;
      b.onclick=()=>command('recalibrate');details.append(b);
    }
  }
}
$('restore').onclick=()=>$('confirm').showModal();
$('cancel').onclick=()=>$('confirm').close();
$('apply').onclick=async()=>{
  $('confirm').close();restoring=true;const session=hello;
  const first=['n_min_rpm','n_max_rpm','centre_mm'];
  let failed=0;
  for(const name of new Set([...first,...fields.keys()])){
    if(!live()||session!==hello){failed++;break;}
    const item=fields.get(name);
    if(!item||item.param.name==='obstacle_speed')continue;
    if(!await command('set',{param:name,value:item.param.default}))failed++;
  }
  restoring=false;
  report(failed?'Some defaults were not confirmed':'Defaults restored',!!failed);
};
$('log').onclick=()=>$('activity').showModal();
$('dismiss').onclick=()=>$('activity').close();
$('control').onclick=()=>send({ws:'control',action:isOwner()?'release':'take'});
const runAction=()=>status?.state==='fault'?'reset':status?.state==='idle'?'start':'stop';
$('run').onclick=()=>{if(live())command(runAction());};
for(const button of $('modes').children)button.onclick=()=>command('mode',{mode:button.dataset.mode});

let lastLights;
function leds(s){
  const signature=s?[s.mode,s.game_phase,s.game_zone,s.game_in_zone,s.game_score].join('/'):'offline';
  if(signature===lastLights)return;
  lastLights=signature;
  const game=s?.mode==='game',phase=game?s.game_phase:-1,active=phase===2&&Number.isInteger(s.game_zone);
  $('gameInfo').hidden=!game;
  $('points').hidden=!game;
  $('points').textContent=(s?.game_score??0)+' pts';
  let color=null,caption='Standby';
  if(!s)caption='No signal';
  else if(phase===1){color='#ff922c';caption='Countdown';}
  else if(phase===4){color='#ff5459';caption='Round over';}
  else if(phase===3)caption='Paused';
  else if(active)caption='Zone '+(s.game_zone+1)+(s.game_in_zone?' · Inside':' · Target');
  else if(game)caption=phase===2?'No zone data':'Waiting';
  $('zone').textContent=caption;
  Array.from($('strips').children).forEach((bar,n)=>{
    const lit=active&&(n===s.game_zone||n===s.game_zone+1);
    bar.style.setProperty('--led',lit?(s.game_in_zone?'#518dff':'#30ed7d'):color||'');
  });
}
function show(){
  const up=!!hello,ready=live(),s=fresh('m3')?status:null;
  const flying=['launch','run'].includes(s?.state);
  $('network').classList.toggle('online',up);
  $('network').textContent=up?(hello.replay?'Replay':'Gateway online'):'Reconnecting';
  $('fps').textContent=fresh('m2')&&fps?Math.round(fps)+' fps':'';
  for(const k of ['m2','m3','m4'])$(k).classList.toggle('online',fresh(k));
  $('control').textContent=isOwner()?'Release control':controller?'View only':'Take control';
  $('control').disabled=!up||hello.replay||!!(controller&&!isOwner())||restoring;
  const run=$('run'),a=runAction();
  if(run.dataset.action!==a){
    run.dataset.action=a;run.className=a;run.replaceChildren(icon(a==='reset'?'undo':a),a[0].toUpperCase()+a.slice(1));
  }
  run.disabled=!ready||!s||(!flying&&!['idle','fault'].includes(s.state));
  $('state').textContent=!s?'No signal':s.state==='fault'?'Fault · '+s.fault.replaceAll('_',' '):({idle:'Idle',launch:'Launching',run:'Running'})[s.state]||s.state;
  $('state').classList.toggle('warn',!s||s.state==='fault');
  const selected=s?.mode==='wave'?mode:s?.mode;
  for(const b of $('modes').children){
    b.setAttribute('aria-pressed',b.dataset.mode===selected);
    const lock=flying&&(b.dataset.mode==='game'||selected==='game');
    b.title=lock?'Stop before switching game mode':'';
    b.disabled=!ready||lock||restoring;
  }
  for(const item of fields.values())item.input.disabled=!ready||restoring||item.row.classList.contains('pending')||item.param.name==='obstacle_speed';
  $('restore').disabled=!ready||restoring;
  if($('recal'))$('recal').disabled=!ready||restoring;
  leds(s);
}
function connect(){
  socket=new WebSocket((location.protocol==='https:'?'wss://':'ws://')+location.host+'/ws');
  socket.onmessage=e=>{
    const f=JSON.parse(e.data);
    if(f.ws==='hello'){
      hello=f;controller=f.controller;controls(f);report('Connected to gateway');
    }else if(f.ws==='control'){
      controller=f.controller;report(isOwner()?'You have control':'Viewer mode');
    }else if(f.ws==='data'){
      lastData=performance.now();
      for(const {msg} of f.items){
        if(msg.type==='status'){status=msg;online.m3=lastData;leds(status);}
        if(msg.type==='height'){fps=msg.fps;online.m2=lastData;}
        if(msg.type==='model_height')online.m4=lastData;
      }
      plots.ingest(f.items);feed?.(e.data);
    }else if(f.ws==='event'){
      if(f.msg.type==='marker')plots.mark(f.rx,f.msg.label);
      feed?.(e.data);
    }else if(f.ws==='cmd_state')finish(f);
    else if(f.ws==='error')report(f.reason,true);
  };
  socket.onclose=()=>{
    hello=controller=status=null;online={};plots.clear();
    for(const p of pending.values())p.done(false);
    pending.clear();report('Gateway disconnected',true);show();setTimeout(connect,1000);
  };
}
connect();show();
setInterval(()=>{if(document.hidden)return;show();if(performance.now()-lastData>1500)plots.clear();plots.render();},100);
