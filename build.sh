#!/usr/bin/env bash
# maccurves: builds libinput with the macOS touchpad curve, for the libinput version your distro ships.
# libinput sits under every Wayland compositor and X11, so this works on any desktop.
#
#   bash build.sh            # build only, no root
#   bash build.sh install    # build, then replace the system library (sudo)
#   bash build.sh restore    # put the original library back (sudo)
#
# After "install", log out and back in so the compositor loads the new library.
# Set LIBINPUT_TOUCHPAD_ACCEL=adaptive in the environment to get stock behavior without restoring.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
PATCH="$HERE/patches/libinput-macos-touchpad-accel.patch"
MODE="${1:-build}"
MIN_VERSION=1.31.0   # the patch uses code that older libinput releases do not have

# The real library file behind the soname link. The backup must NOT live next to it: ldconfig
# would pick "libinput.so.10.x.orig" as the newest file and point the link at the backup.
BACKUP_DIR=/var/lib/libinput-macos
lib_path() {
  local link real
  link="$(ldconfig -p | awk '/libinput\.so\.10 /{print $NF; exit}')"
  real="$(readlink -f "$link")"
  echo "${real%.orig}"
}

if [ "$MODE" = restore ]; then
  LIB="$(lib_path)"; BAK="$BACKUP_DIR/$(basename "$LIB").orig"
  [ -f "$BAK" ] || { echo "No backup at $BAK"; exit 1; }
  sudo install -m755 "$BAK" "$LIB" && sudo rm -f "$LIB.orig" && sudo ldconfig && echo "Restored $LIB. Log out and back in."
  exit 0
fi

for tool in meson ninja git pkg-config; do
  command -v "$tool" >/dev/null || { echo "Missing $tool."
    echo "  Arch:   sudo pacman -S meson git"
    echo "  Debian: sudo apt install meson ninja-build git pkg-config libinput-dev libevdev-dev libudev-dev libmtdev-dev libwacom-dev"
    echo "  Fedora: sudo dnf install meson git libevdev-devel systemd-devel mtdev-devel libwacom-devel"
    exit 1; }
done

VER="${LIBINPUT_VERSION:-$(pkg-config --modversion libinput)}"
if [ "$(printf '%s\n%s\n' "$MIN_VERSION" "$VER" | sort -V | head -n1)" != "$MIN_VERSION" ]; then
  echo "libinput $VER is too old: maccurves needs $MIN_VERSION or newer."
  exit 1
fi
# One source folder per version, so that a rerun after a libinput update builds the new version.
SRC="${SRC:-$HOME/src/libinput-macos-$VER}"

echo "==> libinput $VER: getting source into $SRC"
if [ ! -d "$SRC/.git" ]; then
  git clone --quiet --depth 1 --branch "$VER" https://gitlab.freedesktop.org/libinput/libinput.git "$SRC"
fi
cd "$SRC"
if [ "$(git describe --tags --abbrev=0 2>/dev/null)" != "$VER" ]; then
  echo "$SRC holds libinput $(git describe --tags --abbrev=0 2>/dev/null || echo '?'), not $VER."
  echo "Remove it, or set SRC to another folder, and run this again."
  exit 1
fi
if git apply --reverse --check "$PATCH" 2>/dev/null; then
  echo "patch already applied"
else
  git apply "$PATCH" 2>/dev/null || git apply --3way "$PATCH" \
    || { echo "The patch does not apply to libinput $VER. It was made against 1.32.0 (needs 1.31 or newer)."; exit 1; }
  echo "patch applied"
fi

echo "==> Building"
meson setup build --reconfigure --prefix=/usr --buildtype=release --strip -Dtests=false -Ddocumentation=false -Ddebug-gui=false ${MESON_ARGS:-} >/dev/null
ninja -C build

REAL="$(ls build/libinput.so.10.* | head -n1)"
echo "Built $SRC/$REAL"

if [ "$MODE" = install ]; then
  LIB="$(lib_path)"
  BAK="$BACKUP_DIR/$(basename "$LIB").orig"
  echo "==> Replacing $LIB (backup at $BAK)"
  sudo mkdir -p "$BACKUP_DIR"
  if [ -f "$LIB.orig" ]; then sudo mv -f "$LIB.orig" "$BAK"   # backup from an earlier version of this script
  elif ! grep -qa LIBINPUT_TOUCHPAD_ACCEL "$LIB"; then
    # The installed library is the stock one: a first install, or the package manager replaced
    # ours after an update. Back it up again, so that restore never brings back an old version.
    sudo cp -a "$LIB" "$BAK"
  elif [ ! -f "$BAK" ]; then
    echo "The installed library is already patched and there is no backup."
    echo "Reinstall your distribution's libinput package first, then run this again."
    exit 1
  fi
  sudo install -m755 "$SRC/$REAL" "$LIB" && sudo ldconfig
  [ "$(readlink -f "$(ldconfig -p | awk '/libinput\.so\.10 /{print $NF; exit}')")" = "$LIB" ] \
    || { echo "ERROR: the libinput.so.10 link does not point at $LIB"; exit 1; }
  echo "Done. Log out and back in. Your package manager will overwrite this on the next libinput update; rerun this script then."
fi
