// The 3D digital twin: draws the rig from the data it is given.
//
// Live data is shown 100 ms after the gateway received it, as a straight line between the
// samples before and after that moment, so the picture never shows motion that was not
// measured. A session file is shown at the position of its player.
//
// The twin only reads data. It has no way to send anything to the rig.

import {
  AmbientLight,
  Color,
  DirectionalLight,
  PerspectiveCamera,
  Scene,
  WebGLRenderer,
} from 'three';
import { OrbitControls } from 'three/addons/controls/OrbitControls.js';

import { GatewayClock, ReplayClock } from './clock';
import { DEFAULT_CONFIG, type TwinConfig } from './config';
import { type Dimensions, loadDimensions } from './dimensions';
import { Hud, type LinkState, showFailure } from './hud';
import { RigScene } from './scene';
import { parseSession } from './session';
import { EMPTY_VIEW, RigStore, type RigView, type SourceKind } from './store';
import { KEY_RECEIVED } from './wire';

/** Where the camera looks across the rig (mm from the tube axis): the board is to the right. */
const WHOLE_RIG_CENTRE_X = 80;
const CLOSE_UP_CENTRE_X = 60;

export interface TwinOptions {
  /** Display settings that differ from the defaults. */
  config?: Partial<TwinConfig>;
  /** Sizes of the rig; the sheet shipped with the twin when left out. */
  dimensions?: Dimensions;
  /** Smooth edges (on by default). Switching it off makes drawing cheaper on a slow computer. */
  antialias?: boolean;
  /** Called after every drawn picture with what it shows. */
  onFrame?: (view: RigView) => void;
  /** Called once when the twin has stopped because of an error. */
  onError?: (error: Error) => void;
}

export interface SessionSummary {
  messages: number;
  skippedLines: number;
  durationMs: number;
}

export interface TwinStats {
  frames: number;
  /** 95th percentile of the time between two pictures in ms. */
  frameTimeP95Ms: number;
  frameTimeMedianMs: number;
  frameTimeMaxMs: number;
  /** Largest number of draw calls of one picture. */
  maxDrawCalls: number;
  unusableMessages: number;
  /** Name of the graphics renderer the browser reports (shows software rendering). */
  renderer: string;
  /** Gateway receive time of the newest message taken in, in ms. */
  lastReceiveMs: number | null;
}

const MAX_FRAME_SAMPLES = 36000;
/** A picture is drawn this much before its turn, so a 30 per second limit on a 60 Hz screen
 * draws every second animation frame instead of every third one. */
const FRAME_TOLERANCE_MS = 4;

function describeRenderer(renderer: WebGLRenderer): string {
  const gl = renderer.getContext();
  const extension = gl.getExtension('WEBGL_debug_renderer_info');
  const name: unknown =
    extension === null
      ? gl.getParameter(gl.RENDERER)
      : gl.getParameter(extension.UNMASKED_RENDERER_WEBGL);
  return typeof name === 'string' ? name : 'unknown';
}

function percentile(sorted: Float32Array, share: number): number {
  if (sorted.length === 0) {
    return 0;
  }
  const index = Math.min(sorted.length - 1, Math.ceil(share * sorted.length) - 1);
  return sorted[Math.max(0, index)];
}

export class Twin {
  private readonly config: TwinConfig;
  private readonly store: RigStore;
  private readonly rig: RigScene;
  private readonly scene = new Scene();
  private readonly camera: PerspectiveCamera;
  private readonly renderer: WebGLRenderer;
  private readonly controls: OrbitControls;
  private readonly hud: Hud;
  private readonly resizeObserver: ResizeObserver | null = null;
  private readonly liveClock: GatewayClock;
  private replayClock: ReplayClock | null = null;
  private source: SourceKind = 'live';
  private link: LinkState = 'none';
  private view: RigView = EMPTY_VIEW;
  private animation = 0;
  private lastFrameMs: number | null = null;
  private lastTrimMs = 0;
  private readonly rendererName: string;
  private readonly frameTimes = new Float32Array(MAX_FRAME_SAMPLES);
  private frameCount = 0;
  /** Close-up: the camera is near the tube and follows the ball up and down. */
  private closeUp = false;
  private followHeight: number;
  private maxDrawCalls = 0;
  private stopped = false;

  constructor(
    private readonly container: HTMLElement,
    private readonly options: TwinOptions = {},
  ) {
    this.config = { ...DEFAULT_CONFIG, ...options.config };
    const dimensions = options.dimensions ?? loadDimensions();
    this.store = new RigStore(this.config);
    this.liveClock = new GatewayClock(this.config.clockWindowMs);
    this.rig = new RigScene(dimensions, this.config);

    this.renderer = new WebGLRenderer({
      antialias: options.antialias ?? true,
      powerPreference: 'high-performance',
    });
    this.renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
    this.rendererName = describeRenderer(this.renderer);

    container.classList.add('twin-root');
    container.replaceChildren(this.renderer.domElement);
    this.hud = new Hud(container, {
      tubeMm: dimensions.get('tube.length'),
      usableMinMm: this.config.usableMinMm,
      usableMaxMm: this.config.usableMaxMm,
      lowestStripMm: dimensions.get('led.lowest_strip_height'),
      highestStripMm: dimensions.get('led.highest_strip_height'),
    });

    this.scene.background = new Color(0x141c2b);
    this.scene.add(this.rig.root);
    this.scene.add(new AmbientLight(0xffffff, 1.4));
    const sun = new DirectionalLight(0xffffff, 2.6);
    sun.position.set(600, 1600, 1200);
    this.scene.add(sun);

    const extent = this.rig.extent;
    this.camera = new PerspectiveCamera(32, 1, 10, extent * 12);
    this.camera.position.set(extent * 0.55, this.rig.focusHeight + extent * 0.1, extent * 1.86);
    this.controls = new OrbitControls(this.camera, this.renderer.domElement);
    this.controls.target.set(WHOLE_RIG_CENTRE_X, this.rig.focusHeight, 0);
    this.controls.enablePan = false;
    this.controls.minDistance = extent * 0.15;
    this.controls.maxDistance = extent * 4;
    this.controls.update();
    this.followHeight = this.rig.focusHeight;

    this.resize();
    if (typeof ResizeObserver !== 'undefined') {
      this.resizeObserver = new ResizeObserver(() => this.resize());
      this.resizeObserver.observe(container);
    }
    this.animation = requestAnimationFrame(this.frame);
  }

  /**
   * Close-up view: the camera moves near the tube and follows the ball (or the target when
   * there is no ball). Off: the whole rig, as when the twin opens. Only the camera changes.
   */
  setCloseUp(on: boolean): void {
    if (on === this.closeUp) {
      return;
    }
    this.closeUp = on;
    const extent = this.rig.extent;
    if (on) {
      this.followHeight = this.view.ballMm ?? this.view.targetMm ?? this.rig.focusHeight;
      // Centred between the tube and the LED strips on the board beside it.
      this.controls.target.set(CLOSE_UP_CENTRE_X, this.followHeight, 0);
      this.camera.position.set(
        CLOSE_UP_CENTRE_X + extent * 0.12,
        this.followHeight + extent * 0.06,
        extent * 0.62,
      );
    } else {
      this.followHeight = this.rig.focusHeight;
      this.controls.target.set(WHOLE_RIG_CENTRE_X, this.rig.focusHeight, 0);
      this.camera.position.set(extent * 0.55, this.rig.focusHeight + extent * 0.1, extent * 1.86);
    }
    this.controls.update();
  }

  get closeUpOn(): boolean {
    return this.closeUp;
  }

  /** Moves the close-up camera smoothly towards the height of the ball. */
  private follow(elapsedS: number): void {
    const wanted = this.view.ballMm ?? this.view.targetMm;
    if (wanted === null) {
      return;
    }
    const step = (wanted - this.followHeight) * Math.min(1, elapsedS * 4);
    this.followHeight += step;
    this.controls.target.y += step;
    this.camera.position.y += step;
  }

  /** True after an error has stopped the twin. */
  get failed(): boolean {
    return this.stopped;
  }

  // --- Data in -----------------------------------------------------------------------------

  /** Takes in one live message as forwarded by the gateway (an already parsed JSON object). */
  push(message: unknown): void {
    if (this.stopped || this.source !== 'live') {
      return;
    }
    try {
      const taken = this.store.ingest(message);
      if (taken !== null) {
        if (taken.restarted) {
          this.liveClock.reset();
        }
        this.liveClock.observe(taken.rx, performance.now());
      }
    } catch (error) {
      this.fail(error);
    }
  }

  /** Tells the twin whether the live data it is given comes from the rig or from a replay. */
  setSource(source: SourceKind): void {
    if (this.stopped || source === this.source) {
      return;
    }
    this.source = source;
    this.store.clear();
    this.liveClock.reset();
    this.replayClock = null;
  }

  /** State of the connection the live data arrives on (shown next to the source). */
  setLink(link: LinkState): void {
    this.link = link;
  }

  /** Opens a session file (its text) and starts playing it. */
  loadSession(text: string): SessionSummary {
    const parsed = parseSession(text);
    this.source = 'replay';
    this.store.clear();
    this.liveClock.reset();
    for (const message of parsed.messages) {
      this.store.ingest(message);
    }
    const first = parsed.messages[0][KEY_RECEIVED] as number;
    const last = parsed.messages[parsed.messages.length - 1][KEY_RECEIVED] as number;
    this.replayClock = new ReplayClock(first, last);
    this.replayClock.playing = true;
    return {
      messages: parsed.messages.length,
      skippedLines: parsed.skipped,
      durationMs: last - first,
    };
  }

  // --- Session player ----------------------------------------------------------------------

  get replay(): ReplayClock | null {
    return this.replayClock;
  }

  // --- Reading the twin --------------------------------------------------------------------

  /** What the last drawn picture shows. */
  getView(): RigView {
    return this.view;
  }

  getStats(): TwinStats {
    const count = Math.min(this.frameCount, MAX_FRAME_SAMPLES);
    const sorted = this.frameTimes.slice(0, count).sort();
    return {
      frames: this.frameCount,
      frameTimeP95Ms: percentile(sorted, 0.95),
      frameTimeMedianMs: percentile(sorted, 0.5),
      frameTimeMaxMs: count === 0 ? 0 : sorted[count - 1],
      maxDrawCalls: this.maxDrawCalls,
      unusableMessages: this.store.counts.unusable,
      renderer: this.rendererName,
      lastReceiveMs: this.store.lastTime,
    };
  }

  resetStats(): void {
    this.frameCount = 0;
    this.maxDrawCalls = 0;
  }

  // --- Drawing -----------------------------------------------------------------------------

  private readonly frame = (localMs: number): void => {
    if (this.stopped) {
      return;
    }
    const limit = this.config.maxFrameRate;
    if (
      limit > 0 &&
      this.lastFrameMs !== null &&
      localMs - this.lastFrameMs < 1000 / limit - FRAME_TOLERANCE_MS
    ) {
      // Not yet time for the next picture: the browser handles messages in between.
      this.animation = requestAnimationFrame(this.frame);
      return;
    }
    try {
      const elapsedMs = this.lastFrameMs === null ? 0 : localMs - this.lastFrameMs;
      if (this.lastFrameMs !== null) {
        this.frameTimes[this.frameCount % MAX_FRAME_SAMPLES] = elapsedMs;
        this.frameCount += 1;
      }
      this.lastFrameMs = localMs;

      let shownTime: number | null;
      if (this.source === 'replay') {
        shownTime = this.replayClock === null ? null : this.replayClock.now(localMs);
      } else {
        const gatewayNow = this.liveClock.now(performance.now());
        shownTime = gatewayNow === null ? null : gatewayNow - this.config.displayDelayMs;
        if (gatewayNow !== null && localMs - this.lastTrimMs > 2000) {
          this.store.trim(gatewayNow);
          this.lastTrimMs = localMs;
        }
      }
      this.view = this.store.viewAt(shownTime, this.source);
      // A long pause (a hidden tab) must not spin the impellers through the missed time.
      this.rig.apply(this.view, Math.min(elapsedMs, 100) / 1000);
      if (this.closeUp) {
        this.follow(Math.min(elapsedMs, 100) / 1000);
      }
      this.controls.update();
      this.renderer.render(this.scene, this.camera);
      this.maxDrawCalls = Math.max(this.maxDrawCalls, this.renderer.info.render.calls);
      this.hud.update(this.view, this.link);
      this.options.onFrame?.(this.view);
    } catch (error) {
      this.fail(error);
      return;
    }
    this.animation = requestAnimationFrame(this.frame);
  };

  private resize(): void {
    const width = Math.max(1, this.container.clientWidth);
    const height = Math.max(1, this.container.clientHeight);
    this.renderer.setSize(width, height, false);
    this.camera.aspect = width / height;
    this.camera.updateProjectionMatrix();
  }

  // --- Stopping ----------------------------------------------------------------------------

  private fail(error: unknown): void {
    if (this.stopped) {
      return;
    }
    const problem = error instanceof Error ? error : new Error(String(error));
    this.release();
    showFailure(this.container, problem);
    try {
      this.options.onError?.(problem);
    } catch {
      // A failing error handler of the host page must not escape either.
    }
  }

  private release(): void {
    this.stopped = true;
    cancelAnimationFrame(this.animation);
    this.resizeObserver?.disconnect();
    this.controls.dispose();
    this.hud.dispose();
    this.rig.dispose();
    this.renderer.dispose();
    this.renderer.domElement.remove();
  }

  /** Removes the twin from the page and frees what it used. */
  dispose(): void {
    if (!this.stopped) {
      this.release();
    }
    this.container.classList.remove('twin-root');
    this.container.replaceChildren();
  }
}
