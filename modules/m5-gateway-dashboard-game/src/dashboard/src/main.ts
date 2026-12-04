// Ultrasonik dashboard: header with state and controls, live parameters taken from
// the contract, live graphs with markers, CSV/PNG export and the slot for M4's twin.
import "./style.css";
import { chartsToPng, createCharts } from "./charts";
import { Connection, defaultUrl, type ConnState } from "./connection";
import { Series } from "./series";
import { attachTip, type Help } from "./tooltip";
import type { CmdState, Hello, Parameter, RigMsg, ServerFrame } from "./types";

const $ = <T extends HTMLElement = HTMLElement>(id: string) => document.getElementById(id) as T;

interface ParamUi {
  p: Parameter;
  input: HTMLInputElement;
  val: HTMLElement;
  badge: HTMLElement;
  confirmed: number | null;
}

const state = {
  conn: "connecting" as ConnState,
  client: null as number | null,
  controller: null as number | null,
  replay: false,
  status: null as RigMsg | null,
  height: null as RigMsg | null,
  health: {} as Record<string, { online: boolean }>,
  lastData: 0,
  req: 1,
  pending: new Map<number, { param?: string; cmd: string }>(),
  windowS: 30,
  mode: "hold",
};

const series = new Series();
const params = new Map<string, ParamUi>();
let modeButtons: Record<string, HTMLButtonElement> = {};
const charts = createCharts($("charts"), series);
const conn = new Connection(defaultUrl(), onFrame, onConn);

// ------------------------------------------------------------------ helpers
const isController = () => state.client !== null && state.controller === state.client;
const canCommand = () => state.conn === "open" && isController() && !state.replay;

function shown(p: Parameter, v: number | null): string {
  if (v === null || v === undefined) return "—";
  const s = p.display?.scale ?? 1;
  const unit = p.display?.unit ?? p.unit;
  const dv = v * s;
  const digits = p.step * s >= 1 ? 0 : Math.min(3, Math.ceil(-Math.log10(p.step * s)));
  return `${dv.toFixed(digits)}${unit ? " " + unit : ""}`;
}

function activity(text: string): void {
  const li = document.createElement("li");
  li.textContent = text;
  const list = $("activity");
  list.prepend(li);
  while (list.children.length > 30) list.lastChild?.remove();
}

function setBadge(ui: ParamUi, kind: string, text?: string): void {
  ui.badge.className = `badge ${kind}`;
  ui.badge.textContent = text ?? kind;
  ui.badge.classList.toggle("hidden", kind === "");
  ui.input.dataset.state = kind;
}

// ------------------------------------------------------------------ info boxes
const MODE_HELP: Record<string, string> = {
  hold: "The ball is held at Centre (M4 sends a smooth step to it).",
  sine: "The ball follows a sine wave around Centre: Upper and Lower amplitude, Frequency.",
  asym: "Asymmetric wave: fast rise, slow fall. Rise-to-fall ratio sets the shape.",
  game: "Obstacle game: the game board's buttons set the target level. Only from IDLE, not while the ball flies.",
};

function paramHelp(p: Parameter): Help {
  const unit = p.display?.unit ?? p.unit;
  const s = p.display?.scale ?? 1;
  const r = `Range ${+(p.min * s).toFixed(3)}–${+(p.max * s).toFixed(3)}${unit ? " " + unit : ""}, ` +
    `default ${+(p.default * s).toFixed(3)}. Owner: ${p.owner.toUpperCase()}; sent when the slider is released.`;
  const h = p.help ?? { what: p.label };
  return { what: `${h.what} ${r}`, up: h.up, down: h.down };
}

const RESET_CAUSES: Record<string, string> = {
  power_up: "the control board has just started",
  no_height: "no new ball height for 200 ms (camera)",
  fan_state_lost: "no message from the blower controller (M1) for 100 ms",
  m1_fault: "the blower controller reported a fault",
  estop: "the emergency stop was pressed",
  launch_failed: "the ball did not lift within 1.5 s",
};

function buttonHelp(id: string): Help {
  const st = state.status;
  const s = (st?.state as string) ?? "unknown";
  const ctrl = isController() ? "" : " You do not hold control now.";
  switch (id) {
    case "b-control":
      return { what: "Only one browser controls the rig; the others watch. Take control to change anything; Release lets another browser take it. Disabled while another browser holds control, and in replay." };
    case "b-start":
      return { what: `Lifts the ball: the control board goes Launch, then Run. Enabled only in IDLE, with control. Now: ${s.toUpperCase()}.${ctrl}` };
    case "b-stop":
      return { what: `Stops the blowers: the ball drops onto the bottom grille and the control board returns to IDLE. Enabled in LAUNCH or RUN. Now: ${s.toUpperCase()}.${ctrl}` };
    case "b-reset": {
      const cause = st?.fault && st.fault !== "none" ? RESET_CAUSES[st.fault as string] ?? String(st.fault) : null;
      const now = s === "fault" ? `Now: FAULT because ${cause ?? "of a safety stop"}. Clear the cause, then press Reset.`
        : `Now: ${s.toUpperCase()}, so Reset is not needed.`;
      return { what: `Leaves FAULT after a safety stop. Enabled only in FAULT, with control. The blower controller is re-armed; then press Start to fly again. It does not change any parameter. ${now}${ctrl}` };
    }
    case "b-defaults": {
      const n = changedFromDefault().length;
      return { what: `Sets every live parameter that differs from its default back to the default from the contract (${n} now). Each change goes to its module and is confirmed and marked on the graphs, like a slider. While the ball flies the controller's settings change too. This is not the Reset button: it does not touch the rig's state or the safety limits.` };
    }
    case "b-recal":
      return { what: "The vision program (M2) finds the tube's calibration marks again, e.g. after the camera was moved. Until then its heights are invalid." };
    case "b-csv":
      return { what: "Saves the graphs' data in the visible window as a CSV file (one row per sample; markers at the end)." };
    case "b-png":
      return { what: "Saves the three graphs as one PNG image, with the time and the error figures." };
    case "window":
      return { what: "Time span shown in the graphs. Mean error and oscillation are computed over this window." };
    case "stats":
      return { what: "Mean error: average distance between target and filtered height in the window. Oscillation: half the peak-to-peak of that error (± value)." };
    default:
      return { what: id };
  }
}

const BUTTON_TITLES: Record<string, string> = {
  "b-control": "Take / release control", "b-start": "Start", "b-stop": "Stop", "b-reset": "Reset",
  "b-recal": "Recalibrate camera", "b-defaults": "Restore defaults", "b-csv": "Export CSV", "b-png": "Export PNG", window: "Window", stats: "Error figures",
};
for (const [id, title] of Object.entries(BUTTON_TITLES)) {
  const el = $(id);
  // a disabled button gets no pointer events, so the info box hangs on a wrapper around it
  const wrap = document.createElement("span");
  wrap.className = "tipwrap";
  el.replaceWith(wrap);
  wrap.appendChild(el);
  attachTip(wrap, title, () => buttonHelp(id));
}

// ------------------------------------------------------------------ building UI
function buildParams(h: Hello): void {
  const groups: Record<string, string> = { m4: "Trajectory (M4)", m3: "Control (M3)", m2: "Vision (M2)" };
  const root = $("groups");
  root.innerHTML = "";
  params.clear();
  for (const owner of ["m4", "m3", "m2"]) {
    const list = h.parameters.filter((p) => p.owner === owner);
    if (!list.length) continue;
    const sec = document.createElement("section");
    sec.innerHTML = `<h2>${groups[owner]}</h2>`;
    for (const p of list) {
      const div = document.createElement("div");
      div.className = "param";
      const id = `param-${p.name}`;
      div.innerHTML = `<div class="row"><label for="${id}">${p.label}<span class="info" aria-hidden="true">i</span><span class="badge hidden"></span></label>
        <span class="val"></span></div>
        <input type="range" id="${id}" name="${p.name}" min="${p.min}" max="${p.max}" step="${p.step}">`;
      const input = div.querySelector("input")!;
      const ui: ParamUi = { p, input, val: div.querySelector(".val")!, badge: div.querySelector(".badge")!,
        confirmed: h.params[p.name] ?? null };
      input.value = String(ui.confirmed ?? p.default);
      ui.val.textContent = shown(p, ui.confirmed);
      input.addEventListener("input", () => (ui.val.textContent = shown(p, Number(input.value))));
      // sent on release only; shown as pending until its ack
      input.addEventListener("change", () => sendSet(ui, Number(input.value)));
      params.set(p.name, ui);
      attachTip(div, p.label, () => paramHelp(p));
      sec.appendChild(div);
    }
    root.appendChild(sec);
  }
  $("limits").innerHTML = h.read_only.map((l) => `<li>${l.name} = ${l.value}</li>`).join("");
  const modes = $("modes");
  modes.innerHTML = "";
  modeButtons = {};
  for (const m of h.modes) {
    const b = document.createElement("button");
    b.type = "button";
    b.textContent = m;
    b.dataset.mode = m;
    attachTip(b, `Mode: ${m}`, { what: MODE_HELP[m] ?? m });
    b.addEventListener("click", () => send("mode", { mode: m }));
    modes.appendChild(b);
    modeButtons[m] = b;
  }
}

// ------------------------------------------------------------------ commands
function send(cmd: string, extra: Record<string, unknown> = {}): number | null {
  if (!canCommand()) return null;
  const req = state.req++;
  state.pending.set(req, { cmd, param: extra.param as string | undefined });
  conn.send({ ws: "cmd", client_req: req, cmd, ...extra });
  return req;
}

// Order that keeps every step consistent for the receiving module: the speed limits before the
// hover speed (M3 refuses a hover speed outside them), the centre before the amplitudes (M4
// refuses a wave that leaves the tube).
const DEFAULTS_FIRST = ["n_min_rpm", "n_max_rpm", "centre_mm"];

function changedFromDefault(): ParamUi[] {
  const list = [...params.values()].filter((u) => u.confirmed === null || Math.abs(u.confirmed - u.p.default) > 1e-9);
  const rank = (u: ParamUi) => (DEFAULTS_FIRST.includes(u.p.name) ? DEFAULTS_FIRST.indexOf(u.p.name) : 99);
  return list.sort((a, b) => rank(a) - rank(b));
}

async function restoreDefaults(): Promise<void> {
  const list = changedFromDefault();
  if (!list.length) {
    activity("all parameters are already at their defaults");
    return;
  }
  const flying = state.status?.state === "run" || state.status?.state === "launch";
  const q = `Set ${list.length} parameter(s) back to their defaults?` +
    (flying ? "\n\nThe ball is flying: the controller's settings change at once." : "");
  if (!window.confirm(q)) return;
  activity(`restoring ${list.length} default(s)`);
  for (const u of list) {
    if (!canCommand()) break;
    u.input.value = String(u.p.default);
    u.val.textContent = shown(u.p, u.p.default);
    sendSet(u, u.p.default);
    await new Promise((r) => setTimeout(r, 60)); // one after another, in the order above
  }
}

function sendSet(ui: ParamUi, value: number): void {
  const v = Math.min(ui.p.max, Math.max(ui.p.min, value)); // out-of-range values cannot be sent
  if (send("set", { param: ui.p.name, value: v }) === null) {
    ui.input.value = String(ui.confirmed ?? ui.p.default);
    ui.val.textContent = shown(ui.p, ui.confirmed);
    return;
  }
  setBadge(ui, "pending");
}

function onCmdState(c: CmdState): void {
  const ui = c.param ? params.get(c.param) : undefined;
  const mine = c.client === undefined || c.client === state.client;
  if (c.state === "pending") {
    if (ui && !mine) setBadge(ui, "pending");
    return;
  }
  state.pending.delete(c.client_req);
  if (c.cmd === "mode" && c.state === "confirmed" && c.mode) state.mode = c.mode;
  const what = c.cmd === "set" ? `${c.param} = ${c.value}` : c.cmd === "mode" ? `mode ${c.mode}` : c.cmd;
  activity(`${what}: ${c.state}${c.reason && c.reason !== "ok" ? " (" + c.reason + ")" : ""}`);
  if (!ui) return;
  if (c.state === "confirmed") {
    ui.confirmed = typeof c.applied === "number" ? c.applied : (c.value ?? null);
    setBadge(ui, "", "");
  } else {
    // refused or unconfirmed: back to the last confirmed value
    if (c.state === "refused" && typeof c.applied === "number") ui.confirmed = c.applied;
    setBadge(ui, c.state, c.state === "refused" ? `refused: ${c.reason}` : "unconfirmed");
  }
  if (document.activeElement !== ui.input || c.state !== "confirmed") {
    ui.input.value = String(ui.confirmed ?? ui.p.default);
  }
  ui.val.textContent = shown(ui.p, ui.confirmed);
}

// ------------------------------------------------------------------ frames
const twinListeners: ((f: ServerFrame) => void)[] = [];

function onFrame(f: ServerFrame): void {
  for (const fn of twinListeners) {
    try {
      fn(f); // the twin only reads data; its errors never reach the dashboard
    } catch (err) {
      console.warn("twin:", err);
    }
  }
  switch (f.ws) {
    case "hello":
      state.client = f.client;
      state.controller = f.controller;
      state.replay = f.replay;
      buildParams(f);
      activity(`connected as client ${f.client} (contract ${f.contract})`);
      break;
    case "control":
      state.controller = f.controller;
      break;
    case "data":
      state.lastData = performance.now();
      for (const it of f.items) {
        if (it.msg.type === "status") state.status = it.msg;
        if (it.msg.type === "height") state.height = it.msg;
      }
      series.addBatch(f.items);
      break;
    case "event": {
      const m = f.msg;
      if (m.type === "marker") {
        series.addMarker(f.rx, String(m.label));
        activity(`marker: ${m.label}`);
      } else if (m.type === "health") {
        state.health = m.modules as Record<string, { online: boolean }>;
      }
      break;
    }
    case "cmd_state":
      onCmdState(f);
      break;
    case "error":
      if (f.reason !== "not_controller") activity(`gateway: ${f.reason}`);
      break;
  }
  renderHeader();
}

function onConn(s: ConnState): void {
  state.conn = s;
  if (s !== "open") {
    state.controller = null;
    state.client = null;
  }
  renderHeader();
}

// ------------------------------------------------------------------ rendering
function pill(id: string, text: string, cls = ""): void {
  const el = $(id);
  el.textContent = text;
  el.className = `pill ${cls}`;
}

function renderHeader(): void {
  const st = state.status;
  const s = (st?.state as string) ?? "—";
  const fault = st?.fault && st.fault !== "none" ? ` (${st.fault})` : "";
  pill("p-state", `${s.toUpperCase()}${fault}`, s === "fault" ? "bad" : s === "run" ? "ok" : s === "launch" ? "warn" : "");
  pill("p-mode", `mode ${(st?.mode as string) ?? "—"}`);
  const fps = state.height?.fps as number | undefined;
  pill("p-fps", fps ? `${fps.toFixed(0)} fps` : "— fps", fps !== undefined && fps < 55 ? "bad" : "");
  pill("p-conn", state.conn === "open" ? "connected" : state.conn === "connecting" ? "connecting…" : "offline",
    state.conn === "open" ? "ok" : "bad");
  const ctrl = isController() ? "you have control" : state.controller ? `client ${state.controller} has control`
    : "nobody has control";
  pill("p-control", ctrl, isController() ? "accent" : "");
  $("p-replay").classList.toggle("hidden", !state.replay);
  $("mods").innerHTML = ["m2", "m3", "m4"].map((m) =>
    `<span class="${state.health[m]?.online ? "on" : "off"}" data-module="${m}"><span class="dot"></span>${m.toUpperCase()}</span>`).join("");

  const live = canCommand();
  const bControl = $<HTMLButtonElement>("b-control");
  bControl.textContent = isController() ? "Release control" : "Take control";
  bControl.disabled = state.conn !== "open" || state.replay || (state.controller !== null && !isController());
  $<HTMLButtonElement>("b-start").disabled = !live || s !== "idle";
  $<HTMLButtonElement>("b-stop").disabled = !live || !(s === "launch" || s === "run");
  $<HTMLButtonElement>("b-reset").disabled = !live || s !== "fault";
  $<HTMLButtonElement>("b-recal").disabled = !live;
  $<HTMLButtonElement>("b-defaults").disabled = !live;
  for (const ui of params.values()) ui.input.disabled = !live;
  const m3mode = st?.mode as string | undefined;
  for (const [m, b] of Object.entries(modeButtons)) {
    b.disabled = !live;
    // M3 reports hold / wave / game; the last confirmed dashboard mode tells sine from asym
    const on = m3mode === "wave" ? state.mode === m && (m === "sine" || m === "asym") : m3mode === m;
    b.classList.toggle("on", on);
  }

  const banner = $("banner");
  let msg = "";
  if (state.conn !== "open") msg = "No data — gateway not reachable, reconnecting…";
  else if (state.replay) msg = "";
  else if (state.lastData && performance.now() - state.lastData > 1500) msg = "No data from the rig.";
  banner.textContent = msg;
  banner.classList.toggle("hidden", !msg);
  $("stuck").classList.toggle("hidden", !(st?.ball_stuck === true));
}

function renderCharts(): void {
  const [from, to] = charts.redraw(state.windowS);
  const s = series.stats(from, to);
  $("stats").textContent = s.mean === null ? "mean error — · oscillation —"
    : `mean error ${(s.mean / 10).toFixed(1)} cm · oscillation ±${(s.osc! / 10).toFixed(1)} cm`;
}

// ------------------------------------------------------------------ export
function stamp(): string {
  const d = new Date();
  const p = (n: number) => String(n).padStart(2, "0");
  return `${d.getFullYear()}-${p(d.getMonth() + 1)}-${p(d.getDate())}_${p(d.getHours())}-${p(d.getMinutes())}-${p(d.getSeconds())}`;
}

function download(blob: Blob, name: string): void {
  const a = document.createElement("a");
  a.href = URL.createObjectURL(blob);
  a.download = name;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 5000);
}

function visibleRange(): [number, number] {
  const n = series.x.length;
  const to = n ? series.x[n - 1] : 0;
  return [to - state.windowS, to];
}

$("b-csv").addEventListener("click", () => {
  const [from, to] = visibleRange();
  download(new Blob([series.toCsv(from, to)], { type: "text/csv" }), `ultrasonik_${stamp()}.csv`);
});
$("b-png").addEventListener("click", async () => {
  const blob = await chartsToPng(charts.plots, `Ultrasonik ${stamp()} — ${$("stats").textContent}`);
  if (blob) download(blob, `ultrasonik_${stamp()}.png`);
});

// ------------------------------------------------------------------ wiring
$("b-control").addEventListener("click", () =>
  conn.send({ ws: "control", action: isController() ? "release" : "take" }));
$("b-start").addEventListener("click", () => send("start"));
$("b-stop").addEventListener("click", () => send("stop"));
$("b-reset").addEventListener("click", () => send("reset"));
$("b-recal").addEventListener("click", () => send("recalibrate"));
$("b-defaults").addEventListener("click", () => void restoreDefaults());
$<HTMLSelectElement>("window").addEventListener("change", (e) => {
  state.windowS = Number((e.target as HTMLSelectElement).value);
});
window.addEventListener("resize", () => charts.resize());

let lastDraw = 0;
function frame(t: number): void {
  if (t - lastDraw > 33) {
    lastDraw = t;
    renderCharts();
  }
  requestAnimationFrame(frame);
}
requestAnimationFrame(frame);
setInterval(renderHeader, 500);

// M4's twin mounts into its own box; any error there stays there (error boundary).
async function loadTwin(): Promise<void> {
  const root = $("twin-root");
  try {
    const url = new URL("twin/twin.js", location.href).href;
    const head = await fetch(url, { method: "HEAD" });
    if (!head.ok) return;
    const mod = await import(/* @vite-ignore */ url);
    root.textContent = "";
    mod.mount?.(root, { subscribe: (fn: (f: ServerFrame) => void) => twinListeners.push(fn) });
  } catch (err) {
    root.textContent = `3D twin unavailable: ${(err as Error).message}`;
  }
}
loadTwin();

conn.start();

// for automated browser tests (read-only view of the state)
(window as unknown as { __ultrasonik: unknown }).__ultrasonik = {
  state, series, params: () => Object.fromEntries([...params].map(([k, u]) =>
    [k, { confirmed: u.confirmed, input: Number(u.input.value), badge: u.input.dataset.state ?? "" }])),
  sendSet: (name: string, v: number) => { const u = params.get(name); if (u) sendSet(u, v); },
};
