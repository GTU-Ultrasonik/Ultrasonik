# M2 bench: is the ball seen? 30 s, no marks needed

- **Ball found in 80.6 % of 1801 pictures**, longest time without it 27 pictures
  - no ball: 349
- Size of the ball 21 px (about 22 wanted; bigger = move the camera away)
- Moved over 447 px, about 851 mm; change from picture to picture (median) 4.44 px
- Threshold 170

```
camera 2 through V4L2, profile 'ps3eye': 640 x 480, YUYV, 60 fps
  auto_gain: wanted 0, set, reads back 0
  auto_exposure: wanted 1, set, reads back 1
  auto_white_balance: wanted 1, set, reads back 1
  gain: wanted 20, set, reads back 20
  exposure: wanted 120, set, reads back 120
```

First run with the real tube and ball, 23 December 2026: the tube held in front of black trousers in normal room light, no
black panel, no LED light, no marks. The threshold was 170.

The pictures of two screen recordings of the same evening were run through the program again:

| Pictures | Threshold 170 | Threshold 130, and higher ones when no ball is found |
|---|---|---|
| Video 1, black background (150) | 81 % | 99 % |
| Video 2, black background, a hand beside the tube (259) | 36 % | 99 % |
| Video 1, a white column behind the tube (50) | 30 % | 30 % |

With the ball painted over in 472 of these pictures nothing else was taken for a ball. The pictures come from a compressed
recording of the screen, so the numbers are an estimate; the test has to be repeated with the new version.
