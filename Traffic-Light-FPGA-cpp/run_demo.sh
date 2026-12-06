#!/bin/bash
# One command for the presentation: starts the virtual board, opens its web page, and runs the sender into it.
#     ./run_demo.sh                 laptop camera (window shows what the camera sees)
#     ./run_demo.sh fake            no camera: type levels like "3 1" + Enter
#     ./run_demo.sh video           a generated test video with known traffic (no camera needed)
#     ./run_demo.sh video clip.avi  your own video file
#     ./run_demo.sh modes           scripted tour of pedestrian button, emergency vehicle and night mode (no camera)
# Ctrl+C (or closing the preview window with q) stops everything. Needs ./build_cpp.sh to have been run, and verilator 5.
cd "$(dirname "$0")" || exit 1
mode="${1:-camera}"
for program in virtual_board/bin/virtual_board camera/bin/sender; do
    [ -x "$program" ] || { echo "$program is missing. Run ./build_cpp.sh first."; exit 1; }
done

if (exec 3<>/dev/tcp/127.0.0.1/7777) 2>/dev/null; then
    echo "Port 7777 is already in use (another virtual board still running?). Stop it first, then run this again."
    exit 1
fi

virtual_board/bin/virtual_board --open &
board_pid=$!
trap 'kill $board_pid 2>/dev/null; wait $board_pid 2>/dev/null' EXIT INT TERM

echo "Waiting for the virtual board (the first start compiles the chip, up to a minute)..."
for _ in $(seq 1 240); do
    (exec 3<>/dev/tcp/127.0.0.1/7777) 2>/dev/null && break
    kill -0 $board_pid 2>/dev/null || { echo "The virtual board stopped. See the messages above."; exit 1; }
    sleep 0.5
done

port="socket://localhost:7777"
case "$mode" in
    camera) camera/bin/sender --port "$port" --hold 1.5 ;;
    fake)   camera/bin/sender --port "$port" --fake ;;
    video)
        video="$2"
        if [ -z "$video" ]; then
            video=sim/demo_video.avi
            mkdir -p sim
            camera/bin/make_synthetic_video "$video" > /dev/null
        fi
        camera/bin/sender --port "$port" --video "$video" --hold 1.5 ;;
    modes)
        # A scripted tour (about 65 s), then you can keep typing commands yourself.
        echo "Scripted tour: busy NS, pedestrian button, emergency on EW, night mode, back to day."
        {
            echo "3 1"; sleep 12
            echo "ped"; sleep 14
            echo "em ew"; sleep 12
            echo "em off"; sleep 6
            echo "night on"; sleep 12
            echo "night off"; sleep 8
            echo "1 3"
            cat
        } | camera/bin/sender --port "$port" --fake ;;
    *) echo "Usage: ./run_demo.sh [camera | fake | video [file] | modes]"; exit 2 ;;
esac
