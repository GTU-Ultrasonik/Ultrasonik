// The rig as 3D objects, at real scale: one scene unit is one millimetre, the y axis
// points up and y = 0 is the top surface of the bottom grille, as in every message.
//
// Every size comes from the dimension sheet. This file needs no browser: it only builds
// objects, so the tests can measure the scene without drawing it.

import {
  BoxGeometry,
  BackSide,
  Color,
  CylinderGeometry,
  DoubleSide,
  FrontSide,
  Group,
  InstancedMesh,
  Matrix4,
  Mesh,
  MeshBasicMaterial,
  MeshLambertMaterial,
  SphereGeometry,
  TorusGeometry,
} from 'three';

import type { TwinConfig } from './config';
import type { Dimensions } from './dimensions';
import type { RigView } from './store';
import { GAME_COUNTDOWN, GAME_OVER, GAME_PLAYING } from './wire';

// Colours of the LED strips, as the game board lights them (M5 game_config.h).
const COLOR_STRIP_DIMMED = new Color(0x1a1f26); // not in game mode
const COLOR_STRIP_WAITING = new Color(0x3a414b); // game mode, waiting or zone not known
const COLOR_STRIP_COUNTDOWN = new Color(0xff7a00);
const COLOR_STRIP_TARGET = new Color(0x00d04a); // the two strips around the target zone
const COLOR_STRIP_HELD = new Color(0x2f6bff); // the ball is in the target zone
const COLOR_STRIP_OVER = new Color(0xff2a2a);
const BLADES = 6;

function impeller(diameter: number, name: string): Group {
  const group = new Group();
  group.name = name;
  const radius = diameter / 2;
  const hub = new Mesh(
    new CylinderGeometry(radius, radius, 2, 32),
    new MeshLambertMaterial({ color: 0x30363f }),
  );
  hub.rotation.x = Math.PI / 2;
  group.add(hub);
  const blades = new InstancedMesh(
    new BoxGeometry(radius * 0.62, 5, 3),
    new MeshLambertMaterial({ color: 0xd8dde3 }),
    BLADES,
  );
  const matrix = new Matrix4();
  const shift = new Matrix4().makeTranslation(radius * 0.62, 0, 2.5);
  for (let blade = 0; blade < BLADES; blade += 1) {
    matrix.makeRotationZ((blade / BLADES) * Math.PI * 2).multiply(shift);
    blades.setMatrixAt(blade, matrix);
  }
  blades.instanceMatrix.needsUpdate = true;
  group.add(blades);
  return group;
}

/** The rig and the moving parts of the twin. */
export class RigScene {
  readonly root = new Group();
  readonly ball: Mesh;
  readonly ghost: Mesh;
  readonly target: Mesh;
  readonly bottomImpeller: Group;
  readonly topImpeller: Group;
  readonly leds: InstancedMesh;
  /** Height the camera should look at, and the size it has to fit. */
  readonly focusHeight: number;
  readonly extent: number;

  private readonly strips: number;
  private readonly stripLeds: number;
  private ledKey = '';

  constructor(
    readonly dimensions: Dimensions,
    private readonly config: TwinConfig,
  ) {
    const d = dimensions;
    const tubeLength = d.get('tube.length');
    const outerRadius = d.get('tube.outer_diameter') / 2;
    const innerRadius = d.get('tube.inner_diameter') / 2;
    const ballRadius = d.get('ball.diameter') / 2;
    this.root.name = 'rig';

    const add = <T extends Mesh | Group | InstancedMesh>(object: T, name: string): T => {
      object.name = name;
      this.root.add(object);
      return object;
    };

    // --- Tube with its calibration marks ---------------------------------------------------
    // Seen from outside: the front of the outer wall and the far side of the inner wall. Two
    // transparent layers instead of four, and simple (Lambert) shading everywhere, keep the
    // close-up smooth on a computer without a graphics card (R4.11).
    const glass = {
      color: 0xd6efff,
      transparent: true,
      opacity: 0.26,
      depthWrite: false,
    };
    const tubeOuter = add(
      new Mesh(
        new CylinderGeometry(outerRadius, outerRadius, tubeLength, 48, 1, true),
        new MeshLambertMaterial({ ...glass, side: FrontSide }),
      ),
      'tube-outer',
    );
    tubeOuter.position.y = tubeLength / 2;
    tubeOuter.renderOrder = 3;
    const tubeInner = add(
      new Mesh(
        new CylinderGeometry(innerRadius, innerRadius, tubeLength, 48, 1, true),
        new MeshLambertMaterial({ ...glass, side: BackSide }),
      ),
      'tube-inner',
    );
    tubeInner.position.y = tubeLength / 2;
    tubeInner.renderOrder = 2;

    const markCount = d.get('marks.count');
    const marks = add(
      new InstancedMesh(
        new CylinderGeometry(
          outerRadius + 0.3,
          outerRadius + 0.3,
          d.get('marks.band_height'),
          48,
          1,
          true,
        ),
        new MeshBasicMaterial({ color: 0xffd447, side: DoubleSide }),
        markCount,
      ),
      'marks',
    );
    const matrix = new Matrix4();
    for (let mark = 0; mark < markCount; mark += 1) {
      marks.setMatrixAt(mark, matrix.makeTranslation(0, (mark + 1) * d.get('marks.spacing'), 0));
    }
    marks.instanceMatrix.needsUpdate = true;

    // --- Bottom air path: grille, flow straightener, plenum, blower --------------------------
    const metal = new MeshLambertMaterial({ color: 0x8a929c });
    const printed = new MeshLambertMaterial({ color: 0x3b4450 });
    const housing = new MeshLambertMaterial({ color: 0x20252c });

    const bottomGrilleThickness = d.get('bottom_grille.thickness');
    const bottomGrille = add(
      new Mesh(new CylinderGeometry(outerRadius, outerRadius, bottomGrilleThickness, 32), metal),
      'bottom-grille',
    );
    bottomGrille.position.y = -bottomGrilleThickness / 2;

    const straightenerLength = d.get('straightener.length');
    const straightenerTop = -bottomGrilleThickness;
    const straightener = add(
      new Mesh(new CylinderGeometry(outerRadius, outerRadius, straightenerLength, 32), printed),
      'straightener',
    );
    straightener.position.y = straightenerTop - straightenerLength / 2;

    const plenumHeight = d.get('plenum.height');
    const plenumTop = straightenerTop - straightenerLength;
    const plenum = add(
      new Mesh(
        new BoxGeometry(d.get('plenum.width'), plenumHeight, d.get('plenum.depth')),
        printed,
      ),
      'plenum',
    );
    plenum.position.y = plenumTop - plenumHeight / 2;

    const bottomDiameter = d.get('bottom_blower.diameter');
    const bottomWidth = d.get('bottom_blower.width');
    const bottomCentre = plenumTop - plenumHeight - bottomDiameter / 2;
    const bottomBlower = add(
      new Mesh(
        new CylinderGeometry(bottomDiameter / 2, bottomDiameter / 2, bottomWidth, 48),
        housing,
      ),
      'bottom-blower',
    );
    bottomBlower.rotation.x = Math.PI / 2;
    bottomBlower.position.y = bottomCentre;
    this.bottomImpeller = add(impeller(bottomDiameter * 0.72, 'bottom-impeller'), 'bottom-impeller');
    this.bottomImpeller.position.set(0, bottomCentre, bottomWidth / 2 + 1.5);

    // --- Top air path: grille and blower -----------------------------------------------------
    const topGrilleThickness = d.get('top_grille.thickness');
    const topGrille = add(
      new Mesh(new CylinderGeometry(outerRadius, outerRadius, topGrilleThickness, 32), metal),
      'top-grille',
    );
    topGrille.position.y = tubeLength + topGrilleThickness / 2;

    const topDiameter = d.get('top_blower.diameter');
    const topWidth = d.get('top_blower.width');
    const topCentre =
      tubeLength + topGrilleThickness + d.get('top_blower.gap_above_grille') + topDiameter / 2;
    const topBlower = add(
      new Mesh(new CylinderGeometry(topDiameter / 2, topDiameter / 2, topWidth, 48), housing),
      'top-blower',
    );
    topBlower.rotation.x = Math.PI / 2;
    topBlower.position.y = topCentre;
    this.topImpeller = add(impeller(topDiameter * 0.72, 'top-impeller'), 'top-impeller');
    this.topImpeller.position.set(0, topCentre, topWidth / 2 + 1.5);

    // --- Base and the wooden board beside the tube (it carries the LED strips) -----------------------------------------------------------------------
    const baseThickness = d.get('base.thickness');
    const baseTop = bottomCentre - bottomDiameter / 2;
    const wood = new MeshLambertMaterial({ color: 0x6d5a45 });
    const base = add(
      new Mesh(new BoxGeometry(d.get('base.width'), baseThickness, d.get('base.depth')), wood),
      'base',
    );
    base.position.set(d.get('base.width') / 2 - d.get('plenum.width'), baseTop - baseThickness / 2, 0);

    const columnHeight = d.get('column.height');
    const column = add(
      new Mesh(new BoxGeometry(d.get('column.width'), columnHeight, d.get('column.depth')), wood),
      'column',
    );
    const boardWidth = d.get('column.width');
    column.position.set(
      d.get('column.distance_beside_axis') + boardWidth / 2,
      baseTop + columnHeight / 2,
      0,
    );
    const boardFront = d.get('column.depth') / 2;

    // --- Real ball, ghost ball and target marker -------------------------------------------------
    const sphere = new SphereGeometry(ballRadius, 32, 16);
    this.ball = add(
      new Mesh(sphere, new MeshLambertMaterial({
          color: 0xff8a1f,
          emissive: 0xff5a00,
          emissiveIntensity: 0.45,
        })),
      'ball',
    );
    this.ball.renderOrder = 1;
    this.ball.visible = false;
    this.ghost = add(
      new Mesh(
        sphere,
        new MeshLambertMaterial({
          color: 0x4fb3ff,
          emissive: 0x1f6fd1,
          emissiveIntensity: 0.5,
          transparent: true,
          opacity: 0.45,
          depthWrite: false,
        }),
      ),
      'ghost',
    );
    this.ghost.renderOrder = 1;
    this.ghost.visible = false;
    this.target = add(
      new Mesh(
        new TorusGeometry(outerRadius + 5, 2.2, 8, 48),
        new MeshBasicMaterial({ color: 0xffffff }),
      ),
      'target',
    );
    this.target.rotation.x = Math.PI / 2;
    this.target.visible = false;

    // --- LED strips of the zone game: one per zone boundary, beside the tube ------------------
    this.strips = d.get('led.strips');
    this.stripLeds = d.get('led.strip_leds');
    const pitch = d.get('led.pitch');
    const ledSize = d.get('led.size');
    const firstLed = d.get('led.first_distance');
    const lowestStrip = d.get('led.lowest_strip_height');
    const stripStep = (d.get('led.highest_strip_height') - lowestStrip) / (this.strips - 1);
    const stripLength = (this.stripLeds - 1) * pitch + ledSize + 4;
    const backing = add(
      new InstancedMesh(
        new BoxGeometry(stripLength, ledSize + 4, 2),
        new MeshLambertMaterial({ color: 0x0c0e11 }),
        this.strips,
      ),
      'led-strips',
    );
    this.leds = add(
      new InstancedMesh(
        new BoxGeometry(ledSize, ledSize, 2),
        new MeshBasicMaterial({ color: 0xffffff }),
        this.strips * this.stripLeds,
      ),
      'leds',
    );
    for (let strip = 0; strip < this.strips; strip += 1) {
      const height = lowestStrip + strip * stripStep;
      // On the front of the board: a dark strip, the LEDs on it.
      matrix.makeTranslation(firstLed + ((this.stripLeds - 1) * pitch) / 2, height, boardFront + 1);
      backing.setMatrixAt(strip, matrix);
      for (let led = 0; led < this.stripLeds; led += 1) {
        // LED 0 is the one next to the tube.
        matrix.makeTranslation(firstLed + led * pitch, height, boardFront + 3);
        const index = this.ledIndex(strip, led);
        this.leds.setMatrixAt(index, matrix);
        this.leds.setColorAt(index, COLOR_STRIP_DIMMED);
      }
    }
    backing.instanceMatrix.needsUpdate = true;
    this.leds.instanceMatrix.needsUpdate = true;

    this.focusHeight = (topCentre + topDiameter / 2 + (baseTop - baseThickness)) / 2;
    this.extent = topCentre + topDiameter / 2 - (baseTop - baseThickness);
  }

  /** Index of an LED: strip 0 is the lowest, LED 0 the one next to the tube. */
  ledIndex(strip: number, led: number): number {
    return strip * this.stripLeds + led;
  }

  /** The colour of each strip (lowest first) for a picture of the rig. */
  stripColours(view: RigView): Color[] {
    const all = (colour: Color): Color[] => Array.from({ length: this.strips }, () => colour);
    if (!view.gameActive) {
      return all(COLOR_STRIP_DIMMED);
    }
    if (view.gamePhase === GAME_COUNTDOWN) {
      return all(COLOR_STRIP_COUNTDOWN);
    }
    if (view.gamePhase === GAME_OVER) {
      return all(COLOR_STRIP_OVER);
    }
    const colours = all(COLOR_STRIP_WAITING);
    const zone = view.gameZone;
    if (view.gamePhase === GAME_PLAYING && zone !== null && zone >= 0 && zone < this.strips - 1) {
      const lit = view.gameInZone === true ? COLOR_STRIP_HELD : COLOR_STRIP_TARGET;
      colours[zone] = lit;
      colours[zone + 1] = lit;
    }
    return colours;
  }

  /**
   * Shows one picture of the rig. `elapsedS` is the time since the last picture; it only
   * turns the impellers further.
   */
  apply(view: RigView, elapsedS: number): void {
    this.ball.visible = view.ballMm !== null;
    if (view.ballMm !== null) {
      this.ball.position.y = view.ballMm;
    }
    this.ghost.visible = view.ghostMm !== null;
    if (view.ghostMm !== null) {
      this.ghost.position.y = view.ghostMm;
    }
    this.target.visible = view.targetMm !== null && !view.noData && !view.fault;
    if (view.targetMm !== null) {
      this.target.position.y = view.targetMm;
    }

    const turnsPerSecond = this.config.blowerDisplayRatio / 60;
    if (view.bottomRpm !== null && !view.noData) {
      this.bottomImpeller.rotation.z -= view.bottomRpm * turnsPerSecond * elapsedS * Math.PI * 2;
    }
    if (view.topPower !== null && !view.noData) {
      const shownRpm = (view.topPower / 1000) * this.config.topBlowerDisplayRpmAtFullPower;
      this.topImpeller.rotation.z -= shownRpm * turnsPerSecond * elapsedS * Math.PI * 2;
    }

    const key = view.gameActive
      ? `game:${view.gamePhase}:${view.gameZone}:${view.gameInZone}`
      : 'dimmed';
    if (key !== this.ledKey) {
      this.ledKey = key;
      const colours = this.stripColours(view);
      for (let strip = 0; strip < this.strips; strip += 1) {
        for (let led = 0; led < this.stripLeds; led += 1) {
          this.leds.setColorAt(this.ledIndex(strip, led), colours[strip]);
        }
      }
      if (this.leds.instanceColor !== null) {
        this.leds.instanceColor.needsUpdate = true;
      }
    }
  }

  /** Frees the geometry and materials of the scene. */
  dispose(): void {
    this.root.traverse((object) => {
      const mesh = object as Mesh;
      if (mesh.geometry !== undefined) {
        mesh.geometry.dispose();
      }
      const material = mesh.material;
      if (Array.isArray(material)) {
        material.forEach((item) => item.dispose());
      } else if (material !== undefined) {
        material.dispose();
      }
    });
  }
}
