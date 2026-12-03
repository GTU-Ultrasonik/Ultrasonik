// Live graphs with uPlot: height (target, filtered, raw, ghost ball), blower speed
// and error. Every marker is drawn as a labelled vertical line on every graph.
import uPlot from "uplot";
import "uplot/dist/uPlot.min.css";
import type { Series } from "./series";

const css = (name: string) => getComputedStyle(document.documentElement).getPropertyValue(name).trim();

function markerPlugin(series: Series): uPlot.Plugin {
  return {
    hooks: {
      draw: [
        (u: uPlot) => {
          const ctx = u.ctx;
          const { top, height, left, width } = u.bbox;
          ctx.save();
          ctx.strokeStyle = css("--marker");
          ctx.fillStyle = css("--marker");
          ctx.lineWidth = 1.5 * devicePixelRatio;
          ctx.setLineDash([5 * devicePixelRatio, 4 * devicePixelRatio]);
          ctx.font = `${11 * devicePixelRatio}px system-ui, sans-serif`;
          const rowH = 13 * devicePixelRatio;
          const rowsEnd: number[] = []; // right end of the last label in each text row
          for (const m of series.markers) {
            const x = Math.round(u.valToPos(m.x, "x", true));
            if (x < left || x > left + width) continue;
            ctx.beginPath();
            ctx.moveTo(x, top);
            ctx.lineTo(x, top + height);
            ctx.stroke();
            // labels that would overlap go to the next row
            const tx = x + 4 * devicePixelRatio;
            const w = ctx.measureText(m.label).width;
            let row = rowsEnd.findIndex((end) => end < tx);
            if (row < 0) row = rowsEnd.length < 4 ? rowsEnd.length : 0;
            rowsEnd[row] = tx + w + 6 * devicePixelRatio;
            ctx.fillText(m.label, tx, top + (row + 1) * rowH);
          }
          ctx.restore();
        },
      ],
    },
  };
}

export interface Charts {
  plots: uPlot[];
  redraw(windowS: number): [number, number];
  resize(): void;
}

export function createCharts(root: HTMLElement, series: Series): Charts {
  const width = () => Math.max(280, root.clientWidth - 8);
  const axis = (label: string): uPlot.Axis => ({
    label,
    stroke: css("--muted"),
    grid: { stroke: css("--grid"), width: 1 },
    ticks: { stroke: css("--grid"), width: 1 },
  });
  const xAxis: uPlot.Axis = { stroke: css("--muted"), grid: { stroke: css("--grid"), width: 1 },
    values: (_u, vals) => vals.map((v) => `${v.toFixed(0)} s`) };
  const cm = (v: number | null) => (v === null ? null : v / 10);
  const mk = (title: string, yLabel: string, lines: { label: string; color: string; dash?: number[] }[],
              height: number): uPlot => {
    const holder = document.createElement("div");
    holder.className = "chart";
    holder.dataset.title = title;
    root.appendChild(holder);
    const opts: uPlot.Options = {
      title,
      width: width(),
      height,
      scales: { x: { time: false } },
      legend: { live: true },
      cursor: { drag: { x: false, y: false } },
      axes: [xAxis, axis(yLabel)],
      series: [{ label: "t (s)" }, ...lines.map((l) => ({ label: l.label, stroke: l.color, width: 1.6,
        dash: l.dash, spanGaps: false, points: { show: false } }))],
      plugins: [markerPlugin(series)],
    };
    return new uPlot(opts, [[], ...lines.map(() => [])] as uPlot.AlignedData, holder);
  };
  const height = mk("Height", "cm", [
    { label: "target", color: css("--c-target") },
    { label: "filtered", color: css("--c-filt") },
    { label: "raw", color: css("--c-raw") },
    { label: "ghost ball (model)", color: css("--c-model"), dash: [6, 4] },
  ], 300);
  const speed = mk("Bottom blower", "rpm", [
    { label: "measured", color: css("--c-rpm") },
    { label: "wanted", color: css("--c-wanted"), dash: [4, 3] },
  ], 170);
  const error = mk("Error (target − filtered)", "cm", [{ label: "error", color: css("--c-err") }], 150);
  const plots = [height, speed, error];

  function redraw(windowS: number): [number, number] {
    const n = series.x.length;
    const to = n ? series.x[n - 1] : 0;
    const from = to - windowS;
    const [lo] = series.range(from, to);
    const x = series.x.slice(lo);
    const col = (c: keyof Series["cols"]) => series.cols[c].slice(lo);
    height.setData([x, col("target_mm").map(cm), col("filt_mm").map(cm), col("raw_mm").map(cm),
      col("model_mm").map(cm)] as uPlot.AlignedData, false);
    speed.setData([x, col("rpm"), col("wanted_rpm")] as uPlot.AlignedData, false);
    error.setData([x, col("error_mm").map(cm)] as uPlot.AlignedData, false);
    for (const p of plots) p.setScale("x", { min: from, max: to });
    return [from, to];
  }

  return {
    plots,
    redraw,
    resize: () => plots.forEach((p) => p.setSize({ width: width(), height: p.height })),
  };
}

/** One PNG with every graph stacked (what the operator sees). */
export function chartsToPng(plots: uPlot[], caption: string): Promise<Blob | null> {
  const canvases = plots.map((p) => p.ctx.canvas);
  const w = Math.max(...canvases.map((c) => c.width));
  const pad = 30 * devicePixelRatio;
  const h = canvases.reduce((s, c) => s + c.height, 0) + pad;
  const out = document.createElement("canvas");
  out.width = w;
  out.height = h;
  const ctx = out.getContext("2d")!;
  ctx.fillStyle = css("--bg") || "#fff";
  ctx.fillRect(0, 0, w, h);
  ctx.fillStyle = css("--fg") || "#000";
  ctx.font = `${13 * devicePixelRatio}px system-ui, sans-serif`;
  ctx.fillText(caption, 8 * devicePixelRatio, 20 * devicePixelRatio);
  let y = pad;
  for (const c of canvases) {
    ctx.drawImage(c, 0, y);
    y += c.height;
  }
  return new Promise((resolve) => out.toBlob(resolve, "image/png"));
}
