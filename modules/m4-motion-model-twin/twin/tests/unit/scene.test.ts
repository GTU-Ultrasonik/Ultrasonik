// R4.10: the twin scene matches the rig.
//
// The scene is built from the dimension sheet and then measured here, independently of the
// code that built it: every object's size and place is taken from its bounding box. Each
// size must agree with the sheet within 1 mm.

import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';

import { Box3, InstancedMesh, Matrix4, type Object3D, Vector3 } from 'three';
import { describe, expect, it } from 'vitest';

import { DEFAULT_CONFIG } from '../../src/config';
import {
  DIMENSION_IDS,
  DimensionError,
  Dimensions,
  loadDimensions,
  type DimensionSheet,
} from '../../src/dimensions';
import { RigScene } from '../../src/scene';
import { EMPTY_VIEW, type RigView } from '../../src/store';
import { record } from '../support/results';

const LIMIT_MM = 1.0;

function readSheet(): DimensionSheet {
  const path = fileURLToPath(new URL('../../src/dimension_sheet.json', import.meta.url));
  return JSON.parse(readFileSync(path, 'utf-8')) as DimensionSheet;
}

function part(rig: RigScene, name: string): Object3D {
  const found = rig.root.getObjectByName(name);
  if (found === undefined) {
    throw new Error(`the scene has no object '${name}'`);
  }
  return found;
}

function box(rig: RigScene, name: string): Box3 {
  rig.root.updateMatrixWorld(true);
  return new Box3().setFromObject(part(rig, name), true);
}

function size(rig: RigScene, name: string): Vector3 {
  return box(rig, name).getSize(new Vector3());
}

/** Centres of the copies of an instanced object. */
function instanceCentres(rig: RigScene, name: string): Vector3[] {
  const mesh = part(rig, name) as InstancedMesh;
  const matrix = new Matrix4();
  const centres: Vector3[] = [];
  for (let index = 0; index < mesh.count; index += 1) {
    mesh.getMatrixAt(index, matrix);
    centres.push(new Vector3().setFromMatrixPosition(matrix));
  }
  return centres;
}

function distinct(values: number[]): number[] {
  const sorted = [...values].sort((a, b) => a - b);
  return sorted.filter((value, index) => index === 0 || value - sorted[index - 1] > 1e-6);
}

function geometrySize(rig: RigScene, name: string): Vector3 {
  const mesh = part(rig, name) as InstancedMesh;
  mesh.geometry.computeBoundingBox();
  return mesh.geometry.boundingBox!.getSize(new Vector3());
}

/** Every size of the sheet, measured in the scene. */
function measure(rig: RigScene): Record<string, number> {
  const marks = instanceCentres(rig, 'marks')
    .map((centre) => centre.y)
    .sort((a, b) => a - b);
  const leds = instanceCentres(rig, 'leds');
  const ledPlaces = distinct(leds.map((centre) => centre.x));
  const stripHeights = distinct(leds.map((centre) => centre.y));
  return {
    'tube.length': size(rig, 'tube-outer').y,
    'tube.outer_diameter': size(rig, 'tube-outer').x,
    'tube.inner_diameter': size(rig, 'tube-inner').x,
    'ball.diameter': size(rig, 'ball').y,
    'marks.spacing': marks[1] - marks[0],
    'marks.count': marks.length,
    'marks.band_height': geometrySize(rig, 'marks').y,
    'bottom_grille.thickness': size(rig, 'bottom-grille').y,
    'top_grille.thickness': size(rig, 'top-grille').y,
    'straightener.length': size(rig, 'straightener').y,
    'plenum.width': size(rig, 'plenum').x,
    'plenum.depth': size(rig, 'plenum').z,
    'plenum.height': size(rig, 'plenum').y,
    'bottom_blower.diameter': size(rig, 'bottom-blower').y,
    'bottom_blower.width': size(rig, 'bottom-blower').z,
    'top_blower.diameter': size(rig, 'top-blower').y,
    'top_blower.width': size(rig, 'top-blower').z,
    'top_blower.gap_above_grille': box(rig, 'top-blower').min.y - box(rig, 'top-grille').max.y,
    'base.width': size(rig, 'base').x,
    'base.depth': size(rig, 'base').z,
    'base.thickness': size(rig, 'base').y,
    'column.width': size(rig, 'column').x,
    'column.depth': size(rig, 'column').z,
    'column.height': size(rig, 'column').y,
    'column.distance_beside_axis': box(rig, 'column').min.x,
    'led.strips': stripHeights.length,
    'led.strip_leds': ledPlaces.length,
    'led.pitch': ledPlaces[1] - ledPlaces[0],
    'led.size': geometrySize(rig, 'leds').x,
    'led.first_distance': ledPlaces[0],
    'led.lowest_strip_height': stripHeights[0],
    'led.highest_strip_height': stripHeights[stripHeights.length - 1],
  };
}

function view(changes: Partial<RigView>): RigView {
  return { ...EMPTY_VIEW, noData: false, ...changes };
}

describe('R4.10: scene sizes against the dimension sheet', () => {
  it('matches every entry of the sheet within 1 mm', () => {
    const sheet = readSheet();
    const rig = new RigScene(new Dimensions(sheet), DEFAULT_CONFIG);
    const measured = measure(rig);

    // Every entry of the sheet is measured, and nothing else.
    expect(Object.keys(measured).sort()).toEqual(sheet.entries.map((entry) => entry.id).sort());

    let worst = 0;
    let worstId = '';
    for (const entry of sheet.entries) {
      const deviation = Math.abs(measured[entry.id] - entry.value);
      if (deviation > worst) {
        worst = deviation;
        worstId = entry.id;
      }
    }
    record('unit', {
      requirement: 'R4.10',
      check:
        `Scene built from the dimension sheet and measured from the bounding boxes of its ` +
        `objects (${sheet.entries.length} sizes and counts)`,
      condition: `every size within ${LIMIT_MM} mm of the sheet`,
      measured: `largest deviation ${worst.toFixed(4)} mm (${worstId || 'none'})`,
      passed: worst <= LIMIT_MM,
      note: 'the sheet holds design values until the measured sheet of the rig exists',
    });
    for (const entry of sheet.entries) {
      expect(Math.abs(measured[entry.id] - entry.value), entry.id).toBeLessThanOrEqual(LIMIT_MM);
    }
  });

  it('places everything on the height reference of the messages', () => {
    const rig = new RigScene(loadDimensions(), DEFAULT_CONFIG);
    const d = rig.dimensions;
    // Zero is the top surface of the bottom grille; the tube stands on it.
    expect(box(rig, 'bottom-grille').max.y).toBeCloseTo(0, 6);
    expect(box(rig, 'tube-outer').min.y).toBeCloseTo(0, 6);
    expect(box(rig, 'tube-outer').max.y).toBeCloseTo(d.get('tube.length'), 6);
    expect(box(rig, 'top-grille').min.y).toBeCloseTo(d.get('tube.length'), 6);
    // Calibration marks every 100 mm, starting at 100 mm.
    const marks = instanceCentres(rig, 'marks').map((centre) => centre.y);
    marks.forEach((y, index) => expect(y).toBeCloseTo((index + 1) * d.get('marks.spacing'), 6));
    // The tube axis is the vertical through the origin.
    const centre = box(rig, 'tube-outer').getCenter(new Vector3());
    expect(Math.abs(centre.x)).toBeLessThan(1e-6);
    expect(Math.abs(centre.z)).toBeLessThan(1e-6);
    // The board stands beside the tube, clear of the tube and the plenum, and the strips are
    // on its front.
    expect(box(rig, 'column').min.x).toBeGreaterThanOrEqual(box(rig, 'plenum').max.x);
    expect(box(rig, 'column').min.x).toBeGreaterThanOrEqual(box(rig, 'tube-outer').max.x);
    expect(box(rig, 'leds').min.z).toBeGreaterThanOrEqual(box(rig, 'column').max.z);
    expect(box(rig, 'leds').min.x).toBeGreaterThanOrEqual(box(rig, 'column').min.x);
    expect(box(rig, 'leds').max.x).toBeLessThanOrEqual(box(rig, 'column').max.x);
    // LED 0 of a strip is the one next to the tube; strip 0 is the lowest.
    const first = new Matrix4();
    const last = new Matrix4();
    const top = new Matrix4();
    rig.leds.getMatrixAt(rig.ledIndex(0, 0), first);
    rig.leds.getMatrixAt(rig.ledIndex(0, d.get('led.strip_leds') - 1), last);
    rig.leds.getMatrixAt(rig.ledIndex(d.get('led.strips') - 1, 0), top);
    expect(new Vector3().setFromMatrixPosition(first).x).toBeLessThan(
      new Vector3().setFromMatrixPosition(last).x,
    );
    expect(new Vector3().setFromMatrixPosition(top).y).toBe(d.get('led.highest_strip_height'));
    expect(rig.leds.count).toBe(56);
  });

  it('draws the balls at the heights of the messages (centre of the ball)', () => {
    const rig = new RigScene(loadDimensions(), DEFAULT_CONFIG);
    rig.apply(view({ ballMm: 512.5, ghostMm: 498, targetMm: 500 }), 0.016);
    expect(box(rig, 'ball').getCenter(new Vector3()).y).toBeCloseTo(512.5, 6);
    expect(box(rig, 'ghost').getCenter(new Vector3()).y).toBeCloseTo(498, 6);
    expect(box(rig, 'target').getCenter(new Vector3()).y).toBeCloseTo(500, 6);
    expect(part(rig, 'ball').visible && part(rig, 'ghost').visible).toBe(true);

    // A ball resting on the grille touches the height zero; at the top it touches the top grille.
    rig.apply(view({ ballMm: rig.dimensions.ballFloor }), 0.016);
    expect(box(rig, 'ball').min.y).toBeCloseTo(0, 6);
    rig.apply(view({ ballMm: rig.dimensions.ballCeiling }), 0.016);
    expect(box(rig, 'ball').max.y).toBeCloseTo(rig.dimensions.get('tube.length'), 6);

    // Unknown heights are not drawn at all.
    rig.apply(view({ ballMm: null, ghostMm: null, targetMm: null }), 0.016);
    expect(part(rig, 'ball').visible || part(rig, 'ghost').visible).toBe(false);
    expect(part(rig, 'target').visible).toBe(false);
  });

  it('follows the sheet when the rig changes (60/55 mm tube, other sizes)', () => {
    const sheet = readSheet();
    const changes: Record<string, number> = {
      'tube.outer_diameter': 60,
      'tube.inner_diameter': 55,
      'tube.length': 812.5,
      'marks.spacing': 90,
      'marks.count': 8,
      'led.pitch': 20,
      'led.highest_strip_height': 900,
      'plenum.height': 95,
      'column.distance_beside_axis': 71,
    };
    for (const entry of sheet.entries) {
      if (entry.id in changes) {
        entry.value = changes[entry.id];
      }
    }
    const measured = measure(new RigScene(new Dimensions(sheet), DEFAULT_CONFIG));
    for (const entry of sheet.entries) {
      // Positions of instanced objects are stored as 32-bit numbers.
      expect(Math.abs(measured[entry.id] - entry.value), entry.id).toBeLessThanOrEqual(1e-4);
    }
  });
});

describe('moving parts', () => {
  it('turns the impellers in proportion to the measured speed and stops them without data', () => {
    const rig = new RigScene(loadDimensions(), DEFAULT_CONFIG);
    const turn = (rpm: number): number => {
      const before = rig.bottomImpeller.rotation.z;
      rig.apply(view({ bottomRpm: rpm, topPower: 0 }), 0.1);
      return Math.abs(rig.bottomImpeller.rotation.z - before);
    };
    expect(turn(0)).toBe(0);
    const slow = turn(1500);
    const fast = turn(3000);
    expect(slow).toBeGreaterThan(0);
    expect(fast).toBeCloseTo(2 * slow, 9);
    // 3000 rpm for 0.1 s is 5 turns; shown with the display ratio.
    expect(fast).toBeCloseTo(5 * 2 * Math.PI * DEFAULT_CONFIG.blowerDisplayRatio, 9);

    const topBefore = rig.topImpeller.rotation.z;
    rig.apply(view({ bottomRpm: 0, topPower: 0 }), 0.1);
    expect(rig.topImpeller.rotation.z).toBe(topBefore);
    rig.apply(view({ bottomRpm: 0, topPower: 700 }), 0.1);
    expect(rig.topImpeller.rotation.z).not.toBe(topBefore);

    const held = rig.bottomImpeller.rotation.z;
    rig.apply(view({ bottomRpm: 3000, noData: true }), 0.1);
    expect(rig.bottomImpeller.rotation.z).toBe(held);
  });

  it('lights the strips as the game board does', () => {
    const rig = new RigScene(loadDimensions(), DEFAULT_CONFIG);
    const colour = (strip: number): number[] => {
      const index = rig.ledIndex(strip, 3);
      return Array.from(rig.leds.instanceColor!.array.slice(index * 3, index * 3 + 3));
    };
    const all = (): number[][] => [0, 1, 2, 3, 4, 5, 6].map(colour);
    rig.apply(view({}), 0.016);
    const dimmed = colour(0);
    expect(new Set(all().map(String)).size).toBe(1);

    // Playing, target zone 2: strips 2 and 3 green; in the zone they turn blue.
    rig.apply(view({ gameActive: true, gamePhase: 'playing', gameZone: 2, gameInZone: false }), 0.016);
    const green = colour(2);
    expect(colour(3)).toEqual(green);
    expect(green[1]).toBeGreaterThan(green[0]);
    expect(colour(1)).not.toEqual(green);
    expect(colour(4)).not.toEqual(green);
    rig.apply(view({ gameActive: true, gamePhase: 'playing', gameZone: 2, gameInZone: true }), 0.016);
    expect(colour(2)[2]).toBeGreaterThan(colour(2)[1]);

    // Countdown and game over light every strip; no zone known: none is singled out.
    rig.apply(view({ gameActive: true, gamePhase: 'countdown' }), 0.016);
    expect(new Set(all().map(String)).size).toBe(1);
    expect(colour(0)[0]).toBeGreaterThan(colour(0)[2]);
    rig.apply(view({ gameActive: true, gamePhase: 'playing', gameZone: null }), 0.016);
    expect(new Set(all().map(String)).size).toBe(1);
    rig.apply(view({ gameActive: true, gamePhase: 'playing', gameZone: 9 }), 0.016);
    expect(new Set(all().map(String)).size).toBe(1);

    rig.apply(view({}), 0.016);
    expect(colour(2)).toEqual(dimmed);
  });
});

describe('dimension sheet', () => {
  it('lists every size the twin needs, with documented values where the documentation gives them', () => {
    const sheet = readSheet();
    const ids = sheet.entries.map((entry) => entry.id);
    expect([...ids].sort()).toEqual([...DIMENSION_IDS].sort());
    const d = new Dimensions(sheet);
    expect(d.get('tube.length')).toBe(1000);
    expect(d.get('tube.outer_diameter')).toBe(50);
    expect(d.get('tube.inner_diameter')).toBe(46);
    expect(d.get('ball.diameter')).toBe(40);
    expect(d.get('marks.spacing')).toBe(100);
    expect(d.get('led.strips') * d.get('led.strip_leds')).toBe(56);
    // The lowest and highest strips mark M5's game range, 10 cm inside the ends of the tube.
    expect(d.get('led.lowest_strip_height')).toBe(100);
    expect(d.get('led.highest_strip_height')).toBe(d.get('tube.length') - 100);
    expect(d.ballFloor).toBe(20);
    expect(d.ballCeiling).toBe(980);
  });

  it('agrees with the rig values of the Python programs', () => {
    const path = fileURLToPath(new URL('../../../config/m4.toml', import.meta.url));
    const toml = readFileSync(path, 'utf-8');
    const value = (key: string): number => {
      const match = new RegExp(`^${key}\\s*=\\s*([0-9.]+)`, 'm').exec(toml);
      if (match === null) {
        throw new Error(`${key} not found in m4.toml`);
      }
      return Number(match[1]);
    };
    const d = loadDimensions();
    expect(value('ball_floor_mm')).toBe(d.ballFloor);
    expect(value('ball_ceiling_mm')).toBe(d.ballCeiling);
    expect(value('usable_min_mm')).toBe(DEFAULT_CONFIG.usableMinMm);
    expect(value('usable_max_mm')).toBe(DEFAULT_CONFIG.usableMaxMm);
    expect(value('reset_gap_mm')).toBe(100);
  });

  it('rejects a sheet that is incomplete or wrong', () => {
    const sheet = readSheet();
    expect(() => new Dimensions(null)).toThrow(DimensionError);
    expect(() => new Dimensions({ ...sheet, format: 'other' })).toThrow(DimensionError);
    expect(() => new Dimensions({ ...sheet, version: 2 })).toThrow(DimensionError);
    expect(() => new Dimensions({ ...sheet, entries: sheet.entries.slice(1) })).toThrow(
      /missing: tube.length/,
    );
    expect(
      () => new Dimensions({ ...sheet, entries: [...sheet.entries, sheet.entries[0]] }),
    ).toThrow(/twice/);
    const negative = sheet.entries.map((entry) =>
      entry.id === 'ball.diameter' ? { ...entry, value: -40 } : entry,
    );
    expect(() => new Dimensions({ ...sheet, entries: negative })).toThrow(/invalid entry/);
    const tooBig = sheet.entries.map((entry) =>
      entry.id === 'ball.diameter' ? { ...entry, value: 46 } : entry,
    );
    expect(() => new Dimensions({ ...sheet, entries: tooBig })).toThrow(/smaller than the tube/);
  });
});
