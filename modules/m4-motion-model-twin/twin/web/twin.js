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
  element.style.background = "#1c1c1c";
  const note = document.createElement("span");  // says why the box is empty, when it is
  note.style.cssText = "position:absolute; left:20px; top:20px; font:14px sans-serif; color:#9c9b98";
  element.append(note);
  // The page does not look at errors of mount(), so what can fail while the browser or the gateway
  // is busy is tried here until it works.
  const untilItWorks = async (attempt) => {
    for (;;) {
      try {
        const result = await attempt();
        note.textContent = "";
        return result;
      } catch (error) {
        note.textContent = `The 3D twin did not start (${error.message}). Trying again...`;
        await new Promise((resolve) => setTimeout(resolve, 1000));
      }
    }
  };
  const gl = await untilItWorks(() => {
    const context = scene.getContext("webgl", { antialias: false });
    if (!context) throw new Error("the browser gives no WebGL");
    return context;
  });
  const ink = words.getContext("2d");
  let twin;
  scene.addEventListener("webglcontextlost", (e) => {
    e.preventDefault();  // asks for a new one
    scene.style.visibility = "hidden";
  });
  scene.addEventListener("webglcontextrestored", () => {
    scene.style.visibility = "visible";
    if (twin) fillCard();
  });

  // One corner of a triangle, as in shapes.hpp.
  const VERTEX_BYTES = 32;
  const FIELDS = [["a_place", 3, gl.FLOAT, 0], ["a_normal", 3, gl.SHORT, 12],
    ["a_paint", 4, gl.UNSIGNED_BYTE, 20], ["a_surface", 4, gl.UNSIGNED_BYTE, 24],
    ["a_light", 4, gl.UNSIGNED_BYTE, 28]];
  const programs = [], buffers = [];
  let memory, scale = 1, view;
  const decoder = new TextDecoder(), encoder = new TextEncoder();
  const colour = (rgb) => "#" + rgb.toString(16).padStart(6, "0");
  const string = (first, length) => decoder.decode(new Uint8Array(memory.buffer, first, length));
  const numbers = (first, count) => new Float32Array(memory.buffer, first, count);
  const env = {
    shader(program, fragment, text, length) {
      programs[program] ??= { sources: ["", ""] };
      programs[program].sources[fragment] += string(text, length);
    },
    fill(buffer, vertices, count) {
      buffers[buffer] ??= gl.createBuffer();
      gl.bindBuffer(gl.ARRAY_BUFFER, buffers[buffer]);
      const bytes = new Uint8Array(memory.buffer, vertices, count * VERTEX_BYTES);
      gl.bufferData(gl.ARRAY_BUFFER, bytes, buffer ? gl.DYNAMIC_DRAW : gl.STATIC_DRAW);
    },
    picture(rgba, size) {
      gl.bindTexture(gl.TEXTURE_2D, gl.createTexture());
      const bytes = new Uint8Array(memory.buffer, rgba, size * size * 4);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, size, size, 0, gl.RGBA, gl.UNSIGNED_BYTE, bytes);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    },
    look(toScreen, eye, ball) {
      view = { toScreen: numbers(toScreen, 16).slice(), eye: numbers(eye, 3).slice(),
        ball: numbers(ball, 4).slice() };
    },
    draw(number, buffer, first, end, faces) {  // faces: 0 solid; seen through: 1 the far ones, 2 the near ones
      if (first === end || gl.isContextLost()) return;
      const { program } = programs[number];
      gl.useProgram(program);
      gl.uniformMatrix4fv(gl.getUniformLocation(program, "to_screen"), false, view.toScreen);
      gl.uniform3fv(gl.getUniformLocation(program, "eye"), view.eye);
      gl.uniform4fv(gl.getUniformLocation(program, "ball"), view.ball);
      gl.bindBuffer(gl.ARRAY_BUFFER, buffers[buffer]);
      FIELDS.forEach(([, size, type, offset], place) => {
        gl.enableVertexAttribArray(place);
        gl.vertexAttribPointer(place, size, type, type !== gl.FLOAT, VERTEX_BYTES, offset);
      });
      gl.cullFace(faces === 1 ? gl.FRONT : gl.BACK);
      gl.depthMask(faces === 0);
      gl.drawArrays(gl.TRIANGLES, first, end - first);
      gl.depthMask(true);
    },
    text(text, length, x, y, size, rgb) {
      const words = string(text, length);
      ink.font = `${size > 30 ? 700 : 400} ${size}px "TeX Gyre Heros", Helvetica, Arial, sans-serif`;
      ink.fillStyle = colour(rgb);
      ink.fillText(words, x, y);
      return x + ink.measureText(words).width;
    },
    bar(x, y, w, h, rgb) {
      ink.fillStyle = colour(rgb);
      ink.fillRect(x, y, w, h);
    },
  };
  for (const [name, weight] of [["regular", 400], ["bold", 700]]) {
    const file = new URL(`texgyreheros-${name}.otf`, import.meta.url);
    const font = new FontFace("TeX Gyre Heros", `url(${file})`, { weight });
    document.fonts.add(font);
    font.load().catch(() => {});  // without it the page's own sans-serif is used
  }
  twin = await untilItWorks(async () => {
    const answer = await fetch(new URL("twin.wasm", import.meta.url),
      { signal: AbortSignal.timeout(10000) });
    if (!answer.ok) throw new Error(`twin.wasm: ${answer.status}`);
    return (await WebAssembly.instantiate(await answer.arrayBuffer(), { env })).instance.exports;
  });
  memory = twin.memory;

  // Gives the graphics card everything that stays. When the card's driver restarts, the browser
  // takes the 3D context away and gives it back empty; then this runs again.
  const fillCard = () => {
    programs.length = buffers.length = 0;
    twin.twin_start();
    for (const entry of programs) {
      const program = entry.program = gl.createProgram();
      entry.sources.forEach((source, fragment) => {
        const shader = gl.createShader(fragment ? gl.FRAGMENT_SHADER : gl.VERTEX_SHADER);
        gl.shaderSource(shader, source);
        gl.compileShader(shader);
        gl.attachShader(program, shader);
      });
      FIELDS.forEach(([name], place) => gl.bindAttribLocation(program, place, name));
      gl.linkProgram(program);
      if (!gl.getProgramParameter(program, gl.LINK_STATUS) && !gl.isContextLost())
        note.textContent = `The 3D twin cannot be drawn here: ${gl.getProgramInfoLog(program)}`;
    }
    gl.enable(gl.DEPTH_TEST);
    gl.enable(gl.CULL_FACE);
    gl.enable(gl.BLEND);
    gl.blendFunc(gl.ONE, gl.ONE_MINUS_SRC_ALPHA);  // the colours are multiplied by their cover already
  };
  fillCard();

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
    for (const [canvas, finer] of [[scene, 2], [words, 1]]) {  // twice as fine: smooth edges
      const width = Math.round(w * scale * finer), height = Math.round(h * scale * finer);
      if (canvas.width === width && canvas.height === height) continue;
      canvas.width = width;
      canvas.height = height;
    }
    gl.viewport(0, 0, scene.width, scene.height);
    gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
    ink.setTransform(scale, 0, 0, scale, 0, 0);
    ink.clearRect(0, 0, w, h);
    twin.twin_draw(w, h, performance.now());
  });
}
