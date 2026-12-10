# Details

Settings, limits and how to repeat the measurements. Numbers are in [RESULTS.md](RESULTS.md).

## Settings

| Setting | Effect |
|---|---|
| `/etc/libinput/macos-scroll-scale` | Scroll distance multiplier. Default 1. |
| `LIBINPUT_TOUCHPAD_SCROLL_SCALE` | Same multiplier, from the environment (takes precedence over the file). |
| `LIBINPUT_TOUCHPAD_SCROLL_HZ` | How many scroll events per second the momentum glide sends. Default 240, which suits any display; you should not need to change it. |
| `LIBINPUT_TOUCHPAD_SCROLL=stock` | Stock scrolling. |
| `LIBINPUT_TOUCHPAD_PALM=stock` | Stock palm handling. |
| `LIBINPUT_TOUCHPAD_ACCEL=adaptive` | Stock pointer curve. |
| `LIBINPUT_PALM_FIRM`, `LIBINPUT_PALM_EDGE`, `LIBINPUT_PALM_MAJOR` | Pressure needed for a touch to move the cursor (default 15; 40 for touches starting in the front 7% edge strip), and the contact size that counts as a palm. |

Apps read libinput's scroll pixels differently. On KDE Wayland at 1.7x scaling, Chromium and
Electron apps (Chrome, VS Code) turn each pixel into about 12 page pixels, and
Firefox into about 4. Safari on a Mac uses 1. If flicks fly too far, set the scale file to match
your main app: `0.082` for Chromium-based apps. Firefox would want roughly `0.25`, which is an
estimate.

If you remap keys with `keyd`, copy `quirks/60-keyd-internal-keyboard.quirks` to
`/etc/libinput/local-overrides.quirks`. Without it libinput cannot see you typing.

## Limits

- The reference is one Mac, a MacBook Air at the default slider position.
- Pointer flicks above about 6 in/s have little test data.
- The palm rules are tuned on one Apple touchpad and apply only to touchpads with the Apple quirk.
- Very small two-finger nudges scroll less than on a Mac.
- Apple's driver also filters jitter in ways libinput cannot copy exactly, so the match is close
  and not identical.
- Mice and trackpoints keep stock behaviour.

## Evidence

[RESULTS.md](RESULTS.md) has the measurements and the mistakes found along the way. To
repeat them you need a Mac and `sudo` on the Linux side (the replay creates a virtual touchpad),
plus the Python packages `pyyaml`, `libevdev` and `pyudev`.

| To do this | Use |
|---|---|
| Decode Apple's table | `python3 -I tools/mac_curve.py` |
| Check the filter maths | `tools/filter_harness.c`, `tools/filter_scroll_check.c` (compile them inside the libinput source tree, against `src/`) |
| Measure the Mac | `mac/mac-measure.c`, `mac/mac-trace.c`, `mac/mac-scroll.m`, `mac/mac-palm.c` |
| Pointer mirror test | record on the Mac, `tools/trace_tools.py convert`, replay with `tools/ab-replay.sh`, then `trace_tools.py compare` |
| Scroll mirror test | record with `mac/mac-scroll.m`, `tools/scroll_tools.py convert`, replay, then `compare` |

## Credits

AGPL-3.0, see [LICENSE](../LICENSE). The pointer algorithm is ported from Apple's IOHIDFamily
(`IOHIDAccelerationAlgorithm.cpp`, Apple Public Source License 2.0). The patch targets libinput
(MIT). The curve values were read from a real Mac.
