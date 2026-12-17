#ifndef SEEKWAVE_H
#define SEEKWAVE_H

#include <stdbool.h>
#include <stdint.h>

#include "lvgl/lvgl.h"

// ---------------------------------------------------------------------------
// The progress bar drawn as the shape of the track.
//
// Not a layout of its own, as Waveform is, but a way of painting the bar every
// deck already has: the slider stays exactly where it is, the same size, with
// the same touch area, the same A-B ticks over it and the same drag. Only its
// picture changes -- the track's loudness as one filled outline, mirrored about
// the line the bar used to be, the played part in the bar's played colour and
// the rest in its unplayed one, with a thin playhead where the knob was.
//
// At the finest resolution the panel has:
//   - across, one column per pixel, each the loudness of exactly the stretch
//     of the track under that pixel (resampled from WAVEFORM_DETAIL columns by
//     area, so no column is skipped or counted twice);
//   - up and down, the outline's top and bottom edge are anti-aliased: the
//     half-height is worked out in 1/256ths of a pixel and the edge pixel is
//     drawn at the coverage it has, so the heights are not limited to the
//     handful of whole pixels the bar is tall.
//
// The outline is rendered once into an 8-bit coverage mask (seekwave_t) and
// only rendered again when the shape or the size changes; each frame is the
// mask blitted twice, clipped either side of the playhead, in the two colours.
// That keeps a redraw as cheap as the ordinary bar's on the V1's single core.
//
// The shape may stand a few pixels above and below the slider's own rect, into
// the room its knob already takes when it is drawn (`spill`), so a deck that
// was measured for the ordinary bar fits the waveform without moving anything.
// ---------------------------------------------------------------------------

// The most the shape stands past the track on either side, in pixels. The knob
// grows four pixels past the track on the V1 and nine on the wide panels; the
// spill is never more than that, so the shape stays inside what was drawn
// before.
#define SEEKWAVE_SPILL_MAX 8

// Width of the playhead line.
#define SEEKWAVE_HEAD_W 2

// Half the thickness of the outline where the track is silent, in 1/256ths of
// a pixel: a silent stretch is a thin line, never a hole in the shape. One
// whole pixel either side of the middle, which on an even-height box (the V1's
// is 18) is a crisp two-pixel line rather than a blurred one.
#define SEEKWAVE_MIN_HALF 256

// The most columns seekwave_prepare() takes.
#define SEEKWAVE_MAX_COLS 512

// The area the shape is drawn in: `track` grown by `spill` (clamped to
// 0..SEEKWAVE_SPILL_MAX) above and below.
void seekwave_box(const lv_area_t *track, int spill, lv_area_t *out);

// Resamples `n` loudness columns to `w` pixel columns by area: pixel x is the
// average of the columns under it, each weighted by how much of the pixel it
// covers. Exact in integers. Pure, for tests.
void seekwave_resample(const uint8_t *cols, int n, uint8_t *out, int w);

// Half the height of the outline for loudness `value` (0..255) in a box `h`
// pixels tall, in 1/256ths of a pixel. Pure, for tests.
int32_t seekwave_half(uint8_t value, int h);

// Renders the coverage mask, `w` x `h` bytes row by row, for the per-pixel
// loudness `px` (`w` values): each column is the outline centred on the box's
// middle, its top and bottom pixel at partial coverage. Pure, for tests.
void seekwave_render(uint8_t *mask, int w, int h, const uint8_t *px);

// The x the playhead stands at for a slider at `value` of `min`..`max`, over
// `track` -- the same mapping LVGL uses to turn a press into a value, so the
// playhead lands under the finger.
int32_t seekwave_progress_x(const lv_area_t *track, int32_t value, int32_t min, int32_t max);

// A rendered outline, kept between frames.
typedef struct {
	uint8_t *mask;
	size_t mask_cap;
	int w, h;
	int n;
	uint8_t cols[SEEKWAVE_MAX_COLS];
	bool valid;
	lv_image_dsc_t img;
} seekwave_t;

// Makes `sw` hold the outline of `cols` (`n` of them) at `w` x `h`, rendering
// it again only if any of those changed. False if it cannot (no memory, or a
// size that makes no sense), and then nothing should be drawn from it.
bool seekwave_prepare(seekwave_t *sw, const uint8_t *cols, int n, int w, int h);

// Forgets the outline, so the next seekwave_prepare() renders it again.
void seekwave_reset(seekwave_t *sw);

// Draws the prepared outline into `layer` over `box` (which must be the size
// it was prepared at) and the playhead at `progress_x`. Left of `progress_x`
// it is `played`, the rest `rest` at `rest_opa`.
void seekwave_draw(lv_layer_t *layer, const seekwave_t *sw, const lv_area_t *box, int32_t progress_x,
				   lv_color_t played, lv_color_t rest, lv_opa_t rest_opa);

#endif // SEEKWAVE_H
