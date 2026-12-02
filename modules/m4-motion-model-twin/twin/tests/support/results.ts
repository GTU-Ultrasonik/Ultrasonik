// Writes the measured result of a requirement check to a results file, one JSON object
// per line. `scripts/run_tests.py` turns these files into the test report.

import { appendFileSync, mkdirSync, writeFileSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const workFolder = process.env.M4_RESULTS_DIR ?? resolve(here, '..', '..', '..', 'reports', '_work');

export const PROFILE = process.env.M4_TEST_PROFILE === 'full' ? 'full' : 'quick';

export type ResultKind = 'unit' | 'browser';

export interface RequirementResult {
  requirement: string;
  check: string;
  condition: string;
  measured: string;
  /** `null`: the check could not be decided on this computer. */
  passed: boolean | null;
  note?: string;
}

export function resultsFile(kind: ResultKind): string {
  return resolve(workFolder, `twin_${kind}_results.jsonl`);
}

export function clearResults(kind: ResultKind): void {
  mkdirSync(workFolder, { recursive: true });
  writeFileSync(resultsFile(kind), '', 'utf-8');
}

export function record(kind: ResultKind, result: RequirementResult): void {
  mkdirSync(workFolder, { recursive: true });
  const entry = {
    requirement: result.requirement,
    check: result.check,
    condition: result.condition,
    measured: result.measured,
    passed: result.passed,
    note: result.note ?? '',
    plot: null,
    profile: PROFILE,
    source: `twin ${kind} tests`,
  };
  appendFileSync(resultsFile(kind), `${JSON.stringify(entry)}\n`, 'utf-8');
}
