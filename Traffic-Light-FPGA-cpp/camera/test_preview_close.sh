#!/usr/bin/env bash
# Closing the preview window with its X button must stop the sender (like pressing q).
# Runs the sender on a generated video inside a virtual screen (Xvfb) with a window manager (openbox), "clicks" X with
# wmctrl -c (the same close request a click sends), and checks that the sender stops by itself and says why.
# Needs: xvfb-run, openbox, wmctrl. Exits 0 with "SKIP" if one is missing.
cd "$(dirname "$0")/.." || exit 1
for tool in xvfb-run openbox wmctrl; do
    command -v $tool >/dev/null || { echo "SKIP: $tool not installed"; exit 0; }
done
[ -x camera/bin/sender ] && [ -x camera/bin/make_synthetic_video ] || { echo "FAIL: build the camera programs first (./build_cpp.sh)"; exit 1; }
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
camera/bin/make_synthetic_video "$tmp/v.avi" >/dev/null 2>&1 || { echo "FAIL: could not make the test video"; exit 1; }
export TMP_DIR=$tmp
xvfb-run -a -s "-screen 0 1280x800x24" bash -c '
    openbox >/dev/null 2>&1 &
    wm=$!
    sleep 1.5
    camera/bin/sender --video "$TMP_DIR/v.avi" --dry-run >"$TMP_DIR/out.txt" 2>&1 &
    pid=$!
    for i in $(seq 1 40); do wmctrl -l | grep -q camera && break; sleep 0.25; done
    sleep 2
    wmctrl -c camera
    for i in $(seq 1 40); do kill -0 $pid 2>/dev/null || break; sleep 0.25; done
    if kill -0 $pid 2>/dev/null; then kill $pid; echo running > "$TMP_DIR/state"; else echo stopped > "$TMP_DIR/state"; fi
    kill $wm 2>/dev/null
' >/dev/null 2>&1
if [ "$(cat "$tmp/state" 2>/dev/null)" = stopped ] && grep -q "Preview window closed" "$tmp/out.txt"; then
    echo "PASS: closing the preview window with X stops the sender"
else
    echo "FAIL: the sender did not stop when the preview window was closed (state: $(cat "$tmp/state" 2>/dev/null))"; tail -3 "$tmp/out.txt" 2>/dev/null; exit 1
fi
