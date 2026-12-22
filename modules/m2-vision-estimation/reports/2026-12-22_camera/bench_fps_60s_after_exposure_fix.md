# M2 bench T2.1: frame rate, 60 s

- Average 60.02 fps (>= 60), fewest pictures in one second 60 (>= 55): **PASS**
- Longest time between two pictures: 17.9 ms
- Processing time: 95th percentile 0.30 ms, longest 0.48 ms
- Pictures: 3602
  - raw height invalid, not calibrated: 3602
- Camera delay (LED test): not measured by this tool.

```
camera 2 through V4L2, profile 'ps3eye': 640 x 480, YUYV, 60 fps
  auto_gain: wanted 0, set, reads back 0
  auto_exposure: wanted 1, set, reads back 1
  auto_white_balance: wanted 1, set, reads back 1
  gain: wanted 20, set, reads back 20
  exposure: wanted 120, set, reads back 120
```

Measured on 22 December 2026 with the PS3 Eye on Ubuntu, after the exposure fix.
