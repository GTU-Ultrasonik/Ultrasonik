# M2 bench T2.1: frame rate, 300 s

- Average 60.02 fps (>= 60), fewest pictures in one second 59 (>= 55): **PASS**
- Longest time between two pictures: 18.3 ms
- Processing time: 95th percentile 0.38 ms, longest 0.81 ms
- Pictures: 18007
  - raw height invalid, not calibrated: 18007
- Camera delay (LED test): not measured by this tool.

```
camera 2 through V4L2, profile 'ps3eye': 640 x 480, YUYV, 60 fps
  auto_gain: wanted 0, set
  auto_exposure: wanted 1, set, reads back 1
  auto_white_balance: wanted 1, set, reads back 1
  gain: wanted 20, set, reads back 20
  exposure: wanted 120, NOT SET, reads back -1
```

Measured on 22 December 2026 with the PS3 Eye on Ubuntu (branch feat/m2-cpp). The exposure was manual and constant, but
its value was not the wanted 120: OpenCV could not write it to this driver (fixed in the next commit).
