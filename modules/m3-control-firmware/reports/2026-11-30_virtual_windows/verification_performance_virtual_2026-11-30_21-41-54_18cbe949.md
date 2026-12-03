# M3 performance virtual verification

- Commit: 2354d6a16af38d54d3817c950f6ad233e8b8d538
- Working tree dirty: True
- Completed: 10/10
- Simulated time / plant; not real board or rig evidence.

| Scenario | Runs | All checks pass | Failed / missing | Worst disable after injection (ms) |
|---|---:|---:|---:|---:|
| hold_300 | 1 | 1 | 0 | - |
| hold_500 | 1 | 1 | 0 | - |
| hold_700 | 1 | 1 | 0 | - |
| step | 1 | 1 | 0 | - |
| robustness_07 | 1 | 1 | 0 | - |
| robustness_10 | 1 | 1 | 0 | - |
| robustness_13 | 1 | 1 | 0 | - |
| targets | 1 | 1 | 0 | - |
| commands | 1 | 1 | 0 | - |
| timing | 1 | 1 | 0 | - |

## Non-passing checks


## Notes

- Not full requirement certification. 110 virtual safety cases include 20 M2 restart cases.
- Virtual timing uses simulator clock; physical UART evidence is separate.
- P2P checks follow conservative existing runner, not identical to ± oscillation.
- Model scale cases do not replace native independent coefficient corners.
