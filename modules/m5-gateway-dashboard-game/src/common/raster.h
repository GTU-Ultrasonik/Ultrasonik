/*
 * Software renderer for charts and the dashboard, C99 and free-standing (no C library, so it
 * also runs inside WebAssembly). Draws into a 32-bit RGBA pixel buffer (bytes R, G, B, A in
 * memory: the layout of a browser's ImageData and of PNG rows), with a clip rectangle.
 *
 * Lines are anti-aliased (coverage per pixel). Chart series use rs_series(): when there are
 * more samples than pixel columns, each column draws one vertical span from the minimum to
 * the maximum of its samples, so drawing 30 000 points costs one pass over the points plus
 * one span per column, and no detail (spike) is lost. Text uses the 4-bit alpha fonts.
 */
#ifndef RASTER_H
#define RASTER_H

#include <stddef.h>
#include <stdint.h>

#include "font_data.h"

#ifdef __cplusplus
extern "C" {
#endif

/* colour: 0xAABBGGRR, so the bytes in memory are R, G, B, A */
#define RS_RGB(r, g, b) (0xFF000000u | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))
#define RS_RGBA(r, g, b, a) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(g) << 8) | (uint32_t)(r))
#define RS_HEX(h) RS_RGB(((h) >> 16) & 255, ((h) >> 8) & 255, (h) & 255)

typedef struct {
    uint32_t *px;
    int w, h;
    int cx0, cy0, cx1, cy1; /* clip rectangle, [x0, x1) x [y0, y1) */
} rs_canvas;

void rs_init(rs_canvas *c, uint32_t *px, int w, int h);
void rs_clip(rs_canvas *c, int x, int y, int w, int h); /* intersected with the canvas */
void rs_noclip(rs_canvas *c);
void rs_clear(rs_canvas *c, uint32_t color);
void rs_blend(rs_canvas *c, int x, int y, uint32_t color, int alpha /* 0..255 */);
void rs_fill_rect(rs_canvas *c, int x, int y, int w, int h, uint32_t color);
void rs_rect(rs_canvas *c, int x, int y, int w, int h, uint32_t color);
void rs_round_rect(rs_canvas *c, int x, int y, int w, int h, int r, uint32_t fill, uint32_t border);
void rs_disc(rs_canvas *c, int cx, int cy, int r, uint32_t color);
void rs_hline(rs_canvas *c, int x0, int x1, int y, uint32_t color);
void rs_vline(rs_canvas *c, int x, int y0, int y1, uint32_t color);
void rs_vline_dashed(rs_canvas *c, int x, int y0, int y1, uint32_t color, int on, int off);
void rs_hline_dashed(rs_canvas *c, int x0, int x1, int y, uint32_t color, int on, int off);
/* anti-aliased line, width in px (1..4) */
void rs_line(rs_canvas *c, double x0, double y0, double x1, double y1, uint32_t color, double width);

/* Series in data units mapped to the pixel box (x, y, w, h); NAN y values break the line. */
typedef struct {
    double x0, x1, y0, y1; /* data range shown */
    int px, py, pw, ph;    /* pixel box */
} rs_axes;
void rs_series(rs_canvas *c, const rs_axes *a, const double *xs, const double *ys, int n, uint32_t color,
               double width, int dashed);
double rs_map_x(const rs_axes *a, double x);
double rs_map_y(const rs_axes *a, double y);

/* text: (x, y) is the top-left of the line box; returns the advance width. UTF-8 input. */
int rs_text(rs_canvas *c, const font_face *f, int x, int y, const char *s, uint32_t color);
int rs_text_width(const font_face *f, const char *s);
/* right-aligned and centred variants */
int rs_text_right(rs_canvas *c, const font_face *f, int x_right, int y, const char *s, uint32_t color);
int rs_text_center(rs_canvas *c, const font_face *f, int x_mid, int y, const char *s, uint32_t color);
/* text rotated 90 degrees counter-clockwise (vertical axis labels); (x, y) = bottom-left */
void rs_text_up(rs_canvas *c, const font_face *f, int x, int y, const char *s, uint32_t color);

/* PNG (8-bit RGBA, deflate with run-length matches): returns the encoded size, 0 if out is too
 * small. A chart with large flat areas compresses to a few percent of the raw size. */
size_t rs_png(const rs_canvas *c, uint8_t *out, size_t cap);
size_t rs_png_bound(int w, int h);

#ifdef __cplusplus
}
#endif
#endif
