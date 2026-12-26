// M5's WebGL host for the unmodified twin.wasm browser artifact.
// The viewer owns the camera. The rig, materials, LEDs and motion come from the twin.
export function scaleBindings(str) {
  const ink=document.getElementById('scale').getContext('2d');
  return {
    scale_tick(cm,y) {
      ink.moveTo(cm%10?48:42,y);ink.lineTo(54,y);
      if(cm%10===0)ink.fillText(cm,36,y);
    },
    scale_ball(x,y,p) {
      ink.stroke();
      ink.fillStyle='#58e4c3';ink.strokeStyle='#58e4c399';
      ink.beginPath();ink.roundRect(10,y-13,78,26,5);ink.fill();
      ink.fillStyle='#09201b';ink.textAlign='center';ink.font='bold 14px Consolas,monospace';
      ink.fillText(str(p),49,y+1);
      ink.setLineDash([3,4]);ink.beginPath();ink.moveTo(89,y);ink.lineTo(x-12,y);
      ink.stroke();ink.setLineDash([]);ink.beginPath();
    }
  };
}

export async function mountViewer(api) {
  const el = id => document.getElementById(id);
  const scene = el('scene'), scale = el('scale'), ink = scale.getContext('2d');
  const gl = scene.getContext('webgl', {antialias:true, alpha:true});
  if (!gl) throw Error('WebGL unavailable');
  const decoder = new TextDecoder(), encoder = new TextEncoder();
  let wasm, programs, buffers, sources, matrix, eye, ball;
  let w, h, drag, previous=0;
  el('full').onclick=()=>api.camera_view(0);
  el('follow').onclick=()=>api.camera_view(1);
  el('home').onclick=()=>api.camera_view(2);
  el('plus').onclick=()=>api.camera_zoom(0,1);
  el('minus').onclick=()=>api.camera_zoom(0,-1);
  scene.onwheel=e=>{e.preventDefault();api.camera_zoom(e.deltaY,0);};
  scene.onpointerdown=e=>{scene.setPointerCapture(e.pointerId);drag=[e.clientX,e.clientY];};
  scene.onlostpointercapture=()=>{drag=null;};
  scene.onpointermove=e=>{
    if(!drag)return;
    api.camera_drag(e.clientX-drag[0],e.clientY-drag[1]);
    drag=[e.clientX,e.clientY];
  };
  const panel=el('twin');
  function expand(on){
    panel.classList.toggle('big',on);
    el('expand').setAttribute('aria-pressed',on);
    el('expand').setAttribute('aria-label',on?'Restore twin':'Expand twin');
  }
  el('expand').onclick=()=>expand(!panel.classList.contains('big'));
  window.addEventListener('keydown',e=>{
    if(e.ctrlKey||e.metaKey||e.altKey||e.repeat||document.querySelector('dialog[open]'))return;
    if(e.key.toLowerCase()==='v')api.camera_view(-1);
    if(e.key==='Escape')expand(false);
  });

  function marks() {
    ink.clearRect(0,0,w,h);
    ink.font=w>600?'14px Consolas,monospace':'12px Consolas,monospace';
    ink.textBaseline='middle';ink.textAlign='right';ink.lineWidth=1;
    ink.fillStyle='#bac4cd';ink.strokeStyle='#ffffff38';ink.beginPath();
    api.camera_scale(w,h,ball[1],ball[3]>0);
    ink.stroke();
  }
  // Vertex ABI of the web twin. Shader sources and both vertex buffers are supplied by wasm.
  const attrs=[['a_place',3,gl.FLOAT,0],['a_normal',3,gl.SHORT,12],
    ['a_paint',4,gl.UNSIGNED_BYTE,20],['a_surface',4,gl.UNSIGNED_BYTE,24],['a_light',4,gl.UNSIGNED_BYTE,28]];
  function bytes(p,n){return new Uint8Array(wasm.memory.buffer,p,n);}
  const env={
    shader(id,stage,p,n){(sources[id]??=['',''])[stage]+=decoder.decode(bytes(p,n));},
    fill(id,p,count){
      gl.bindBuffer(gl.ARRAY_BUFFER,buffers[id]??=gl.createBuffer());
      gl.bufferData(gl.ARRAY_BUFFER,bytes(p,count*32),id===0?gl.STATIC_DRAW:gl.DYNAMIC_DRAW);
    },
    picture(p,size){
      const tex=gl.TEXTURE_2D;
      gl.bindTexture(tex,gl.createTexture());
      gl.texImage2D(tex,0,gl.RGBA,size,size,0,gl.RGBA,gl.UNSIGNED_BYTE,bytes(p,size*size*4));
      gl.texParameteri(tex,gl.TEXTURE_MIN_FILTER,gl.LINEAR);
      for(const wrap of [gl.TEXTURE_WRAP_S,gl.TEXTURE_WRAP_T])gl.texParameteri(tex,wrap,gl.CLAMP_TO_EDGE);
    },
    look(_screen,_eye,p){
      ball=new Float32Array(wasm.memory.buffer,p,4).slice();
      // Use the twin's smoothed camera height in Follow mode.
      const original=new Float32Array(wasm.memory.buffer,_screen,16);
      const focus=new Float32Array(wasm.memory.buffer,_eye,3)[1]+3000*original[7];
      const ptr=api.camera_matrix(w,h,focus);
      matrix=new Float32Array(api.memory.buffer,ptr,16);
      eye=new Float32Array(api.memory.buffer,ptr+64,3);
    },
    draw(id,b,first,end,faces){
      if(end<=first)return;
      const p=programs[id];
      gl.useProgram(p.program);
      gl.uniformMatrix4fv(p.screen,false,matrix);
      gl.uniform3fv(p.eye,eye);gl.uniform4fv(p.ball,ball);
      gl.bindBuffer(gl.ARRAY_BUFFER,buffers[b]);
      attrs.forEach(([,n,type,offset],i)=>gl.vertexAttribPointer(i,n,type,i!==0,32,offset));
      gl.cullFace(faces===1?gl.FRONT:gl.BACK);
      gl.depthMask(!faces);gl.drawArrays(gl.TRIANGLES,first,end-first);gl.depthMask(true);
    },
    text(){return 0;},bar(){} // M5 displays the readings beside the rig.
  };
  const response=await fetch('twin/twin.wasm');
  if(!response.ok)throw Error('Missing twin.wasm');
  wasm=(await WebAssembly.instantiate(await response.arrayBuffer(),{env})).instance.exports;
  function init(){
    sources=[]; buffers=[];
    wasm.twin_start();
    programs=sources.map(pair=>{
      const program=gl.createProgram();
      pair.forEach((source,stage)=>{
        const shader=gl.createShader(stage===0?gl.VERTEX_SHADER:gl.FRAGMENT_SHADER);
        gl.shaderSource(shader,source);gl.compileShader(shader);
        if(!gl.getShaderParameter(shader,gl.COMPILE_STATUS))throw Error(gl.getShaderInfoLog(shader));
        gl.attachShader(program,shader);gl.deleteShader(shader);
      });
      attrs.forEach(([name],i)=>{gl.bindAttribLocation(program,i,name);gl.enableVertexAttribArray(i);});
      gl.linkProgram(program);
      if(!gl.getProgramParameter(program,gl.LINK_STATUS))throw Error(gl.getProgramInfoLog(program));
      const uniform=name=>gl.getUniformLocation(program,name);
      return {program,screen:uniform('to_screen'),eye:uniform('eye'),ball:uniform('ball')};
    });
    [gl.CULL_FACE,gl.DEPTH_TEST,gl.BLEND].forEach(cap=>gl.enable(cap));
    gl.blendFunc(gl.ONE,gl.ONE_MINUS_SRC_ALPHA);
    el('loading').hidden=true;
  }
  scene.onwebglcontextlost=e=>{e.preventDefault();el('loading').hidden=false;};
  scene.onwebglcontextrestored=init;
  init();
  requestAnimationFrame(function draw(now){
    requestAnimationFrame(draw);
    if(gl.isContextLost()||now-previous<15)return;
    previous=now;w=scene.clientWidth;h=scene.clientHeight;
    if(!w||!h)return;
    const ratio=Math.min(2,Math.max(1.35,devicePixelRatio));
    for(const c of [scene,scale]){
      const width=Math.round(w*ratio),height=Math.round(h*ratio);
      if(c.width!==width||c.height!==height){c.width=width;c.height=height;}
    }
    gl.viewport(0,0,scene.width,scene.height);
    gl.clear(gl.COLOR_BUFFER_BIT|gl.DEPTH_BUFFER_BIT);
    wasm.twin_draw(w,h,now);
    ink.setTransform(ratio,0,0,ratio,0,0);marks();
  });
  return raw=>{
    const frame=encoder.encode(raw), ptr=wasm.twin_inbox(frame.length);
    if(!ptr)return;
    bytes(ptr,frame.length).set(frame);
    wasm.twin_frame(frame.length,performance.now());
  };
}
