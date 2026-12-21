#!/usr/bin/env python3
"""Send a traffic byte twice per second. Use --fake for keyboard control without OpenCV."""
import argparse
import threading
import time


def level(fraction, thresholds):
    """Count the thresholds reached: 0, 1, 2 or 3."""
    return sum(fraction >= limit for limit in thresholds)


class Traffic:
    def __init__(self):
        self.levels = (0, 0)
        self.night = False
        self.emergency = 'off'
        self.ped_until = 0

    def byte(self):
        ns, ew = self.levels
        value = (ns << 2) | ew  # two bits per road
        if time.monotonic() < self.ped_until:
            value |= 0x10
        if self.night:
            value |= 0x20
        return value | {'off': 0, 'ns': 0x80, 'ew': 0xc0}[self.emergency]

    def command(self, text):
        words = text.lower().split()
        if len(words) == 2 and all(n in ('0', '1', '2', '3') for n in words):
            self.levels = tuple(map(int, words))
        elif words == ['ped']:
            self.ped_until = time.monotonic() + 1.2
        elif words in (['night', 'on'], ['night', 'off']):
            self.night = words[1] == 'on'
        elif text in ('em ns', 'em ew', 'em off'):
            self.emergency = words[1]
        else:
            print('Use: 3 1 | ped | night on/off | em ns/ew/off | q')


def keyboard(traffic, done):
    print('Type NS EW levels (e.g. 3 1), ped, night on/off, em ns/ew/off, or q.')
    try:
        while not done.is_set():
            text = input().strip().lower()
            if text in ('q', 'quit'):
                break
            traffic.command(text)
    except EOFError:
        pass
    finally:
        done.set()


def camera(options, traffic, send):
    import cv2
    video = cv2.VideoCapture(options.video or 0)
    if not video.isOpened():
        raise SystemExit('Could not open camera or video')
    background = cv2.createBackgroundSubtractorMOG2(detectShadows=False)
    fps = video.get(cv2.CAP_PROP_FPS) or 30
    start = time.monotonic()
    frames = samples = 0
    left = right = 0
    last_send = start
    try:
        while True:
            ok, picture = video.read()
            if not ok:
                break
            mask = background.apply(picture)
            frames += 1
            # First learn the empty scene. Then average motion over half a second.
            if frames > 30:
                middle = mask.shape[1] // 2
                left += mask[:, :middle].mean() / 255
                right += mask[:, middle:].mean() / 255
                samples += 1
                if time.monotonic() - last_send >= 0.5:
                    traffic.levels = (level(left / samples, options.thresholds),
                                      level(right / samples, options.thresholds))
                    send()
                    left = right = samples = 0
                    last_send = time.monotonic()
            if not options.no_window:
                cv2.imshow('Motion: NS | EW', mask)
                key = cv2.waitKey(1) & 255
                if key == ord('q'):
                    break
                shortcuts = {'p': 'ped', 'n': 'night off' if traffic.night else 'night on',
                             '1': 'em ns', '2': 'em ew', '0': 'em off'}
                if chr(key) in shortcuts:
                    traffic.command(shortcuts[chr(key)])
            if options.video:
                time.sleep(max(0, start + frames / fps - time.monotonic()))
    finally:
        video.release()
        if not options.no_window:
            cv2.destroyAllWindows()


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    destination = parser.add_mutually_exclusive_group(required=True)
    destination.add_argument('--port', help='COM5, /dev/ttyUSB1 or socket://localhost:7777')
    destination.add_argument('--dry-run', action='store_true', help='print instead of sending')
    source = parser.add_mutually_exclusive_group()
    source.add_argument('--fake', action='store_true', help='type levels instead of using a camera')
    source.add_argument('--video', help='use a video file')
    parser.add_argument('--no-window', action='store_true')
    parser.add_argument('--thresholds', type=float, nargs=3, default=[0.01, 0.04, 0.10])
    parser.add_argument('--threshold', type=float, help='override the first motion threshold')
    parser.add_argument('--baud', type=int, default=115200)
    options = parser.parse_args()
    if options.threshold is not None:
        options.thresholds[0] = options.threshold
    low, medium, high = options.thresholds
    if not 0 < low < medium < high <= 1:
        parser.error('Use three increasing fractions between 0 and 1')

    traffic = Traffic()
    port = None
    if options.port:
        import serial
        port = serial.serial_for_url(options.port, baudrate=options.baud)

    def send():
        value = traffic.byte()
        if port is None:
            print(f'NS {(value >> 2) & 3}  EW {value & 3}  byte 0x{value:02X}', flush=True)
        else:
            port.write(bytes([value]))

    try:
        if options.fake:
            done = threading.Event()
            threading.Thread(target=keyboard, args=(traffic, done), daemon=True).start()
            while not done.is_set():
                send()
                done.wait(0.5)
        else:
            camera(options, traffic, send)
    except KeyboardInterrupt:
        pass
    finally:
        if port is not None:
            port.close()


if __name__ == '__main__':
    main()
