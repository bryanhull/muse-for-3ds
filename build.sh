#!/usr/bin/env bash
# Build muse-for-3ds.
#
# The project lives at C:\developer\muse-for-3ds on purpose: devkitPro's
# Makefile cannot handle a path containing a space, and GNU make gives no way to
# fix that. Keep it space-free.
#
# Run it through devkitPro's MSYS2 shell so DEVKITPRO resolves:
#   C:\devkitPro\msys2\usr\bin\bash.exe -lc "bash /c/developer/muse-for-3ds/build.sh"
#
# Or from inside that shell:  ./build.sh

set -u

if [ -f /etc/profile.d/devkit-env.sh ]; then
  . /etc/profile.d/devkit-env.sh
fi
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export DEVKITARM=${DEVKITARM:-$DEVKITPRO/devkitARM}

cd "$(dirname "${BASH_SOURCE[0]}")" || exit 1

echo "DEVKITPRO=$DEVKITPRO"
echo "gcc: $($DEVKITARM/bin/arm-none-eabi-gcc.exe -dumpversion 2>&1)"
echo "pwd: $(pwd)"
echo

make "$@"
status=$?

echo
if [ -f muse.3dsx ]; then
  ls -la muse.3dsx muse.elf muse.smdh 2>/dev/null
  echo
  echo "Deploy to a console on the same Wi-Fi (Homebrew Launcher open):"
  echo "  $DEVKITPRO/tools/bin/3dslink.exe \"$(pwd)/muse.3dsx\""
else
  echo "build failed (status=$status)"
  exit $status
fi
