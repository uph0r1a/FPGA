# Ideas and limits

Everything described in the README works and is tested on the virtual board. This list is only for ideas.

## Ideas, from small to big

1. **Tune the camera program on a real recording** of your own set-up (see Step 7 of `GUIDE.md`). This matters more than any code change.
2. **Reconnect automatically:** if the virtual board is restarted while `sender.py` runs, the program has to be restarted too.
3. **Level hold:** keep a level for a second or two before it can change, so the green length does not jump (the C++ sender has `--hold`).
4. **Calibration:** measure an empty scene and a busy scene and choose the thresholds automatically (the C++ sender has `--calibrate`).
5. **Count vehicles** instead of measuring movement (for example with a detection model). Only `sender.py` changes; the chip stays the same.
6. **Show the camera picture on the web page.**
7. **Real hardware:** the chip is ordinary synthesizable SystemVerilog. A board needs a pin file for `Clock`, `Uart_Rx`, the six lamp outputs and `Walk`
   (the lamp outputs are "1 = lit"; many board LEDs are "0 = lit", so they would need inverting).

## Honest limits

- Movement is not traffic: a hand, a shadow or a flickering light counts as movement. Keep the scene calm.
- The level is read once when a green starts, so a car arriving during a green only counts for the next green of that road.
