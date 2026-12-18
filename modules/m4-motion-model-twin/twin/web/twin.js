// Puts the digital twin (twin.wasm, written in C++) into a box of a page:
//
//   const { mount } = await import("./twin/twin.js");
//   mount(element, { subscribe: (listener) => ... });   // listener gets every WebSocket frame, parsed
//
// This script only does what C++ cannot reach in a browser: messages in, triangles and texts out.
const VERTEX = `attribute vec4 at; attribute vec4 paint; varying vec4 colour;
void main() { gl_Position = at; colour = paint; }`;
const FRAGMENT = `precision mediump float; varying vec4 colour;
void main() { gl_FragColor = vec4(colour.rgb * colour.a, colour.a); }`;

export async function mount(element, { subscribe }) {
  // The two layers lie over the element, so it must be what they are placed in.
  if (getComputedStyle(element).position === "static") element.style.position = "relative";
  const layer = () => {
    const canvas = document.createElement("canvas");
    canvas.style.cssText = "position:absolute; inset:0; width:100%; height:100%; touch-action:none";
    element.append(canvas);
    return canvas;
  };
  const scene = layer(), words = layer();
  scene.style.background = "#12161c";
  const gl = scene.getContext("webgl", { antialias: true });
  const ink = words.getContext("2d");
  if (!gl) throw new Error("this browser has no WebGL");

  const program = gl.createProgram();
  for (const [kind, source] of [[gl.VERTEX_SHADER, VERTEX], [gl.FRAGMENT_SHADER, FRAGMENT]]) {
    const shader = gl.createShader(kind);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    gl.attachShader(program, shader);
  }
  gl.linkProgram(program);
  gl.useProgram(program);
  gl.bindBuffer(gl.ARRAY_BUFFER, gl.createBuffer());
  const at = gl.getAttribLocation(program, "at");
  const paint = gl.getAttribLocation(program, "paint");
  gl.enableVertexAttribArray(at);
  gl.enableVertexAttribArray(paint);
  gl.vertexAttribPointer(at, 4, gl.FLOAT, false, 20, 0);
  gl.vertexAttribPointer(paint, 4, gl.UNSIGNED_BYTE, true, 20, 16);
  gl.enable(gl.DEPTH_TEST);
  gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);

  let memory, scale = 1;
  const decoder = new TextDecoder(), encoder = new TextEncoder();
  const env = {
    triangles(first, count, solid, x, y, w, h) {
      gl.viewport(x * scale, y * scale, w * scale, h * scale);
      gl.bufferData(gl.ARRAY_BUFFER, new Uint8Array(memory.buffer, first, count * 20), gl.DYNAMIC_DRAW);
      gl.disable(gl.BLEND);
      gl.depthMask(true);
      gl.drawArrays(gl.TRIANGLES, 0, solid);
      gl.enable(gl.BLEND);
      gl.depthMask(false);
      gl.drawArrays(gl.TRIANGLES, solid, count - solid);
      gl.depthMask(true);
    },
    text(text, length, x, y, size, rgb, bold) {
      ink.font = `${bold ? 600 : 400} ${size}px system-ui, sans-serif`;
      ink.fillStyle = "#" + rgb.toString(16).padStart(6, "0");
      ink.fillText(decoder.decode(new Uint8Array(memory.buffer, text, length)), x, y);
    },
  };
  const bytes = await (await fetch(new URL("twin.wasm", import.meta.url))).arrayBuffer();
  const twin = (await WebAssembly.instantiate(bytes, { env })).instance.exports;
  memory = twin.memory;

  subscribe((frame) => {
    if (frame.ws !== "data" && frame.ws !== "event") return;
    const text = encoder.encode(JSON.stringify(frame));
    const inbox = twin.twin_inbox(text.length);
    if (!inbox) return;
    new Uint8Array(memory.buffer, inbox, text.length).set(text);
    twin.twin_frame(text.length, performance.now());
  });
  words.addEventListener("pointerdown", (e) => words.setPointerCapture(e.pointerId));
  words.addEventListener("pointermove", (e) => {
    if (e.buttons & 1) twin.twin_turn(e.movementX, e.movementY);
  });

  requestAnimationFrame(function draw() {
    if (!element.isConnected) return;
    requestAnimationFrame(draw);
    const w = element.clientWidth, h = element.clientHeight;
    if (w < 1 || h < 1) return;
    scale = window.devicePixelRatio || 1;
    const width = Math.round(w * scale), height = Math.round(h * scale);
    for (const canvas of [scene, words]) {
      if (canvas.width === width && canvas.height === height) continue;
      canvas.width = width;
      canvas.height = height;
    }
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
    ink.setTransform(scale, 0, 0, scale, 0, 0);
    ink.clearRect(0, 0, w, h);
    twin.twin_draw(w, h, performance.now());
  });
}
