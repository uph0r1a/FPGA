"""
THE ONE-BYTE MESSAGE between the camera program and the FPGA chip.

Everything the chip needs to know is packed into ONE byte, sent about twice a second:

      bit:   7          6              5       4            3 2          1 0
           +-----------+--------------+-------+------------+------------+------------+
           | emergency | emergency on | night | pedestrian | NS level   | EW level   |
           | vehicle   | EW road (1)  | mode  | button     | (0 to 3)   | (0 to 3)   |
           |           | or NS (0)    |       |            |            |            |
           +-----------+--------------+-------+------------+------------+------------+

  * "level" says how busy a road is: 0 = empty ... 3 = very busy. A busier road gets a longer green.
  * bit 6 only means something together with bit 7. Bit 6 = 1 with bit 7 = 0 is invalid; the chip ignores it.
  * Example: NS level 3, EW level 1 gives binary 0000 1101 = 0x0D.

This file is used by BOTH Python programs, so the layout is written down in exactly one place:
    camera/sender.py             builds the byte from the camera (or keyboard)
    virtual_board/board.py       builds the byte for the buttons on the web page
The chip side of the same layout is src/watchdog.sv. If you change the layout, change it there too
(and in the small decoding function in virtual_board/web/index.html).
"""

# The four flag bits (each one a single bit in the byte).
EMERGENCY_BIT = 0x80      # an emergency vehicle is present
EMERGENCY_EW_BIT = 0x40   # ... and it is on the East-West road (only valid together with EMERGENCY_BIT)
NIGHT_BIT = 0x20          # night mode: flashing yellow
PEDESTRIAN_BIT = 0x10     # a pedestrian pressed the button

NS_LEVEL_SHIFT = 2        # the North-South level sits in bits 3..2
EW_LEVEL_SHIFT = 0        # the East-West level sits in bits 1..0
LEVEL_MASK = 0b11         # two bits: values 0 to 3

EMERGENCY_CHOICES = ("off", "ns", "ew")


def make_byte(ns_level, ew_level, pedestrian=False, night=False, emergency="off"):
    """Packs everything into one byte. `emergency` is "off", "ns" or "ew"."""
    if emergency not in EMERGENCY_CHOICES:
        raise ValueError(f"emergency must be one of {EMERGENCY_CHOICES}, not {emergency!r}")
    value = (ns_level & LEVEL_MASK) << NS_LEVEL_SHIFT
    value |= (ew_level & LEVEL_MASK) << EW_LEVEL_SHIFT
    if pedestrian:
        value |= PEDESTRIAN_BIT
    if night:
        value |= NIGHT_BIT
    if emergency == "ns":
        value |= EMERGENCY_BIT
    elif emergency == "ew":
        value |= EMERGENCY_BIT | EMERGENCY_EW_BIT
    return value


def split_byte(value):
    """The opposite of make_byte: returns a dictionary with the same names. Handy for printing and for tests."""
    if value & EMERGENCY_BIT:
        emergency = "ew" if value & EMERGENCY_EW_BIT else "ns"
    else:
        emergency = "off"
    return {
        "ns_level": (value >> NS_LEVEL_SHIFT) & LEVEL_MASK,
        "ew_level": (value >> EW_LEVEL_SHIFT) & LEVEL_MASK,
        "pedestrian": bool(value & PEDESTRIAN_BIT),
        "night": bool(value & NIGHT_BIT),
        "emergency": emergency,
        # True for the one combination the chip throws away (bit 6 without bit 7).
        "invalid": bool(value & EMERGENCY_EW_BIT) and not value & EMERGENCY_BIT,
    }
