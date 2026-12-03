// Display settings of the twin. None of them reaches the rig: the twin only reads data.

export interface TwinConfig {
  /** Live data is shown this long after the gateway received it (documentation, Section 7.3). */
  displayDelayMs: number;
  /**
   * "No data" is shown when neither a height nor a status is newer than this at the moment
   * shown. The documentation gives 3 s for showing a module offline (Section 2.3).
   */
  noDataAfterMs: number;
  /**
   * The ghost ball is hidden when its newest prediction is older than this. The model
   * program restarts its prediction after the same silence (ghost.restart_after_s).
   */
  ghostHideAfterMs: number;
  /** A receive time this far behind the newest one means the gateway has restarted. */
  gatewayRestartBackstepMs: number;
  /** Live samples older than this are dropped from memory. */
  keepLiveMs: number;
  /** Window of the gateway-clock estimate (smallest arrival offset seen in this time). */
  clockWindowMs: number;
  /** Wait between two connection attempts of the stand-alone page. */
  reconnectDelayMs: number;
  /** A connection attempt that has not opened after this time is given up and repeated. */
  connectTimeoutMs: number;
  /**
   * The impellers are drawn turning at the measured speed multiplied by this ratio: at the
   * true speed (about 50 turns a second) a screen with 60 pictures a second cannot show the
   * rotation. The number next to the blower is always the measured value.
   */
  blowerDisplayRatio: number;
  /**
   * The top blower has no speed signal; its impeller is drawn from its applied power, with
   * this speed at full power (before the display ratio).
   */
  topBlowerDisplayRpmAtFullPower: number;
  /**
   * Highest number of pictures drawn per second; 0 draws one for every animation frame of
   * the browser. On a slow computer (no graphics card) a limit such as 30 leaves time between
   * two pictures for the incoming messages, so the twin does not fall behind the data.
   */
  maxFrameRate: number;
  /**
   * Height range split into the eight game levels, used only to light the ball's level on
   * the LED display. Design values until the measured usable range is known.
   */
  usableMinMm: number;
  usableMaxMm: number;
}

export const DEFAULT_CONFIG: TwinConfig = {
  displayDelayMs: 100,
  noDataAfterMs: 3000,
  ghostHideAfterMs: 500,
  gatewayRestartBackstepMs: 1000,
  keepLiveMs: 15000,
  clockWindowMs: 10000,
  reconnectDelayMs: 500,
  connectTimeoutMs: 1000,
  blowerDisplayRatio: 1 / 20,
  topBlowerDisplayRpmAtFullPower: 3000,
  maxFrameRate: 0,
  usableMinMm: 50,
  usableMaxMm: 950,
};
