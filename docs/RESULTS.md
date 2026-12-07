# Results

## Reference and setup

- **Mac:** a MacBook Air, Tracking Speed slider at the default (0.6875).
- **Linux:** an Apple touchpad (about 98 units/mm) on KDE Plasma with Wayland, libinput 1.32.0.

## Mirror test: identical finger motion on both

67 strokes recorded on the Mac (147 inches of finger travel, 0.4 to 22 in/s). The same finger frames,
converted to the Linux touchpad's format, were replayed through stock and patched libinput.
libinput saw 98% of the recorded finger path, so both sides got the same input.

Pointer travel compared with the Mac in the same 100 ms slices (1.00 = identical):

| Finger speed (in/s) | Stock libinput | Patched |
|---|---|---|
| under 0.3 | 1.52 | 0.87 |
| 0.3 - 0.7 | 2.26 | 0.89 |
| 0.7 - 1.2 | 2.10 | 0.94 |
| 1.2 - 2.0 | 1.73 | 1.04 |
| 2.0 - 3.5 | 1.42 | 1.08 |
| 3.5 - 6.0 | 1.11 | 1.11 |
| 6.0 - 10.0 | 0.90 | 1.13 (7 windows only) |

Strokes where the Mac pointer reached a screen edge were left out, because the edge cuts the Mac's
path short. That removed most fast flicks, so the top row rests on little data.

The remaining difference is a gentle tilt: slightly low when slow, slightly high when fast. It could
be corrected with a small empirical curve, but that needs more fast-flick data first.

## Pointer travel per inch of finger travel (patched, default speed)

| Finger speed | Pointer travel per inch |
|---|---|
| slow | 95 px |
| 1 in/s | 107 px |
| 4 in/s | 258 px |
| 8 in/s | 418 px |

Stock libinput was about flat at 230 to 270 px per inch across this range.

## What went wrong on the way (and how it was caught)

1. **Backup next to the library.** The backup file `libinput.so.10.13.0.orig` made `ldconfig` point
   `libinput.so.10` at the stock copy, so the patch was never loaded. The first "feels much better"
   came from a session that was running stock. Fixed: the backup lives in `/var/lib/libinput-macos/`
   and the script checks where the link points.
2. **Wrong units.** libinput's custom curves take raw device units per ms. The first version assumed
   1000 units per inch, which made the pointer about 5x too fast. The mirror test showed libinput
   seeing 357 inches of motion for a 147-inch path. Fixed: the filter scales the speed axis by the
   device's own resolution, and gives identical results at 1000, 1500 and 2489 units per inch.
3. **Edge clipping.** Fast strokes from the screen centre reached the edge of a small screen and
   made the Mac look slower than it is. The comparison now skips those strokes.

4. **Scrolling and gestures were swept up too.** Stock libinput handles touchpad scrolling, edge and
   circular scrolling, gesture deltas and the "unaccelerated" motion given to games with one constant
   factor. The first filter had no scroll curve, so all of that fell back to the pointer curve:
   slower when slow, accelerated when fast. Caught while reading the code for another question, not by
   the mirror test (which only watches pointer motion). Fixed: only pointer motion uses the macOS
   curve; the rest keeps stock's constant factor, and `tools/filter_scroll_check.c` checks that the
   output is identical to stock at several touchpad resolutions.

## Palm rejection

Mac, 120 s of typing with palms resting: about 100 palm contacts, no accidental pointer movement.
Linux before the change: 513 pointer-motion events in 75 s of typing (about 10,000 px of travel).

What separates palms from fingers on this touchpad (ABS_MT axes, this hardware's units):

| | Contact long axis | Pressure |
|---|---|---|
| Deliberate finger swipes (63) | 268 - 674 | 19 - 129 |
| Resting palm | 784 - 4272 | up to 278 |
| Light graze at the edge or bottom | 20 - 300 | 0 - 2 |

The touchpad is a pressure pad, and libinput throws that axis away for those. The patch keeps it
for the palm rules only.

Replay of the typing recording (same touches through each setting, clicks and keys removed):

| Setting | Motion events | Gestures |
|---|---|---|
| Stock | 513 | 18 |
| Patched, firm 5 | 290 | 10 |
| Patched, firm 40 | 193 | 6 |

Swipes recording (deliberate use): firm 5 gives the same motion, 2134 events, as stock. Firm 20 and
above start losing real touches.

What remains: 11 touches at the bottom centre and right with a long axis of 250 - 620 and pressure
up to 300. They coincide with physical clicks of the pad and look like a thumb or wrist pressing.
Pressure alone cannot tell them from a deliberate firm press. The third rule (drop pad presses
within 0.5 s of typing) targets them. It could not be replayed safely, because a replay would click
on the real desktop, so it is tested only by use.

Bugs on the way: the replay tool tagged the virtual pad as external, which skips libinput's palm
code; and F-keys do not count as typing for disable-while-typing. Both gave "identical" results
for every setting until found.

## Scrolling

Two recordings on the Mac with `mac/mac-scroll.m`. The second is guided: six timed exercises (slow
drags, medium scrolls, short flicks, long flicks, catching a glide, tiny nudges), every scroll event
and finger frame labelled by exercise. Findings from it:

- Distance per inch of finger travel: about 140 at 0.5 - 2 in/s, 150 at 4 - 8, 228 at 8 - 16.
- A short flick is 3 - 5 finger events over 50 - 60 ms. The glide begins at 1.15 - 1.5 times the last
  finger event (median 1.3), repeats that speed for about 6 events, then each event is 0.93 times the
  one before until a step reaches 1 px. Summed, that is about 19 events' worth of distance.
- No glide when the fingers stopped before lifting.

Replay of the guided recording (7 gestures per exercise) through stock and patched libinput,
total scroll distance relative to the Mac:

| Exercise | Stock | Patched (middle half) |
|---|---|---|
| Medium scrolls | 0.19 | 0.91 (0.66 - 0.98) |
| Short flicks | 0.20 | 0.90 (0.71 - 1.04) |
| Long fast flicks | 0.08 | 0.90 (0.85 - 0.99) |
| Slow drags | 0.42 | about 0.7, a few gestures only |
| Tiny nudges (about 5 mm) | 0.22 | 0.11, too little: not fixed |

Step-to-step change inside a glide (median relative change): Mac 0.064, patched 0.070.

The first scroll build was wrong in a way the numbers hid. It guessed the finger speed at lift from
the scroll events, but on a short flick libinput has not started scrolling yet, so almost nothing
was recorded and a 3x boost had been added to compensate. That made short flicks jumpy. The current
build reads the finger motion directly from the first frame and uses the Mac's 1.3x. The boost still
grows for very fast flicks (up to 2.6x), because the speed estimate runs low while the fingers are
still accelerating.

Matching replayed gestures to the Mac's is the weak part of the test (short flicks start scrolling
late on Linux), so per-exercise medians matter, single gestures do not.

## Measurement notes

- Finger positions come from the private `MultitouchSupport` framework. Pointer position is polled
  at about 1 kHz with `CGEventCreate`, which needs no permission and works over ssh. An event tap
  receives nothing when started over ssh.
- The Mac's pointer lags or leads the finger frames by a few ms; the comparison estimates this lag.
- The table in `tools/ptr_table.hex` ended one byte short in `ioreg` output (the last value of the
  last curve). That curve is the slider's top end, not the default one. The decoder pads one zero byte.
