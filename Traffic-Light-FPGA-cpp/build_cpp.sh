#!/bin/bash
# Builds all C++ programs of the project:
#   camera/bin/          sender, tune_thresholds, make_synthetic_video, test_sender, capture_trace   (need OpenCV)
#   virtual_board/bin/   virtual_board, test_e2e                                                     (no OpenCV)
# Needs: g++ and cmake; the camera programs also need the OpenCV development files.
#   Ubuntu/Debian:  sudo apt install g++ cmake libopencv-dev
#   Arch Linux:     sudo pacman -S gcc cmake opencv
# (virtual_board also needs verilator 5 when it RUNS, to simulate the chip.)
cd "$(dirname "$0")" || exit 1

build_one() {   # build_one <folder> <what it needs if cmake fails>
    cmake -S "$1" -B "$1/build" -DCMAKE_BUILD_TYPE=Release > "$1/build.log" 2>&1 \
      || { echo "cmake failed in $1 ($2). See $1/build.log"; tail -15 "$1/build.log"; exit 1; }
    cmake --build "$1/build" -j "$(nproc 2>/dev/null || sysctl -n hw.ncpu 2>/dev/null || echo 2)" >> "$1/build.log" 2>&1 \
      || { echo "build failed in $1. See $1/build.log"; grep -E "error|Error" "$1/build.log" | head -20; exit 1; }
}

build_one virtual_board "is cmake installed?"
build_one camera "is OpenCV installed?"
echo "OK: programs are in camera/bin/ and virtual_board/bin/"
