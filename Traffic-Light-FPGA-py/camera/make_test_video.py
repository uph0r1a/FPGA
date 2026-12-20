#!/usr/bin/env python3
"""
Makes a small test video, so you can try the system without a camera:
    python camera/make_test_video.py        ->  creates test.avi (25 seconds)

 seconds  0 to 10 : a white box moves around in the LEFT half   (North-South is busy)
 seconds 10 to 20 : a white box moves around in the RIGHT half  (East-West is busy)
 seconds 20 to 25 : nothing moves                               (nobody is busy)
"""
import cv2
import numpy as np

PICTURE_WIDTH = 640
PICTURE_HEIGHT = 480
PICTURES_PER_SECOND = 20
TOTAL_SECONDS = 25


def make_empty_picture():
    """A plain grey picture."""
    return np.full((PICTURE_HEIGHT, PICTURE_WIDTH, 3), 90, np.uint8)


def draw_moving_box(picture, picture_number, left_edge_of_half):
    """Draws a white box. It bounces left-right and up-down, so it never stays long on the same spot
    (if it did, the background remover would decide it is part of the background)."""
    sideways_position = abs(((picture_number * 9) % 400) - 200)
    up_down_position = abs(((picture_number * 5) % 240) - 120) * 2
    left = left_edge_of_half + sideways_position
    top = 100 + up_down_position
    cv2.rectangle(picture, (left, top), (left + 100, top + 120), (255, 255, 255), -1)


def main():
    video_file = cv2.VideoWriter("test.avi", cv2.VideoWriter_fourcc(*"MJPG"), PICTURES_PER_SECOND, (PICTURE_WIDTH, PICTURE_HEIGHT))
    for picture_number in range(TOTAL_SECONDS * PICTURES_PER_SECOND):
        seconds = picture_number / PICTURES_PER_SECOND
        picture = make_empty_picture()
        if seconds < 10:
            draw_moving_box(picture, picture_number, left_edge_of_half=20)      # left half
        elif seconds < 20:
            draw_moving_box(picture, picture_number, left_edge_of_half=340)     # right half
        video_file.write(picture)
    video_file.release()
    print("wrote test.avi")


if __name__ == "__main__":
    main()
