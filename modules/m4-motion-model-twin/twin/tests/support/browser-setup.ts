// Runs once before the browser tests: starts with an empty results file.

import { clearResults } from './results';

export default function setup(): void {
  clearResults('browser');
}
