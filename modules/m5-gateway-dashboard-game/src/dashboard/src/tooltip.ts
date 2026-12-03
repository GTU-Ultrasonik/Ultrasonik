// Info box that opens when the pointer rests on an element (or it gets keyboard focus).
// One shared box, placed next to the element, kept inside the window.

export interface Help {
  what: string;
  up?: string;
  down?: string;
}

const DELAY_MS = 400;
let box: HTMLDivElement | null = null;
let timer: number | undefined;
let owner: HTMLElement | null = null;

function ensureBox(): HTMLDivElement {
  if (!box) {
    box = document.createElement("div");
    box.className = "tip hidden";
    box.id = "tip";
    box.setAttribute("role", "tooltip");
    document.body.appendChild(box);
  }
  return box;
}

function esc(s: string): string {
  return s.replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]!);
}

function render(title: string, h: Help): string {
  let html = `<div class="tip-title">${esc(title)}</div><p>${esc(h.what)}</p>`;
  if (h.up) html += `<p><span class="tip-k">▲ Higher:</span> ${esc(h.up)}</p>`;
  if (h.down) html += `<p><span class="tip-k">▼ Lower:</span> ${esc(h.down)}</p>`;
  return html;
}

function show(el: HTMLElement, html: string): void {
  const b = ensureBox();
  b.innerHTML = html;
  b.classList.remove("hidden");
  const r = el.getBoundingClientRect();
  const w = b.offsetWidth;
  const h = b.offsetHeight;
  let left = r.right + 10;
  if (left + w > window.innerWidth - 8) left = Math.max(8, r.left - w - 10); // no room on the right
  if (left < 8) left = Math.min(window.innerWidth - w - 8, Math.max(8, r.left));
  let top = r.top;
  if (left === Math.max(8, r.left)) top = r.bottom + 6; // placed below on narrow screens
  top = Math.min(Math.max(8, top), window.innerHeight - h - 8);
  b.style.left = `${left + window.scrollX}px`;
  b.style.top = `${top + window.scrollY}px`;
  owner = el;
  el.setAttribute("aria-describedby", "tip");
}

export function hideTip(): void {
  window.clearTimeout(timer);
  box?.classList.add("hidden");
  owner?.removeAttribute("aria-describedby");
  owner = null;
}

/** Attaches an info box to an element; the content is built when it opens. */
export function attachTip(el: HTMLElement, title: string, help: Help | (() => Help)): void {
  const open = (delay: number) => {
    window.clearTimeout(timer);
    timer = window.setTimeout(() => show(el, render(title, typeof help === "function" ? help() : help)), delay);
  };
  el.addEventListener("mouseenter", () => open(DELAY_MS));
  el.addEventListener("mouseleave", hideTip);
  el.addEventListener("focusin", () => open(0));
  el.addEventListener("focusout", hideTip);
}

// scrolling moves the element away from an open box: close it, but let a pending one open
// (it is placed when it opens, so it lands next to the element wherever it is then)
window.addEventListener("scroll", () => box?.classList.add("hidden"), { passive: true });
window.addEventListener("keydown", (e) => {
  if (e.key === "Escape") hideTip();
});
