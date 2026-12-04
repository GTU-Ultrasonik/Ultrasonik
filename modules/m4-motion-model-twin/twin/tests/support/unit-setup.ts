// Runs once before the unit tests: starts with an empty results file.

import { clearResults } from './results';

export default function setup(): void {
  clearResults('unit');
}
