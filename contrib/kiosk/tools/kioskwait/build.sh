#!/bin/sh
# Builds KIOSKWAIT.EXE (needs clang, lld-link, llvm-dlltool) and writes kioskwait_bin.h
# next to the other embedded guest binaries. Output is deterministic (/Brepro).
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=$here/../../../../src/kiosk/machine/kioskwait_bin.h
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for dll in kernel32 user32 shell32; do
  printf 'LIBRARY %s.dll\nEXPORTS\n' "$dll" > "$tmp/$dll.def"
done
cat >> "$tmp/kernel32.def" <<D
GetCommandLineA@0
WaitForSingleObject@8
CloseHandle@4
ExitProcess@4
D
printf 'ExitWindowsEx@8\n' >> "$tmp/user32.def"
printf 'ShellExecuteExA@4\n' >> "$tmp/shell32.def"
for dll in kernel32 user32 shell32; do
  llvm-dlltool -m i386 -k -d "$tmp/$dll.def" -l "$tmp/$dll.lib"
done
clang --target=i686-pc-windows-msvc -march=i486 -Os -ffreestanding -fno-builtin \
  -fno-stack-protector -fno-asynchronous-unwind-tables -c "$here/kioskwait.c" -o "$tmp/kioskwait.obj"
lld-link /nodefaultlib /entry:kioskwait_start /subsystem:windows,4.0 /fixed /base:0x400000 \
  /filealign:512 /opt:ref /Brepro /out:"$tmp/KIOSKWAIT.EXE" \
  "$tmp/kioskwait.obj" "$tmp/kernel32.lib" "$tmp/user32.lib" "$tmp/shell32.lib"
python3 - "$tmp/KIOSKWAIT.EXE" "$out" <<'PY'
import sys
data = open(sys.argv[1], 'rb').read()
rows = []
for i in range(0, len(data), 12):
    rows.append("    " + ", ".join("0x%02X" % b for b in data[i:i+12]))
open(sys.argv[2], 'w', newline='\n').write(
"""#ifndef DOSBOX_KIOSK_KIOSKWAIT_BIN_H
#define DOSBOX_KIOSK_KIOSKWAIT_BIN_H

#include <cstdint>
#include <cstddef>

#if defined(C_KIOSK)

// ============================================================================
// KIOSKWAIT.EXE - Win32 helper that runs a program, waits for it to exit and then shuts
// Windows 9x down (APM power-off, trapped by the kiosk). Generated from
// contrib/kiosk/tools/kioskwait/kioskwait.c by build.sh: do not edit by hand.
// ============================================================================

static constexpr size_t KIOSKWAIT_EXE_SIZE = %d;
static constexpr uint8_t KIOSKWAIT_EXE_BYTES[KIOSKWAIT_EXE_SIZE] = {
%s
};

#endif // defined(C_KIOSK)

#endif // DOSBOX_KIOSK_KIOSKWAIT_BIN_H
""" % (len(data), ",\n".join(rows)))
print("KIOSKWAIT.EXE", len(data), "bytes")
PY
