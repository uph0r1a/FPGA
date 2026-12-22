#!/usr/bin/env python3
"""
THE CAMERA PROGRAM: looks at a camera (or a video, or your keyboard) and sends one byte, twice a second,
to the traffic-light chip. The chip alone decides what the lights do; this program only reports how busy
each road is.

    python camera/sender.py --port socket://localhost:7777          laptop camera  ->  virtual board
    python camera/sender.py --video test.avi --port socket://localhost:7777    a video file instead of the camera
    python camera/sender.py --fake --port socket://localhost:7777   no camera: type the levels on the keyboard
    python camera/sender.py --dry-run                               camera, but only PRINT the bytes (nothing is sent)
    python camera/sender.py --fake --dry-run                        keyboard and print: needs no OpenCV, no virtual board

How the camera part works, in five steps:
    1. The picture is split into a LEFT half (= the North-South road) and a RIGHT half (= the East-West road).
    2. OpenCV's background remover marks every pixel that CHANGED compared to the empty scene ("moving pixels").
    3. For each half we take the fraction of moving pixels (0.0 = nothing moves, 1.0 = everything moves).
    4. The fractions are averaged over half a second, so one flicker does not matter.
    5. Each fraction is turned into a level 0 to 3 by comparing it to three thresholds (see --thresholds),
       and protocol.py packs both levels (plus the special-mode flags) into one byte.

The window keys (camera or video mode):  q quit | p pedestrian button | n night mode on/off | 1 emergency NS | 2 emergency EW | 0 emergency off
The keyboard commands (--fake mode):     3 1 (NS level 3, EW level 1) | ped | night on / night off | em ns / em ew / em off | q
"""
import argparse
import sys
import threading
import time
from pathlib import Path

# protocol.py lives one folder up (in the project folder), next to README.md. Make it importable.
sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import protocol  # noqa: E402  (this import has to come after the line above)

# ---------------------------------------------------------------------------------------------
# Settings you may want to change
# ---------------------------------------------------------------------------------------------
SEND_EVERY_SECONDS = 0.5              # one byte every half second; the chip's watchdog waits 3 s for the next one
FRAMES_TO_LEARN_BACKGROUND = 30       # at the start the picture must be EMPTY: the first 30 frames teach the "empty scene"
DEFAULT_THRESHOLDS = [0.01, 0.04, 0.10]   # fraction of moving pixels that makes level 1, 2 and 3
PEDESTRIAN_PULSE_SECONDS = 1.2        # a "ped" press keeps the pedestrian bit set this long, so at least two
                                      # bytes (sent 0.5 s apart) carry it and the chip surely sees it


# ---------------------------------------------------------------------------------------------
# Part 1: from "how much moves" to a level
# ---------------------------------------------------------------------------------------------
def level_from_motion(fraction, thresholds):
    """Counts how many thresholds the motion reached: 0, 1, 2 or 3.
    Example with thresholds [0.01, 0.04, 0.10]: 0.005 -> 0, 0.02 -> 1, 0.05 -> 2, 0.30 -> 3."""
    return sum(fraction >= threshold for threshold in thresholds)


# ---------------------------------------------------------------------------------------------
# Part 2: everything that goes into the next byte
# ---------------------------------------------------------------------------------------------
class TrafficState:
    """Remembers what the next byte must say: the two levels and the three special modes."""

    def __init__(self):
        self.ns_level = 0
        self.ew_level = 0
        self.night = False
        self.emergency = "off"              # "off", "ns" or "ew"
        self.pedestrian_until = 0.0         # time (time.monotonic) until which the pedestrian bit stays set

    def build_byte(self):
        pedestrian_pressed = time.monotonic() < self.pedestrian_until
        return protocol.make_byte(self.ns_level, self.ew_level, pedestrian_pressed, self.night, self.emergency)

    def apply_command(self, text):
        """Understands the keyboard commands (and the window keys, which are turned into the same commands)."""
        words = text.lower().split()
        if len(words) == 2 and all(word in ("0", "1", "2", "3") for word in words):
            self.ns_level, self.ew_level = int(words[0]), int(words[1])
        elif words == ["ped"]:
            self.pedestrian_until = time.monotonic() + PEDESTRIAN_PULSE_SECONDS
        elif words in (["night", "on"], ["night", "off"]):
            self.night = words[1] == "on"
        elif len(words) == 2 and words[0] == "em" and words[1] in protocol.EMERGENCY_CHOICES:
            self.emergency = words[1]
        else:
            print("Use: 3 1 | ped | night on/off | em ns/ew/off | q")


# ---------------------------------------------------------------------------------------------
# Part 3: the keyboard (--fake)
# ---------------------------------------------------------------------------------------------
def keyboard_loop(state, stop):
    """Runs in its own thread: reads typed lines until 'q' or the end of the input, then sets `stop`."""
    print("Type NS EW levels (e.g. 3 1), ped, night on/off, em ns/ew/off, or q.")
    try:
        while not stop.is_set():
            text = input().strip().lower()
            if text in ("q", "quit"):
                break
            state.apply_command(text)
    except EOFError:
        pass                                # input ended (for example a pipe): just stop
    finally:
        stop.set()


# ---------------------------------------------------------------------------------------------
# Part 4: the camera or video
# ---------------------------------------------------------------------------------------------
class MotionAverager:
    """Adds up the moving-pixel fractions of both halves and gives the average when asked."""

    def __init__(self):
        self.reset()

    def reset(self):
        self.left_total = 0.0
        self.right_total = 0.0
        self.pictures = 0

    def add(self, mask):
        """`mask` is the black-and-white picture from the background remover: 255 = moving, 0 = still."""
        middle = mask.shape[1] // 2                          # shape = (height, width)
        self.left_total += mask[:, :middle].mean() / 255     # .mean()/255 = fraction of white pixels in that half
        self.right_total += mask[:, middle:].mean() / 255
        self.pictures += 1

    def average(self):
        """Returns (left, right) averages since the last reset."""
        return self.left_total / self.pictures, self.right_total / self.pictures


# Window key -> the keyboard command it stands for.
def window_key_to_command(key, night_is_on):
    commands = {"p": "ped", "n": "night off" if night_is_on else "night on",
                "1": "em ns", "2": "em ew", "0": "em off"}
    return commands.get(chr(key))


def camera_loop(options, state, send):
    """Reads pictures from the camera or video and calls send() every half second."""
    import cv2                                               # imported here so --fake works without OpenCV

    video = cv2.VideoCapture(options.video or 0)             # 0 = the first camera. To use another camera, change the 0.
    if not video.isOpened():
        raise SystemExit("Could not open the camera or the video file.")
    # The background remover learns what the EMPTY scene looks like and then reports everything that differs.
    background_remover = cv2.createBackgroundSubtractorMOG2(detectShadows=False)
    pictures_per_second = video.get(cv2.CAP_PROP_FPS) or 30
    averager = MotionAverager()
    start_time = time.monotonic()
    last_send_time = start_time
    picture_count = 0
    try:
        while True:
            got_picture, picture = video.read()
            if not got_picture:                              # the video ended (a camera never ends)
                break
            mask = background_remover.apply(picture)
            picture_count += 1

            # The first pictures only teach the empty scene. After that, measure and send.
            if picture_count > FRAMES_TO_LEARN_BACKGROUND:
                averager.add(mask)
                if time.monotonic() - last_send_time >= SEND_EVERY_SECONDS:
                    left, right = averager.average()
                    state.ns_level = level_from_motion(left, options.thresholds)
                    state.ew_level = level_from_motion(right, options.thresholds)
                    send()
                    averager.reset()
                    last_send_time = time.monotonic()

            if not options.no_window:
                cv2.imshow("Motion: NS (left half) | EW (right half)", mask)
                key = cv2.waitKey(1) & 255                   # 255 = no key was pressed
                if key == ord("q"):
                    break
                command = window_key_to_command(key, state.night)
                if command:
                    state.apply_command(command)

            if options.video:
                # A video file would be read as fast as the computer can. Wait so it plays at normal speed.
                wait = start_time + picture_count / pictures_per_second - time.monotonic()
                time.sleep(max(0, wait))
    finally:
        video.release()
        if not options.no_window:
            cv2.destroyAllWindows()


# ---------------------------------------------------------------------------------------------
# Part 5: the command line, and sending
# ---------------------------------------------------------------------------------------------
def read_options():
    parser = argparse.ArgumentParser(description="Camera program for the traffic-light chip.", allow_abbrev=False)
    where = parser.add_mutually_exclusive_group(required=True)
    where.add_argument("--port", help="where to send the bytes, e.g. socket://localhost:7777 (the virtual board)")
    where.add_argument("--dry-run", action="store_true", help="print the bytes instead of sending them")
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--fake", action="store_true", help="type the levels on the keyboard instead of using a camera")
    source.add_argument("--video", help="use a video file instead of the camera")
    parser.add_argument("--no-window", action="store_true", help="do not show the motion picture")
    parser.add_argument("--thresholds", type=float, nargs=3, default=list(DEFAULT_THRESHOLDS),
                        metavar=("LOW", "MEDIUM", "HIGH"), help="motion fractions for level 1, 2 and 3 (default: 0.01 0.04 0.10)")
    parser.add_argument("--threshold", type=float, help="shortcut: change only the first (most sensitive) threshold")
    parser.add_argument("--baud", type=int, default=115200, help="serial speed (leave it at 115200)")
    options = parser.parse_args()

    if options.threshold is not None:
        options.thresholds[0] = options.threshold
    low, medium, high = options.thresholds
    if not 0 < low < medium < high <= 1:
        parser.error("the three thresholds must be increasing fractions between 0 and 1")
    return options


def main():
    options = read_options()
    state = TrafficState()

    # Open the connection (not with --dry-run). pyserial understands "socket://host:port" as well as real serial ports.
    port = None
    if options.port:
        import serial
        try:
            port = serial.serial_for_url(options.port, baudrate=options.baud)
        except serial.SerialException as problem:
            raise SystemExit(f"Could not open {options.port}: {problem}\n"
                             "Is the virtual board running?  (python3 virtual_board/virtual_board.py)")

    def send():
        """Sends the current state as one byte (or prints it with --dry-run)."""
        value = state.build_byte()
        if port is None:
            print(f"NS {state.ns_level}  EW {state.ew_level}  byte 0x{value:02X}", flush=True)
        else:
            port.write(bytes([value]))

    try:
        if options.fake:
            stop = threading.Event()
            threading.Thread(target=keyboard_loop, args=(state, stop), daemon=True).start()
            while not stop.is_set():
                send()
                stop.wait(SEND_EVERY_SECONDS)                # sleep, but wake up at once when 'q' was typed
        else:
            camera_loop(options, state, send)
    except KeyboardInterrupt:
        pass                                                  # Ctrl+C is the normal way to stop
    finally:
        if port is not None:
            port.close()


if __name__ == "__main__":
    main()
