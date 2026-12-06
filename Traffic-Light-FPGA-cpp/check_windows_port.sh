#!/usr/bin/env bash
# Cross-compile check of the camera programs for Windows, on Linux (needs: sudo apt install g++-mingw-w64-x86-64-posix).
# Compiles every camera source with the MinGW Windows compiler (syntax and warnings only, against the Linux OpenCV headers) and
# links the Windows serial/socket self-test without OpenCV. It does NOT run anything: running needs Windows (see docs/WINDOWS.md).
cd "$(dirname "$0")" || exit 1
CXX=x86_64-w64-mingw32-g++-posix
command -v $CXX >/dev/null || { echo "SKIP: $CXX not installed (sudo apt install g++-mingw-w64-x86-64-posix)"; exit 0; }
inc=$(pkg-config --cflags-only-I opencv4 2>/dev/null || echo "-I/usr/include/opencv4")
fail=0
for f in serial_port camera_common sender test_sender tune_thresholds make_synthetic_video synthetic_video windows_smoke_test; do
    if out=$($CXX -std=c++17 -Wall -Wextra -fsyntax-only $inc -Icamera camera/$f.cpp 2>&1) && [ -z "$out" ]; then
        echo "PASS: camera/$f.cpp compiles for Windows"
    else
        echo "FAIL: camera/$f.cpp for Windows"; echo "$out" | head -8; fail=1
    fi
done
tmp=$(mktemp -d)
if $CXX -std=c++17 -O1 -static -pthread -Icamera camera/windows_smoke_test.cpp camera/serial_port.cpp -o "$tmp/smoke.exe" -lws2_32 -ladvapi32 2>"$tmp/err"; then
    echo "PASS: windows_smoke_test.exe links (not run)"
else
    echo "FAIL: windows_smoke_test.exe does not link"; head -8 "$tmp/err"; fail=1
fi
rm -rf "$tmp"
if [ "$fail" = 0 ]; then echo "ALL OK"; else echo "SOME FAILED"; exit 1; fi
