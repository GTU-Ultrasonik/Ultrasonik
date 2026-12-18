// Puts the digital twin (twin.wasm, written in C++) into a box of a page:
//
//   const { mount } = await import("./twin/twin.js");
//   mount(element, { subscribe: (listener) => ... });   // listener gets every WebSocket frame, parsed
//
// This script only does what C++ cannot reach in a browser: messages in, triangles and texts out.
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
  scene.style.background = "radial-gradient(circle at 40% 50%, #26344a, #0f151f 75%)";
  const gl = scene.getContext("webgl", { antialias: true });
  const ink = words.getContext("2d");
  if (!gl) throw new Error("this browser has no WebGL");

  // One corner of a triangle, as in shapes.hpp.
  const VERTEX_BYTES = 32;
  const FIELDS = [["a_place", 3, gl.FLOAT, 0], ["a_normal", 3, gl.FLOAT, 12],
    ["a_paint", 4, gl.UNSIGNED_BYTE, 24], ["a_surface", 4, gl.UNSIGNED_BYTE, 28]];
  const program = gl.createProgram(), sources = ["", ""], buffers = [];
  let memory, scale = 1;
  const decoder = new TextDecoder(), encoder = new TextEncoder();
  const string = (first, length) => decoder.decode(new Uint8Array(memory.buffer, first, length));
  const env = {
    shader(fragment, text, length) {
      sources[fragment] += string(text, length);
    },
    fill(buffer, vertices, count) {
      buffers[buffer] ??= gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, buffers[buffer]);
      const bytes = new Uint8Array(memory.buffer, vertices, count * VERTEX_BYTES);
      gl.bufferData(gl.ARRAY_BUFFER, bytes, buffer ? gl.DYNAMIC_DRAW : gl.STATIC_DRAW);
    },
    look(x, y, w, h, toScreen, eye) {
      gl.viewport(x * scale, y * scale, w * scale, h * scale);
      const numbers = (first, count) => new Float32Array(memory.buffer, first, count);
      gl.uniformMatrix4fv(gl.getUniformLocation(program, "to_screen"), false, numbers(toScreen, 16));
      gl.uniform3fv(gl.getUniformLocation(program, "eye"), numbers(eye, 3));
    },
    draw(buffer, first, end, faces) {  // faces: 0 solid; seen through: 1 the far ones, 2 the near ones
      if (first === end) return;
      gl.bindBuffer(gl.ARRAY_BUFFER, buffers[buffer]);
      for (const [name, size, type, offset] of FIELDS) {
        const place = gl.getAttribLocation(program, name);
        gl.enableVertexAttribArray(place);
        gl.vertexAttribPointer(place, size, type, type === gl.UNSIGNED_BYTE, VERTEX_BYTES, offset);
      }
      gl.cullFace(faces === 1 ? gl.FRONT : gl.BACK);
      gl.depthMask(faces === 0);
      gl.drawArrays(gl.TRIANGLES, first, end - first);
      gl.depthMask(true);
    },
    text(text, length, x, y, size, rgb, bold) {
      ink.font = `${bold ? 600 : 400} ${size}px system-ui, sans-serif`;
      ink.fillStyle = "#" + rgb.toString(16).padStart(6, "0");
      ink.fillText(string(text, length), x, y);
    },
  };
  const bytes = await (await fetch(new URL("twin.wasm", import.meta.url))).arrayBuffer();
  const twin = (await WebAssembly.instantiate(bytes, { env })).instance.exports;
  memory = twin.memory;
  twin.twin_start();
  sources.forEach((source, fragment) => {
    const shader = gl.createShader(fragment ? gl.FRAGMENT_SHADER : gl.VERTEX_SHADER);
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    gl.attachShader(program, shader);
  });
  gl.linkProgram(program);
  if (!gl.getProgramParameter(program, gl.LINK_STATUS)) throw new Error("the 3D shaders do not work here");
  gl.useProgram(program);
  gl.enable(gl.DEPTH_TEST);
  gl.enable(gl.CULL_FACE);
  gl.enable(gl.BLEND);
  gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);  // the colours are multiplied by their cover already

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
