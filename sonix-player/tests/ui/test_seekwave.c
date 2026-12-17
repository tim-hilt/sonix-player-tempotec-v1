/* The progress bar drawn as the shape of the track, on the real LVGL
 * renderer: the per-pixel resampling, the anti-aliased outline, the playhead
 * mapping, and a slider whose own drawing is replaced by the waveform through
 * a pre-process DRAW_MAIN handler, exactly as the player wires it.
 * SEEKWAVE_PPM=<path> writes the rendered frame out for a look. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "src/gui/nowplaying/seekwave.h"

lv_font_t font_ui_14;

#define W 240
#define H 64
#define COLS 240 /* WAVEFORM_DETAIL */

static uint8_t cols[COLS];
static seekwave_t shape;

static void check_resample(void) {
	uint8_t in[COLS], out[1024];

	/* Flat in, flat out, at any width. */
	memset(in, 137, sizeof(in));
	for (int w = 1; w <= 1024; w += 37) {
		seekwave_resample(in, COLS, out, w);
		for (int x = 0; x < w; x++)
			assert(out[x] == 137);
	}

	/* The same width is the columns themselves. */
	for (int i = 0; i < COLS; i++)
		in[i] = (uint8_t)(i * 7 + 3);
	seekwave_resample(in, COLS, out, COLS);
	assert(memcmp(in, out, COLS) == 0);

	/* Half the width is the mean of each pair. */
	seekwave_resample(in, COLS, out, COLS / 2);
	for (int x = 0; x < COLS / 2; x++)
		assert(out[x] == (uint8_t)((in[2 * x] + in[2 * x + 1] + 1) / 2));

	/* The V1's 216-pixel bar: nothing lost, nothing counted twice -- the
	 * pixels average to the columns' average. */
	uint32_t sum_in = 0, sum_out = 0;
	for (int i = 0; i < COLS; i++)
		sum_in += in[i];
	seekwave_resample(in, COLS, out, 216);
	for (int x = 0; x < 216; x++)
		sum_out += out[x];
	double mean_in = sum_in / (double)COLS, mean_out = sum_out / 216.0;
	assert(mean_out > mean_in - 0.6 && mean_out < mean_in + 0.6);

	/* A single loud column shows up under the pixel that covers it. */
	memset(in, 0, sizeof(in));
	in[120] = 255;
	seekwave_resample(in, COLS, out, 216);
	int lit = 0;
	for (int x = 0; x < 216; x++)
		if (out[x]) lit++;
	assert(lit >= 1 && lit <= 2 && out[108] > 0);
}

static void check_outline(int h) {
	/* Heights grow with loudness, start at the floor and end at the box. */
	assert(seekwave_half(0, h) == (SEEKWAVE_MIN_HALF < h * 128 ? SEEKWAVE_MIN_HALF : h * 128));
	assert(seekwave_half(255, h) == h * 128);
	for (int v = 1; v < 256; v++)
		assert(seekwave_half((uint8_t)v, h) >= seekwave_half((uint8_t)(v - 1), h));

	/* Every loudness is a distinct height in sub-pixels: far more than the
	 * box has whole pixels. */
	int distinct = 1;
	for (int v = 1; v < 256; v++)
		if (seekwave_half((uint8_t)v, h) != seekwave_half((uint8_t)(v - 1), h)) distinct++;
	if (h >= 8) assert(distinct > 4 * h);

	enum { N = 256 };
	uint8_t px[N], mask[N * 32];
	for (int x = 0; x < N; x++)
		px[x] = (uint8_t)x;
	seekwave_render(mask, N, h, px);
	int partial = 0;
	for (int x = 0; x < N; x++) {
		/* Mirrored about the middle, solid in the middle, and the column's
		 * total coverage is its height. */
		uint32_t total = 0;
		for (int y = 0; y < h; y++) {
			assert(mask[y * N + x] == mask[(h - 1 - y) * N + x]);
			total += mask[y * N + x];
			if (mask[y * N + x] > 0 && mask[y * N + x] < 255) partial++;
		}
		assert(mask[(h / 2) * N + x] > 0);
		double want = 2.0 * seekwave_half(px[x], h) / 256.0 * 255.0;
		assert(total > want - 2 * 1.0 && total < want + 2 * 1.0);
	}
	/* The edges are anti-aliased, not stepped. */
	if (h >= 8) assert(partial > N / 2);
}

static void check_progress(int width) {
	lv_area_t track = {10, 30, 10 + width - 1, 39};
	assert(seekwave_progress_x(&track, 0, 0, 1000) == track.x1);
	assert(seekwave_progress_x(&track, 1000, 0, 1000) == track.x1 + width);
	assert(seekwave_progress_x(&track, 500, 0, 1000) == track.x1 + width / 2);
	assert(seekwave_progress_x(&track, -5, 0, 1000) == track.x1);
	assert(seekwave_progress_x(&track, 5, 0, 0) == track.x1);

	lv_area_t box;
	seekwave_box(&track, 4, &box);
	assert(box.x1 == track.x1 && box.x2 == track.x2 && box.y1 == track.y1 - 4 && box.y2 == track.y2 + 4);
	seekwave_box(&track, 50, &box);
	assert(box.y1 == track.y1 - SEEKWAVE_SPILL_MAX);
	seekwave_box(&track, -3, &box);
	assert(box.y1 == track.y1);
}

static void check_prepare(void) {
	seekwave_t sw;
	memset(&sw, 0, sizeof(sw));
	assert(seekwave_prepare(&sw, cols, COLS, 216, 18));
	assert(sw.valid && sw.w == 216 && sw.h == 18 && sw.img.header.cf == LV_COLOR_FORMAT_A8);
	/* Unchanged: not rendered again (a mark in the mask survives). */
	uint8_t keep = sw.mask[0];
	sw.mask[0] = (uint8_t)(keep ^ 0x5A);
	assert(seekwave_prepare(&sw, cols, COLS, 216, 18));
	assert(sw.mask[0] == (uint8_t)(keep ^ 0x5A));
	/* A new shape, or a new size, is. */
	cols[0] ^= 1;
	assert(seekwave_prepare(&sw, cols, COLS, 216, 18));
	assert(sw.mask[0] != (uint8_t)(keep ^ 0x5A) || keep == (uint8_t)(keep ^ 0x5A));
	cols[0] ^= 1;
	assert(seekwave_prepare(&sw, cols, COLS, 200, 16) && sw.w == 200 && sw.h == 16);
	assert(!seekwave_prepare(&sw, cols, COLS, 0, 16));
	free(sw.mask);
}

static void draw_cb(lv_event_t *e) {
	lv_obj_t *s = lv_event_get_current_target(e);
	lv_area_t track, box;
	lv_obj_get_coords(s, &track);
	seekwave_box(&track, (int)lv_obj_get_style_pad_top(s, LV_PART_KNOB), &box);
	assert(seekwave_prepare(&shape, cols, COLS, lv_area_get_width(&box), lv_area_get_height(&box)));
	int32_t x = seekwave_progress_x(&track, lv_slider_get_value(s), lv_slider_get_min_value(s),
									lv_slider_get_max_value(s));
	seekwave_draw(lv_event_get_layer(e), &shape, &box, x, lv_obj_get_style_bg_color(s, LV_PART_INDICATOR),
				  lv_obj_get_style_bg_color(s, LV_PART_MAIN), LV_OPA_COVER);
	lv_event_stop_processing(e);
}

static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) {
	(void)a;
	(void)p;
	lv_display_flush_ready(d);
}

static uint32_t px(const uint8_t *buf, int x, int y) { return ((const uint32_t *)buf)[y * W + x] & 0x00FFFFFFu; }

int main(void) {
	/* A track that swells and falls, with a quiet bridge. */
	for (int i = 0; i < COLS; i++) {
		int v = (i * 255) / (COLS - 1);
		if (i > 140 && i < 160) v = 0;
		cols[i] = (uint8_t)(v > 255 ? 255 : v);
	}

	check_resample();
	check_outline(18); /* the V1 deck: a 10 px track and 4 px of knob either side */
	check_outline(16); /* Sticker's 3 px knob */
	check_outline(28); /* a wide panel, capped spill */
	check_outline(1);  /* nonsense, but not a crash */
	check_progress(216);
	check_progress(432);

	font_ui_14 = lv_font_montserrat_14;
	lv_init();
	check_prepare(); /* after lv_init(): it drops the image cache's entry */
	lv_display_t *display = lv_display_create(W, H);
	static uint8_t buffer[W * H * 4];
	lv_display_set_buffers(display, buffer, NULL, sizeof(buffer), LV_DISPLAY_RENDER_MODE_DIRECT);
	lv_display_set_color_format(display, LV_COLOR_FORMAT_XRGB8888);
	lv_display_set_flush_cb(display, flush);
	lv_obj_t *screen = lv_screen_active();
	lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
	lv_obj_set_style_pad_all(screen, 0, 0);

	/* The V1's deck: 216 px wide, a 10 px track, the knob 4 px past it. */
	const lv_color_t played = lv_color_hex(0xFF0000), rest = lv_color_hex(0x0000FF), knob = lv_color_hex(0x00FF00);
	lv_obj_t *slider = lv_slider_create(screen);
	lv_obj_remove_style_all(slider);
	lv_obj_set_size(slider, 216, 10);
	lv_obj_set_pos(slider, 12, 27);
	lv_slider_set_range(slider, 0, 1000);
	lv_obj_set_style_bg_color(slider, rest, LV_PART_MAIN);
	lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_MAIN);
	lv_obj_set_style_bg_color(slider, played, LV_PART_INDICATOR);
	lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_INDICATOR);
	lv_obj_set_style_bg_color(slider, knob, LV_PART_KNOB);
	lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_KNOB);
	lv_obj_set_style_pad_all(slider, 4, LV_PART_KNOB);
	lv_slider_set_value(slider, 500, LV_ANIM_OFF);

	/* The ordinary bar first: a solid track all the way across. */
	lv_refr_now(display);
	int mid = 27 + 5;
	assert(px(buffer, 210, mid) == 0x0000FF);
	assert(px(buffer, 30, mid) == 0xFF0000);

	/* The waveform takes its place, and the slider's own parts are not drawn. */
	lv_obj_add_event_cb(slider, draw_cb, LV_EVENT_DRAW_MAIN | LV_EVENT_PREPROCESS, NULL);
	lv_obj_invalidate(slider);
	lv_refr_now(display);

	lv_area_t track, box;
	lv_obj_get_coords(slider, &track);
	seekwave_box(&track, 4, &box);
	int32_t head = seekwave_progress_x(&track, 500, 0, 1000);

	/* Filled: along the middle every pixel is the shape, played red before
	 * the playhead and unplayed blue after it. */
	for (int x = track.x1; x <= track.x2; x++) {
		uint32_t c = px(buffer, x, mid);
		if (x < head - SEEKWAVE_HEAD_W)
			assert(c == 0xFF0000);
		else if (x > head + SEEKWAVE_HEAD_W)
			assert(c == 0x0000FF);
	}
	/* One column per pixel: neighbouring pixels at the loud end differ in
	 * how far up they reach (some column's top edge is a partial pixel). */
	int partial = 0;
	for (int x = head + 4; x <= track.x2; x++)
		for (int y = box.y1; y <= box.y2; y++) {
			uint32_t c = px(buffer, x, y);
			if (c != 0x0000FF && c != 0x000000 && (c & 0xFFFF00) == 0) partial++;
		}
	assert(partial > 20);
	/* The loudest stretch fills the box, into the knob's room; nothing goes
	 * past it; the quiet bridge is a thin line; the knob's green is nowhere. */
	assert(px(buffer, track.x2 - 1, box.y1) != 0x000000);
	assert(px(buffer, track.x2 - 1, box.y1 - 1) == 0x000000);
	assert(px(buffer, track.x2 - 1, box.y2 + 1) == 0x000000);
	int bridge = track.x1 + (150 * 216) / COLS;
	assert(px(buffer, bridge, box.y1 + 2) == 0x000000);
	assert(px(buffer, bridge, mid) != 0x000000 && px(buffer, bridge, mid - 1) != 0x000000);
	for (int y = 0; y < H; y++)
		for (int x = 0; x < W; x++)
			assert(px(buffer, x, y) != 0x00FF00);
	/* The playhead stands the full height of the box (its ends rounded). */
	assert(px(buffer, head, box.y1 + 1) == 0xFF0000);
	assert(px(buffer, head, box.y2 - 1) == 0xFF0000);
	assert(px(buffer, head, box.y1) != 0x000000 && px(buffer, head, box.y1 - 1) == 0x000000);

	const char *out = getenv("SEEKWAVE_PPM");
	if (out) {
		FILE *f = fopen(out, "wb");
		if (f) {
			fprintf(f, "P6\n%d %d\n255\n", W, H);
			for (int i = 0; i < W * H; i++) {
				uint32_t v = ((uint32_t *)buffer)[i];
				uint8_t rgb[3] = {(uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v};
				fwrite(rgb, 1, 3, f);
			}
			fclose(f);
		}
	}

	puts("PASS seek waveform (per-pixel resampling, anti-aliased outline, press-matched playhead, played/unplayed "
		 "split, slider's own parts replaced)");
	return 0;
}
