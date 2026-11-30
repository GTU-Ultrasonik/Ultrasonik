# M3 safety virtual verification

- Commit: 2354d6a16af38d54d3817c950f6ad233e8b8d538
- Working tree dirty: True
- Completed: 110/110
- Simulated time / plant; not real board or rig evidence.

| Scenario | Runs | All checks pass | Failed / missing | Worst disable after injection (ms) |
|---|---:|---:|---:|---:|
| camera_loss | 20 | 20 | 0 | 184.0 |
| bridged_only | 20 | 20 | 0 | 184.0 |
| repeated_frame | 20 | 20 | 0 | 184.0 |
| m2_restart | 20 | 20 | 0 | 184.0 |
| m1_fault | 10 | 10 | 0 | 0.0 |
| estop | 10 | 10 | 0 | 0.0 |
| fan_state_lost | 10 | 10 | 0 | 90.0 |

## Non-passing checks


## Notes

- Not full requirement certification. 110 virtual safety cases include 20 M2 restart cases.
- Virtual timing uses simulator clock; physical UART evidence is separate.
- P2P checks follow conservative existing runner, not identical to ± oscillation.
- Model scale cases do not replace native independent coefficient corners.
