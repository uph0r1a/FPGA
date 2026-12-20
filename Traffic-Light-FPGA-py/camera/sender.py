#!/usr/bin/env python3
"""
CAMERA PROGRAM: watches the camera and tells the FPGA which road is busy.

How it works, step by step (this is repeated for every camera picture):
  1. Take a picture from the camera.
  2. Find which pixels MOVED since the earlier pictures (OpenCV "background subtraction").
  3. Cut the picture in two halves:  LEFT half = North-South road,  RIGHT half = East-West road.
  4. For each half, work out what fraction of its pixels are moving.
  5. Every half second: average those fractions. If the average is above THRESHOLD, the road is "busy".
  6. Send ONE byte to the FPGA:   bit 1 = North-South busy,   bit 0 = East-West busy.

How to run it:
    python camera/sender.py --dry-run                           just print what the camera sees (no board)
    python camera/sender.py --port socket://localhost:7777      send to the virtual board
    python camera/sender.py --port COM5                         send to the real board (Linux: /dev/ttyUSB1)
    python camera/sender.py --video test.avi --port ...         use a video file instead of the camera
Press  q  in the camera window (or Ctrl+C in the terminal) to stop.
"""

import argparse
import os
import time

import cv2      # OpenCV: reads the camera and finds the moving pixels
import serial   # pyserial: sends the byte over the serial port


# ---------------------------------------------------------------------------------
# Settings you may want to change
# ---------------------------------------------------------------------------------
BUSY_THRESHOLD = 0.01              # a road is busy if more than 1 % of its half of the picture is moving
SECONDS_BETWEEN_BYTES = 0.5        # how often a byte is sent to the FPGA
PICTURES_TO_LEARN_BACKGROUND = 30  # at the start the camera only learns the empty scene; nothing is sent yet


# ---------------------------------------------------------------------------------
# Small functions, each doing one simple thing
# ---------------------------------------------------------------------------------
def read_command_line():
    """Reads the options typed after 'python camera/sender.py'."""
    parser = argparse.ArgumentParser(description="Camera program for the traffic light")
    parser.add_argument("--port", help="serial port: COM5, /dev/ttyUSB1 or socket://localhost:7777")
    parser.add_argument("--dry-run", action="store_true", help="do not send anything, only print")
    parser.add_argument("--video", help="use this video file instead of the camera")
    parser.add_argument("--no-window", action="store_true", help="do not show the camera window")
    parser.add_argument("--threshold", type=float, default=BUSY_THRESHOLD, help="how much movement means busy (0.01 = 1 percent)")
    options = parser.parse_args()
    if options.dry_run == False and options.port is None:
        parser.error("please give --port, or use --dry-run")
    return options


def open_serial_port(options):
    """Opens the serial port (115200 baud). Returns None in dry-run mode."""
    if options.dry_run:
        return None
    return serial.serial_for_url(options.port, baudrate=115200)


def open_video_source(options):
    """Opens the video file if one was given, otherwise camera number 0."""
    if options.video is not None:
        video_source = cv2.VideoCapture(options.video)
    else:
        video_source = cv2.VideoCapture(0)
    if video_source.isOpened() == False:
        raise SystemExit("Could not open the camera or the video file.")
    return video_source


def fraction_of_pixels_moving(moving_pixels_picture):
    """The picture is black (still) and white (moving). Returns the fraction that is white, from 0.0 to 1.0."""
    white_pixels = cv2.countNonZero(moving_pixels_picture)
    all_pixels = moving_pixels_picture.size
    return white_pixels / all_pixels


def split_into_left_and_right(picture):
    """Cuts a picture in two halves. Left = North-South road, right = East-West road."""
    middle_column = picture.shape[1] // 2
    left_half = picture[:, :middle_column]
    right_half = picture[:, middle_column:]
    return left_half, right_half


def make_byte(ns_is_busy, ew_is_busy):
    """Packs the two answers into one byte:  bit 1 = NS busy,  bit 0 = EW busy.  The result is 0, 1, 2 or 3."""
    byte_value = 0
    if ns_is_busy:
        byte_value = byte_value + 2
    if ew_is_busy:
        byte_value = byte_value + 1
    return byte_value


def send_byte(serial_port, byte_value, ns_is_busy, ew_is_busy):
    """Sends the byte to the FPGA, or just prints it in dry-run mode."""
    if serial_port is None:
        print(f"NS busy = {int(ns_is_busy)}   EW busy = {int(ew_is_busy)}   byte = 0x{byte_value:02X}", flush=True)
    else:
        serial_port.write(bytes([byte_value]))


def show_window_and_check_for_quit(moving_pixels_picture, options):
    """Shows what the camera sees as moving. Returns True if the user pressed q.
    Without a window, it waits a moment instead, so a video plays at about normal speed."""
    if options.no_window:
        time.sleep(0.05)
        return False
    cv2.imshow("moving pixels (left = NS road, right = EW road)", moving_pixels_picture)
    key_pressed = cv2.waitKey(30) & 0xFF
    return key_pressed == ord("q")


# ---------------------------------------------------------------------------------
# The main program
# ---------------------------------------------------------------------------------
def main():
    options = read_command_line()
    serial_port = open_serial_port(options)
    video_source = open_video_source(options)
    background_remover = cv2.createBackgroundSubtractorMOG2()   # learns the empty scene, then marks what moves

    pictures_taken = 0
    time_of_last_byte = 0.0
    # We add up the readings and divide at the end, to get the average over half a second.
    ns_total = 0.0
    ew_total = 0.0
    readings_added = 0

    try:
        while True:
            # Steps 1 and 2: get a picture, find the moving pixels.
            got_picture, picture = video_source.read()
            if got_picture == False:
                break                                   # a video file ended
            moving_pixels_picture = background_remover.apply(picture)
            pictures_taken = pictures_taken + 1

            # While the camera is still learning the empty scene, every pixel looks "moving". Ignore those pictures.
            still_learning = pictures_taken <= PICTURES_TO_LEARN_BACKGROUND

            if still_learning == False:
                # Steps 3 and 4: measure movement in each half.
                left_half, right_half = split_into_left_and_right(moving_pixels_picture)
                ns_total = ns_total + fraction_of_pixels_moving(left_half)
                ew_total = ew_total + fraction_of_pixels_moving(right_half)
                readings_added = readings_added + 1

                # Steps 5 and 6: every half second, decide and send.
                half_second_passed = time.time() - time_of_last_byte >= SECONDS_BETWEEN_BYTES
                if half_second_passed:
                    ns_is_busy = (ns_total / readings_added) > options.threshold
                    ew_is_busy = (ew_total / readings_added) > options.threshold
                    send_byte(serial_port, make_byte(ns_is_busy, ew_is_busy), ns_is_busy, ew_is_busy)
                    time_of_last_byte = time.time()
                    ns_total = 0.0
                    ew_total = 0.0
                    readings_added = 0

            if show_window_and_check_for_quit(moving_pixels_picture, options):
                break
    except KeyboardInterrupt:
        pass                                            # Ctrl+C: just stop

    video_source.release()
    if serial_port is not None:
        serial_port.close()
    os._exit(0)   # leave at once: closing the OpenCV window the normal way can crash on some Linux computers


if __name__ == "__main__":
    main()
