#include "seekwave.h"

#include <stdlib.h>
#include <string.h>

#include "lvgl/src/misc/cache/instance/lv_image_cache.h"
#include "lvgl/src/misc/lv_area_private.h"

// Sub-pixel units: every height in here is in 1/256ths of a pixel.
#define SUB 256

void seekwave_box(const lv_area_t *track, int spill, lv_area_t *out) {
	if (spill < 0) spill = 0;
	if (spill > SEEKWAVE_SPILL_MAX) spill = SEEKWAVE_SPILL_MAX;
	*out = *track;
	out->y1 -= spill;
	out->y2 += spill;
}

void seekwave_resample(const uint8_t *cols, int n, uint8_t *out, int w) {
	if (!cols || !out || n < 1 || w < 1) return;
	// In units of 1/(n*w) of the track: pixel x is [x*n, (x+1)*n), column j
	// is [j*w, (j+1)*w). Every pixel is n units wide, so the weights of the
	// columns under it add up to n.
	for (int x = 0; x < w; x++) {
		int64_t lo = (int64_t)x * n, hi = lo + n;
		int j = (int)(lo / w);
		uint64_t sum = 0;
		for (; j < n && (int64_t)j * w < hi; j++) {
			int64_t a = (int64_t)j * w, b = a + w;
			int64_t overlap = (b < hi ? b : hi) - (a > lo ? a : lo);
			if (overlap > 0) sum += (uint64_t)overlap * cols[j];
		}
		out[x] = (uint8_t)((sum + (uint64_t)n / 2) / (uint64_t)n);
	}
}

int32_t seekwave_half(uint8_t value, int h) {
	if (h < 1) return 0;
	int32_t reach = (int32_t)h * SUB / 2; // the whole box, centred
	int32_t floor = SEEKWAVE_MIN_HALF < reach ? SEEKWAVE_MIN_HALF : reach;
	return floor + (int32_t)value * (reach - floor) / 255;
}

void seekwave_render(uint8_t *mask, int w, int h, const uint8_t *px) {
	if (!mask || !px || w < 1 || h < 1) return;
	const int32_t centre = (int32_t)h * SUB / 2;
	for (int x = 0; x < w; x++) {
		int32_t half = seekwave_half(px[x], h);
		int32_t top = centre - half, bottom = centre + half;
		for (int y = 0; y < h; y++) {
			int32_t lo = y * SUB, hi = lo + SUB;
			int32_t cov = (hi < bottom ? hi : bottom) - (lo > top ? lo : top);
			if (cov < 0) cov = 0;
			if (cov > SUB) cov = SUB;
			mask[(size_t)y * w + x] = (uint8_t)((cov * 255 + SUB / 2) / SUB);
		}
	}
}

int32_t seekwave_progress_x(const lv_area_t *track, int32_t value, int32_t min, int32_t max) {
	int32_t span = max - min;
	if (span <= 0) return track->x1;
	int32_t v = value - min;
	if (v < 0) v = 0;
	if (v > span) v = span;
	return track->x1 + (int32_t)((int64_t)lv_area_get_width(track) * v / span);
}

void seekwave_reset(seekwave_t *sw) {
	if (sw) sw->valid = false;
}

bool seekwave_prepare(seekwave_t *sw, const uint8_t *cols, int n, int w, int h) {
	if (!sw || !cols || n < 1 || w < 1 || h < 1) return false;
	if (n > SEEKWAVE_MAX_COLS) n = SEEKWAVE_MAX_COLS;
	if (sw->valid && sw->w == w && sw->h == h && sw->n == n && memcmp(sw->cols, cols, (size_t)n) == 0) {
		return true;
	}

	// Whatever LVGL kept of the previous picture is about to be wrong.
	if (sw->valid) lv_image_cache_drop(&sw->img);
	sw->valid = false;

	size_t need = (size_t)w * (size_t)h;
	if (need > sw->mask_cap) {
		uint8_t *grown = realloc(sw->mask, need);
		if (!grown) return false;
		sw->mask = grown;
		sw->mask_cap = need;
	}
	uint8_t *px = malloc((size_t)w);
	if (!px) return false;
	seekwave_resample(cols, n, px, w);
	seekwave_render(sw->mask, w, h, px);
	free(px);

	memcpy(sw->cols, cols, (size_t)n);
	sw->n = n;
	sw->w = w;
	sw->h = h;
	memset(&sw->img, 0, sizeof(sw->img));
	sw->img.header.magic = LV_IMAGE_HEADER_MAGIC;
	sw->img.header.cf = LV_COLOR_FORMAT_A8;
	sw->img.header.w = (uint32_t)w;
	sw->img.header.h = (uint32_t)h;
	sw->img.header.stride = (uint32_t)w;
	sw->img.data_size = (uint32_t)need;
	sw->img.data = sw->mask;
	sw->valid = true;
	return true;
}

// The mask over `box`, in `color` at `opa`, only where it falls inside
// `x1..x2`.
static void blit(lv_layer_t *layer, const seekwave_t *sw, const lv_area_t *box, int32_t x1, int32_t x2,
				 lv_color_t color, lv_opa_t opa) {
	if (x1 > x2 || opa <= LV_OPA_MIN) return;
	lv_area_t keep = layer->_clip_area;
	lv_area_t part = {x1, box->y1, x2, box->y2};
	lv_area_t clip;
	if (!lv_area_intersect(&clip, &part, &keep)) return;

	lv_draw_image_dsc_t dsc;
	lv_draw_image_dsc_init(&dsc);
	dsc.src = &sw->img;
	dsc.recolor = color; // an A8 image is drawn in its recolour
	dsc.recolor_opa = LV_OPA_COVER;
	dsc.opa = opa;
	// A draw task keeps the clip area it was added under, so narrowing the
	// layer's for this one call and putting it back is enough.
	layer->_clip_area = clip;
	lv_draw_image(layer, &dsc, box);
	layer->_clip_area = keep;
}

static void fill(lv_layer_t *layer, const lv_area_t *area, lv_color_t color, lv_opa_t opa, int32_t radius) {
	if (opa <= LV_OPA_MIN || area->x1 > area->x2 || area->y1 > area->y2) return;
	lv_draw_rect_dsc_t dsc;
	lv_draw_rect_dsc_init(&dsc);
	dsc.bg_color = color;
	dsc.bg_opa = opa;
	dsc.radius = radius;
	lv_draw_rect(layer, &dsc, area);
}

void seekwave_draw(lv_layer_t *layer, const seekwave_t *sw, const lv_area_t *box, int32_t progress_x,
				   lv_color_t played, lv_color_t rest, lv_opa_t rest_opa) {
	if (!layer || !sw || !sw->valid || !box) return;
	if (lv_area_get_width(box) != sw->w || lv_area_get_height(box) != sw->h) return;

	blit(layer, sw, box, box->x1, progress_x - 1, played, LV_OPA_COVER);
	blit(layer, sw, box, progress_x, box->x2, rest, rest_opa);

	lv_area_t head = {progress_x - SEEKWAVE_HEAD_W / 2, box->y1,
					  progress_x - SEEKWAVE_HEAD_W / 2 + SEEKWAVE_HEAD_W - 1, box->y2};
	if (head.x1 < box->x1) {
		head.x1 = box->x1;
		head.x2 = box->x1 + SEEKWAVE_HEAD_W - 1;
	}
	if (head.x2 > box->x2) {
		head.x2 = box->x2;
		head.x1 = box->x2 - SEEKWAVE_HEAD_W + 1;
	}
	fill(layer, &head, played, LV_OPA_COVER, 1);
}
