// Run the actual Studio WebAssembly module with a recording browser host.
// No browser, npm packages or network connections required.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const web = process.argv[2];
const wasm = new WebAssembly.Module(fs.readFileSync(path.join(web, 'studio.wasm')));
const html = fs.readFileSync(path.join(web, 'index.html'), 'utf8');
const sent = [], led = [], downloads = [], labels = [], curves = new Set();
const text = {}, disabled = {}, pressed = {};
let ball, slider;
function str(p) {
  const b = Buffer.from(api.memory.buffer, p);
  return b.toString('utf8', 0, b.indexOf(0));
}
function id(p) {
  const name = str(p);
  assert.ok(html.includes('id="' + name + '"'), 'Missing Studio element ' + name);
  return name;
}
const env = {
  js_ws_send(p,n) { sent.push(JSON.parse(Buffer.from(api.memory.buffer,p,n).toString())); },
  js_stamp() { return 0; },
  js_download(p,n,data,size) { downloads.push(Buffer.from(new Uint8Array(api.memory.buffer,data,size))); },
  js_cos: Math.cos, js_sin: Math.sin, js_exp: Math.exp,
  ui_text(p,v) { text[id(p)] = str(v); },
  ui_disabled(p,v) { disabled[id(p)] = v; },
  ui_pressed(p,v) { pressed[id(p)] = v; },
  ui_title: id, ui_clear: id, ui_class: id, ui_hidden: id, ui_line: id, ui_dialog: id,
  ui_slider(i,owner,name) { assert.equal(str(name),'centre_mm'); },
  ui_value(i,v,fill,label,badge) { slider = [v,str(label),str(badge)]; },
  ui_led(i,v) { led[i] = str(v); },
  plot_begin(p) { id(p); return (400<<16)|160; },
  plot_hover() { return -1; },
  plot_line() {}, plot_point() {}, scale_tick() {},
  plot_text(x,y,t) { labels.push(str(t)); },
  plot_path(p,n,color) { curves.add(str(color)); },
  scale_ball(x,y,p) { ball = str(p); }
};
const api = new WebAssembly.Instance(wasm, {env}).exports;
function input(s) {
  const b = Buffer.from(s + '\0');
  b.copy(Buffer.from(api.memory.buffer,api.dash_wasm_inbuf(b.length),b.length));
  return b.length - 1;
}
function send(f) { api.dash_wasm_message(input(JSON.stringify(f)),100); }
function act(s) {
  input(s);
  api.studio_action(110);
  api.studio_frame(111);
}
const hello = {
  ws:'hello', client:1, controller:1, simulation:true, modes:['hold','sine','asym','game'],
  params:{centre_mm:500}, parameters:[{name:'centre_mm',label:'Centre',owner:'m4',
    min:100,max:900,step:5,display:{scale:0.1,unit:'cm'},default:500}]
};
const status = {type:'status',state:'idle',mode:'hold',target_mm:500,rpm:2200,n_wanted_rpm:2300};
function data(s,rx) {
  const height = {type:'height',filt_valid:true,raw_valid:true,raw_mm:482,filt_mm:480};
  const model = {type:'model_height',valid:true,h_mm:491};
  send({ws:'data',items:[s,height,model].map(msg=>({rx,msg}))});
}
function start(replay) {
  api.studio_init();
  api.dash_wasm_conn(1,10);
  send({...hello,replay});
  data(status,45);
  api.studio_frame(110);
}
start(false);
assert.equal(text.height,'48.0');
assert.equal(text.error,'2.0');
assert.equal(disabled.run,0);
assert.equal(pressed['win-10'],1);
api.studio_slider(0,505,0,110);
assert.equal(sent.length,0);
api.studio_slider(0,505,1,110);
assert.equal(slider[2],'pending');
assert.equal(sent[0].value,505);
send({...sent[0],ws:'cmd_state',state:'refused',reason:'infeasible'});
api.studio_frame(110);
assert.deepEqual(slider,[500,'50.0 cm','refused']);
send({ws:'event',rx:45,msg:{type:'marker',label:'near target'}});
data({...status,mode:'game',state:'run',game_phase:2,game_score:2,game_zone:3,game_in_zone:true},80);
act('details');
assert.ok(labels.includes('near target'));
assert.equal(curves.size,6); // target and requested rpm share a color
assert.ok(text.mean.includes('Oscillation'));
assert.deepEqual(led.slice(1),['','','','#518dff','#518dff','','']);
assert.equal(text.points,'2 pts');
act('b-csv');
act('b-png');
assert.ok(downloads[0].toString().includes('near target'));
assert.equal(downloads[1].toString('hex',0,4),'89504e47');
api.camera_matrix(500,600,500);
api.camera_scale(500,600,480,1);
assert.equal(ball,'48.0 cm');
api.camera_view(1);
assert.equal(pressed.follow,1);
api.camera_view(-1);
assert.equal(pressed.full,1);
api.studio_frame(1900);
assert.equal(disabled.run,1);
assert.equal(text.zone,'No signal');
start(true);
act('b-start');
act('b-control');
assert.equal(sent.length,1);
assert.equal(disabled.run,1);
