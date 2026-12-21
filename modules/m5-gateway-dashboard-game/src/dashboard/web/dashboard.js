// Browser glue for the dashboard, which is written in C (dashboard.wasm). This script only
// does what C cannot reach in a browser: the WebSocket, input events, putting the C-drawn
// pixels on the canvas, file downloads, and placing M4's twin page in its box.
"use strict";
(async () => {
  const canvas = document.getElementById("ui");
  const ctx = canvas.getContext("2d");
  const enc = new TextEncoder(), dec = new TextDecoder();
  let mem, ex, ws = null, image = null;
  const str = (p, n) => dec.decode(new Uint8Array(mem.buffer, p, n));
  const env = {
    js_ws_send: (p, n) => { if (ws && ws.readyState === 1) ws.send(str(p, n)); },
    js_download: (np, nl, dp, dl, mp, ml) => {
      const blob = new Blob([new Uint8Array(mem.buffer, dp, dl).slice()], { type: str(mp, ml) });
      const a = document.createElement("a");
      a.href = URL.createObjectURL(blob);
      a.download = str(np, nl);
      a.click();
      setTimeout(() => URL.revokeObjectURL(a.href), 5000);
    },
    js_stamp: (p, cap) => {
      const d = new Date(), z = (n) => String(n).padStart(2, "0");
      const s = `${d.getFullYear()}-${z(d.getMonth() + 1)}-${z(d.getDate())}_${z(d.getHours())}-${z(d.getMinutes())}-${z(d.getSeconds())}`;
      return enc.encodeInto(s, new Uint8Array(mem.buffer, p, cap)).written;
    },
  };
  const bytes = await (await fetch("dashboard.wasm")).arrayBuffer();
  ({ instance: { exports: ex } } = await WebAssembly.instantiate(bytes, { env }));
  mem = ex.memory;
  ex.dash_wasm_init();

  // WebSocket to the gateway, reconnecting every second
  const twinListeners = [];
  function connect() {
    ex.dash_wasm_conn(0, performance.now());
    ws = new WebSocket(`${location.protocol === "https:" ? "wss" : "ws"}://${location.host}/ws`);
    ws.onopen = () => ex.dash_wasm_conn(1, performance.now());
    ws.onmessage = (e) => {
      const b = enc.encode(e.data), p = ex.dash_wasm_inbuf(b.length);
      if (p) { new Uint8Array(mem.buffer, p, b.length).set(b); ex.dash_wasm_message(b.length, performance.now()); }
      if (twinListeners.length) { const f = JSON.parse(e.data); for (const fn of twinListeners) { try { fn(f); } catch (err) { console.warn("twin:", err); } } }
    };
    ws.onclose = () => { ex.dash_wasm_conn(2, performance.now()); setTimeout(connect, 1000); };
  }
  connect();

  // input
  let buttons = 0;
  const pos = (e) => { const r = canvas.getBoundingClientRect(); return [Math.round(e.clientX - r.left), Math.round(e.clientY - r.top)]; };
  canvas.addEventListener("mousemove", (e) => ex.dash_wasm_mouse(...pos(e), buttons, performance.now()));
  canvas.addEventListener("mousedown", (e) => { if (e.button === 0) buttons = 1; ex.dash_wasm_mouse(...pos(e), buttons, performance.now()); });
  window.addEventListener("mouseup", (e) => { if (e.button === 0) buttons = 0; ex.dash_wasm_mouse(...pos(e), buttons, performance.now()); });
  canvas.addEventListener("mouseleave", () => ex.dash_wasm_mouse(-1, -1, buttons, performance.now()));
  canvas.addEventListener("wheel", (e) => { e.preventDefault(); ex.dash_wasm_wheel(...pos(e), e.deltaY); }, { passive: false });
  window.addEventListener("keydown", (e) => ex.dash_wasm_key(e.keyCode));

  // frames: C draws only when something changed; the pixels are shown as they are
  function frame() {
    const w = canvas.clientWidth, h = canvas.clientHeight;
    if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; image = null; }
    const p = ex.dash_wasm_frame(w, h, performance.now());
    if (p) {
      if (!image || image.data.buffer !== mem.buffer || image.ptr !== p) {
        image = new ImageData(new Uint8ClampedArray(mem.buffer, p, w * h * 4), w, h);
        image.ptr = p;
      }
      ctx.putImageData(image, 0, 0);
      const t = document.getElementById("twin");
      Object.assign(t.style, { left: ex.dash_wasm_twin(0) + "px", top: ex.dash_wasm_twin(1) + "px",
        width: ex.dash_wasm_twin(2) + "px", height: ex.dash_wasm_twin(3) + "px" });
    }
    requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);

  // M4's twin mounts into its own box; any error there stays there. M4 builds it as
  // twin/twin.js (cmake --build build --target twin) exporting mountTwin(el) -> { push(msg) },
  // where msg is one rig message with its gateway receive time: { type, ..., rx }.
  try {
    const url = new URL("twin/twin.js", location.href).href;
    if ((await fetch(url, { method: "HEAD" })).ok) {
      const mod = await import(url);
      const box = document.getElementById("twin");
      if (mod.mountTwin) {
        const twin = mod.mountTwin(box, {});
        twinListeners.push((f) => {
          if (f.ws === "data" && Array.isArray(f.items)) for (const it of f.items) pushTwin(twin, it.msg, it.rx);
          else if (f.ws === "event" && f.msg) pushTwin(twin, f.msg, f.rx);
        });
        twin.setLink?.("open");
      } else {
        mod.mount?.(box, { subscribe: (fn) => twinListeners.push(fn) });
      }
    }
  } catch (err) { console.warn("twin unavailable:", err); }

  // The twin (M4) reads its own field names; this turns the contract's messages into them.
  // Contract names: shared/contract/protocol.md section 3. Twin names: M4's twin/src/wire.ts.
  function pushTwin(twin, m, rx) {
    const PHASES = ["waiting", "countdown", "playing", "paused", "over"];
    const FAULTS = ["none", "power_up", "no_height", "fan_state_lost", "m1_fault", "estop", "launch_failed"];
    let t = null;
    if (m.type === "height") {
      t = { type: "height", rx, filtered: m.filt_mm, valid: m.filt_valid === true, raw: m.raw_mm, raw_valid: m.raw_valid === true };
    } else if (m.type === "status") {
      const fi = FAULTS.indexOf(m.fault);
      t = { type: "status", rx, state: m.state, mode: m.mode, target: m.target_valid === false ? null : m.target_mm,
        height: m.h_used_mm, bottom_rpm: m.rpm, bottom_power: m.bottom_power_pm, top_power: m.top_power_pm,
        game_phase: typeof m.game_phase === "number" ? PHASES[m.game_phase] : m.game_phase, game_score: m.game_score,
        game_zone: m.game_zone, game_in_zone: m.game_in_zone, fault: fi > 0 ? fi : 0 };
    } else if (m.type === "model_height") {
      t = { type: "model_height", rx, height: m.valid === false ? null : m.h_mm };
    } else if (m.type === "marker") {
      t = { type: "command", rx, req: m.request_id, param: m.param || m.label, value: m.value };
    } else if (m.type === "ack") {
      t = { type: "ack", rx, req: m.request_id, result: m.ok ? "ok" : "refused", applied: m.applied, reason: m.reason };
    }
    if (t) twin.push(t);
  }
})();
