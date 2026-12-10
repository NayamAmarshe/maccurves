![maccurves](assets/banner.png)

# maccurves

Make your Linux touchpad feel like a MacBook's.

maccurves brings the smooth scrolling, precise cursor movement and natural touchpad behaviour of macOS to Linux, based on measurements from a real MacBook Air.

## What's different?

- **Precise cursor movement** — Easier to select text, click small buttons and move across the screen.
- **Smooth scrolling** — Scroll slowly for precision or flick your fingers to quickly move through a page.
- **Momentum scrolling** — Scrolling continues naturally after you lift your fingers. Touch the pad to stop it.
- **Better palm rejection** — Keep using your touchpad while typing without accidental cursor movements on supported Apple touchpads.

## Compatibility

maccurves works with Linux desktops that use libinput, including:

- GNOME
- KDE Plasma
- Hyprland
- Niri
- Sway
- X11 with libinput

You don't need a MacBook to use maccurves. Improved palm rejection is currently limited to Apple touchpads.

Your existing touchpad settings, mouse and trackpoint continue to work, except that "disable while typing" has no effect on Apple touchpads, where the new palm rules replace it. There are no additional applications or background services.

## Installation

Make sure you have `git`, `meson`, `ninja` and your distribution's libinput build dependencies installed.

From the project directory, run:

```bash
bash build.sh install
```

Log out and log back in to apply the changes.

maccurves needs libinput 1.31 or newer (the version your distribution ships is detected automatically). After a system update that includes libinput, run the same command again.

## Adjusting the sensitivity

You can change your cursor speed from your desktop's settings as usual.

If scrolling feels too fast or too slow, you can adjust it by running:

```bash
echo 0.082 | sudo tee /etc/libinput/macos-scroll-scale
```

The default value is `1`. Lower values make scrolling slower.

Recommended starting values from testing on KDE:

- Chrome, VS Code and other Chromium-based apps: `0.082`
- Firefox: `0.25`

## Uninstallation

You can revert to your original touchpad behaviour at any time:

```bash
bash build.sh restore
```

Log out and log back in.

## Known issues

- Scrolling sensitivity can vary between applications.
- Very small scrolling gestures may feel less responsive than on macOS.
- The experience may vary depending on your touchpad hardware.

## How does it work?

maccurves modifies libinput, the library responsible for handling input devices on most Linux desktops.

It uses Apple's open-source pointer acceleration algorithm and reproduces macOS scrolling and palm rejection using measurements collected from real hardware.

For benchmarks, technical details and testing methodology, see [RESULTS.md](docs/RESULTS.md).

## License

[AGPL-3.0](LICENSE).

Built using [libinput](https://gitlab.freedesktop.org/libinput/libinput) and Apple's [IOHIDFamily](https://github.com/apple-oss-distributions/IOHIDFamily).
