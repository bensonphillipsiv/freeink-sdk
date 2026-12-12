/* Compiles the vendored TJpgDec (configured for grayscale output in
 * third_party/tjpgd/tjpgdcnf.h). TJpgDec works entirely inside a
 * caller-provided workspace — no allocation.
 * Patched: R0.03's grayscale output in mcu_output() stores the Y value
 * unclipped in two places: the full-size path (`(uint8_t)*py++`, also feeding
 * the 1/2 and 1/4 averages) and the 1/8 path (`*pix++ = yy`, a block's DC
 * value). With JD_FASTDECODE >= 1 that value is an unclipped int16_t, so values
 * just outside 0..255 wrap (-1 becomes 255, 256 becomes 0) and speck black and
 * white areas, or turn a flat white area black at 1/8. Both stores clip with
 * BYTECLIP(), as the colour output does. With JD_FASTDECODE 0 the patch changes
 * nothing (the IDCT already stores clipped bytes; upstream's DC-only block fill
 * in mcu_load() has its own unclipped cast there, which this build does not
 * use). */
#include "../../third_party/tjpgd/tjpgd.c"
