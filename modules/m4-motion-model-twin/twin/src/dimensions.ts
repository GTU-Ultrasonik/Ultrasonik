// Every size the twin draws comes from one file: dimension_sheet.json.
//
// The sheet lists design values until the rig's builders hand over the measured sheet;
// then only that JSON file changes. This module reads the sheet, checks that it is
// complete and gives the rest of the code typed access to the sizes.

import sheetFile from './dimension_sheet.json';

export const DIMENSION_IDS = [
  'tube.length',
  'tube.outer_diameter',
  'tube.inner_diameter',
  'ball.diameter',
  'marks.spacing',
  'marks.count',
  'marks.band_height',
  'bottom_grille.thickness',
  'top_grille.thickness',
  'straightener.length',
  'plenum.width',
  'plenum.depth',
  'plenum.height',
  'bottom_blower.diameter',
  'bottom_blower.width',
  'top_blower.diameter',
  'top_blower.width',
  'top_blower.gap_above_grille',
  'base.width',
  'base.depth',
  'base.thickness',
  'column.width',
  'column.depth',
  'column.height',
  'column.distance_beside_axis',
  'led.strips',
  'led.strip_leds',
  'led.pitch',
  'led.size',
  'led.first_distance',
  'led.lowest_strip_height',
  'led.highest_strip_height',
] as const;

export type DimensionId = (typeof DIMENSION_IDS)[number];

export interface SheetEntry {
  id: string;
  value: number;
  unit: string;
  source: string;
}

export interface DimensionSheet {
  format: string;
  version: number;
  entries: SheetEntry[];
}

export const SHEET_FORMAT = 'ultrasonik-dimension-sheet';
export const SHEET_VERSION = 1;

/** Heights that may be 0: they are measured from the bottom of the tube. */
const MAY_BE_ZERO = new Set(['led.lowest_strip_height']);

export class DimensionError extends Error {}

/** Sizes of the rig in millimetres (counts for the entries that are counts). */
export class Dimensions {
  private readonly values: Map<string, number>;

  constructor(sheet: unknown) {
    const candidate = sheet as Partial<DimensionSheet> | null;
    if (
      candidate === null ||
      typeof candidate !== 'object' ||
      candidate.format !== SHEET_FORMAT ||
      candidate.version !== SHEET_VERSION ||
      !Array.isArray(candidate.entries)
    ) {
      throw new DimensionError('the dimension sheet has an unknown format');
    }
    this.values = new Map();
    for (const entry of candidate.entries) {
      if (
        typeof entry?.id !== 'string' ||
        typeof entry.value !== 'number' ||
        !Number.isFinite(entry.value) ||
        entry.value < 0 ||
        (entry.value === 0 && !MAY_BE_ZERO.has(entry.id))
      ) {
        throw new DimensionError(`the dimension sheet has an invalid entry: ${String(entry?.id)}`);
      }
      if (this.values.has(entry.id)) {
        throw new DimensionError(`the dimension sheet lists '${entry.id}' twice`);
      }
      this.values.set(entry.id, entry.value);
    }
    const missing = DIMENSION_IDS.filter((id) => !this.values.has(id));
    if (missing.length > 0) {
      throw new DimensionError(`the dimension sheet is missing: ${missing.join(', ')}`);
    }
    if (this.get('tube.inner_diameter') >= this.get('tube.outer_diameter')) {
      throw new DimensionError('the tube inner diameter must be smaller than the outer diameter');
    }
    if (this.get('ball.diameter') >= this.get('tube.inner_diameter')) {
      throw new DimensionError('the ball must be smaller than the tube inner diameter');
    }
    if (this.get('led.highest_strip_height') <= this.get('led.lowest_strip_height')) {
      throw new DimensionError("'led.highest_strip_height' must be above 'led.lowest_strip_height'");
    }
    if (this.get('led.strips') < 2) {
      throw new DimensionError("'led.strips' must be at least 2 (two strips enclose a zone)");
    }
    for (const id of ['marks.count', 'led.strips', 'led.strip_leds'] as const) {
      if (!Number.isInteger(this.get(id))) {
        throw new DimensionError(`'${id}' must be a whole number`);
      }
    }
  }

  get(id: DimensionId): number {
    const value = this.values.get(id);
    if (value === undefined) {
      throw new DimensionError(`unknown dimension '${id}'`);
    }
    return value;
  }

  /** Lowest height the ball's centre can have: the ball rests on the bottom grille. */
  get ballFloor(): number {
    return this.get('ball.diameter') / 2;
  }

  /** Highest height the ball's centre can have: the ball touches the top grille. */
  get ballCeiling(): number {
    return this.get('tube.length') - this.get('ball.diameter') / 2;
  }
}

/** The sizes of the sheet shipped with the twin. */
export function loadDimensions(): Dimensions {
  return new Dimensions(sheetFile);
}
