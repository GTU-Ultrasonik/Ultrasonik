// R4.12, code check: the twin contains no code that sends a command.
//
// The twin runs in the same web application as the dashboard, which does send commands.
// So the rule is checked in the source itself: the twin's files use nothing that can
// transmit, and they import nothing from outside the twin except the 3D library.

import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { dirname, join, relative, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

import { describe, expect, it } from 'vitest';

import { record } from '../support/results';

const SOURCE = fileURLToPath(new URL('../../src', import.meta.url));

function sourceFiles(folder: string): string[] {
  const files: string[] = [];
  for (const name of readdirSync(folder)) {
    const path = join(folder, name);
    if (statSync(path).isDirectory()) {
      files.push(...sourceFiles(path));
    } else if (name.endsWith('.ts')) {
      files.push(path);
    }
  }
  return files.sort();
}

/** The code of a file without its comments, so a word in a comment is not a finding. */
function codeOf(path: string): string {
  return readFileSync(path, 'utf-8')
    .replace(/\/\*[\s\S]*?\*\//g, '')
    .replace(/(^|[^:'"`])\/\/.*$/gm, '$1');
}

// Everything a browser page can transmit with. None of it may appear in the twin.
const FORBIDDEN: Array<[RegExp, string]> = [
  [/\.send\s*\(/, 'a call of send()'],
  [/sendBeacon/, 'navigator.sendBeacon'],
  [/XMLHttpRequest/, 'XMLHttpRequest'],
  [/RTCPeerConnection|RTCDataChannel/, 'WebRTC'],
  [/WebTransport/, 'WebTransport'],
  [/EventSource/, 'EventSource'],
  [/BroadcastChannel/, 'BroadcastChannel'],
  [/\.postMessage\s*\(/, 'postMessage()'],
  [/serviceWorker/, 'a service worker'],
  [/JSON\.stringify/, 'building a JSON message'],
  [/\bmethod\s*:/, 'a request method'],
  [/['"`](POST|PUT|PATCH|DELETE)['"`]/, 'a writing request'],
  [/<form|\.submit\s*\(/, 'a form submission'],
];

const files = sourceFiles(SOURCE);
const names = files.map((path) => relative(SOURCE, path).replace(/\\/g, '/'));

describe('R4.12: the twin cannot send a command', () => {
  it('has the expected source files', () => {
    expect(names).toContain('twin.ts');
    expect(names).toContain('live.ts');
    expect(names.length).toBeGreaterThanOrEqual(12);
  });

  it('uses nothing that can transmit', () => {
    const findings: string[] = [];
    for (const [index, path] of files.entries()) {
      const code = codeOf(path);
      for (const [pattern, what] of FORBIDDEN) {
        if (pattern.test(code)) {
          findings.push(`${names[index]}: ${what}`);
        }
      }
    }
    expect(findings).toEqual([]);
  });

  it('names the command message type only once, as a constant the reader compares with', () => {
    // The twin shows the commands it sees (and whether they were applied), so it has to
    // recognise their type. That name may appear in wire.ts only, once, and nowhere else.
    const pattern = /['"`]command['"`]/g;
    const places = names.flatMap((name, index) =>
      (codeOf(files[index]).match(pattern) ?? []).map(() => name),
    );
    expect(places).toEqual(['wire.ts']);
    const wire = codeOf(files[names.indexOf('wire.ts')]);
    expect(wire).toMatch(/export const TYPE_COMMAND = 'command';/);
    expect(wire).not.toMatch(/\{[^}]*\[?KEY_TYPE\]?\s*:/);
  });

  it('opens a WebSocket in one place only, and never writes to it', () => {
    const users = names.filter((_, index) => /new\s+WebSocket\s*\(/.test(codeOf(files[index])));
    expect(users).toEqual(['live.ts']);
    const live = codeOf(resolve(SOURCE, 'live.ts'));
    // The socket is used through an interface that has no transmitting method at all.
    const declared = /export interface ListenOnlySocket \{([\s\S]*?)\n\}/.exec(live);
    expect(declared).not.toBeNull();
    const members = [...declared![1].matchAll(/^\s*([A-Za-z]+)[(:]/gm)].map((match) => match[1]);
    expect(members.sort()).toEqual(['close', 'onclose', 'onerror', 'onmessage', 'onopen']);
  });

  it('loads files only by reading (a plain GET), in the stand-alone page only', () => {
    const users = names.filter((_, index) => /\bfetch\s*\(/.test(codeOf(files[index])));
    expect(users).toEqual(['main.ts']);
    const calls = [...codeOf(resolve(SOURCE, 'main.ts')).matchAll(/\bfetch\s*\(([^)]*)\)/g)];
    expect(calls.length).toBeGreaterThan(0);
    for (const call of calls) {
      // One argument (the address) and no options: a GET request.
      expect(call[1].includes(',')).toBe(false);
    }
  });

  it('imports nothing from outside the twin except the 3D library', () => {
    const outside: string[] = [];
    let imports = 0;
    for (const [index, path] of files.entries()) {
      const code = codeOf(path);
      const specifiers = [
        ...code.matchAll(/\bfrom\s+['"]([^'"]+)['"]/g),
        ...code.matchAll(/\bimport\s+['"]([^'"]+)['"]/g),
        ...code.matchAll(/\bimport\s*\(\s*['"]([^'"]+)['"]\s*\)/g),
        ...code.matchAll(/\brequire\s*\(\s*['"]([^'"]+)['"]\s*\)/g),
      ].map((match) => match[1]);
      for (const specifier of specifiers) {
        imports += 1;
        if (specifier === 'three' || specifier.startsWith('three/addons/')) {
          continue;
        }
        if (specifier.startsWith('.')) {
          const target = resolve(dirname(path), specifier);
          const inside = !relative(SOURCE, target).startsWith('..');
          const exists = [target, `${target}.ts`, join(target, 'index.ts')].some(existsSync);
          if (inside && exists) {
            continue;
          }
        }
        outside.push(`${names[index]}: ${specifier}`);
      }
    }
    record('unit', {
      requirement: 'R4.12',
      check:
        `Code check of the twin's ${files.length} source files: transmitting browser features, ` +
        'WebSocket use, file loading and imports',
      condition:
        'no transmitting feature used; WebSocket opened in live.ts only, through an interface ' +
        'without a transmitting method; every import inside the twin or from the 3D library',
      measured: `${imports} imports checked, ${outside.length} from outside the twin`,
      passed: outside.length === 0,
    });
    expect(outside).toEqual([]);
  });

  it('exposes no transmitting method to the page that mounts it', () => {
    const index = codeOf(resolve(SOURCE, 'index.ts'));
    const declared = /export interface TwinHandle \{([\s\S]*?)\n\}/.exec(index);
    expect(declared).not.toBeNull();
    const members = [...declared![1].matchAll(/^\s*(?:readonly\s+)?([A-Za-z]+)[(:]/gm)].map(
      (match) => match[1],
    );
    expect(members.sort()).toEqual(
      [
        'dispose',
        'loadSession',
        'pause',
        'play',
        'position',
        'push',
        'resetStats',
        'running',
        'seek',
        'setCloseUp',
        'setLink',
        'setSource',
        'setSpeed',
        'stats',
        'view',
      ].sort(),
    );
  });
});
