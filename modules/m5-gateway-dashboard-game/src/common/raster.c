/* Software renderer and PNG encoder; see raster.h. */
#include "raster.h"

#if defined(__GNUC__) || defined(__clang__)
#define RS_FLOOR(x) __builtin_floor(x)
#define RS_SQRT(x) __builtin_sqrt(x)
#define RS_ISNAN(x) __builtin_isnan(x)
#else
#include <math.h>
#define RS_FLOOR(x) floor(x)
#define RS_SQRT(x) sqrt(x)
#define RS_ISNAN(x) isnan(x)
#endif

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

void rs_init(rs_canvas *c, uint32_t *px, int w, int h)
{
    c->px = px;
    c->w = w;
    c->h = h;
    rs_noclip(c);
}

void rs_noclip(rs_canvas *c)
{
    c->cx0 = 0;
    c->cy0 = 0;
    c->cx1 = c->w;
    c->cy1 = c->h;
}

void rs_clip(rs_canvas *c, int x, int y, int w, int h)
{
    c->cx0 = imax(0, x);
    c->cy0 = imax(0, y);
    c->cx1 = imin(c->w, x + w);
    c->cy1 = imin(c->h, y + h);
}

void rs_clear(rs_canvas *c, uint32_t color)
{
    size_t n = (size_t)c->w * (size_t)c->h;
    for (size_t i = 0; i < n; i++) c->px[i] = color;
}

/* src over dst with alpha 0..255 (dst is opaque) */
static inline uint32_t mix(uint32_t dst, uint32_t src, unsigned a)
{
    unsigned ia = 255 - a;
    unsigned r = ((src & 255) * a + (dst & 255) * ia + 127) / 255;
    unsigned g = (((src >> 8) & 255) * a + ((dst >> 8) & 255) * ia + 127) / 255;
    unsigned b = (((src >> 16) & 255) * a + ((dst >> 16) & 255) * ia + 127) / 255;
    return 0xFF000000u | (b << 16) | (g << 8) | r;
}

void rs_blend(rs_canvas *c, int x, int y, uint32_t color, int alpha)
{
    if (x < c->cx0 || y < c->cy0 || x >= c->cx1 || y >= c->cy1 || alpha <= 0) return;
    unsigned a = (unsigned)alpha * (color >> 24) / 255u;
    uint32_t *p = &c->px[(size_t)y * (size_t)c->w + (size_t)x];
    *p = a >= 255 ? (color | 0xFF000000u) : mix(*p, color, a);
}

void rs_fill_rect(rs_canvas *c, int x, int y, int w, int h, uint32_t color)
{
    int x0 = imax(x, c->cx0), y0 = imax(y, c->cy0), x1 = imin(x + w, c->cx1), y1 = imin(y + h, c->cy1);
    unsigned a = color >> 24;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = &c->px[(size_t)yy * (size_t)c->w];
        if (a == 255)
            for (int xx = x0; xx < x1; xx++) row[xx] = color;
        else
            for (int xx = x0; xx < x1; xx++) row[xx] = mix(row[xx], color, a);
    }
}

void rs_hline(rs_canvas *c, int x0, int x1, int y, uint32_t color)
{
    if (x1 < x0) {
        int t = x0;
        x0 = x1;
        x1 = t;
    }
    rs_fill_rect(c, x0, y, x1 - x0 + 1, 1, color);
}

void rs_vline(rs_canvas *c, int x, int y0, int y1, uint32_t color)
{
    if (y1 < y0) {
        int t = y0;
        y0 = y1;
        y1 = t;
    }
    rs_fill_rect(c, x, y0, 1, y1 - y0 + 1, color);
}

void rs_vline_dashed(rs_canvas *c, int x, int y0, int y1, uint32_t color, int on, int off)
{
    for (int y = y0; y <= y1; y += on + off) rs_vline(c, x, y, imin(y + on - 1, y1), color);
}

void rs_hline_dashed(rs_canvas *c, int x0, int x1, int y, uint32_t color, int on, int off)
{
    for (int x = x0; x <= x1; x += on + off) rs_hline(c, x, imin(x + on - 1, x1), y, color);
}

void rs_rect(rs_canvas *c, int x, int y, int w, int h, uint32_t color)
{
    rs_hline(c, x, x + w - 1, y, color);
    rs_hline(c, x, x + w - 1, y + h - 1, color);
    rs_vline(c, x, y, y + h - 1, color);
    rs_vline(c, x + w - 1, y, y + h - 1, color);
}

/* rounded rectangle: corners anti-aliased by the distance to the corner centre */
void rs_round_rect(rs_canvas *c, int x, int y, int w, int h, int r, uint32_t fill, uint32_t border)
{
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    for (int yy = 0; yy < h; yy++) {
        for (int xx = 0; xx < w; xx++) {
            double dx = 0, dy = 0;
            if (xx < r) dx = r - xx - 0.5;
            else if (xx >= w - r) dx = xx - (w - r) + 0.5;
            if (yy < r) dy = r - yy - 0.5;
            else if (yy >= h - r) dy = yy - (h - r) + 0.5;
            double dist = (dx > 0 && dy > 0) ? RS_SQRT(dx * dx + dy * dy) : (dx > dy ? dx : dy);
            double edge = r > 0 ? r - dist : 1e9;      /* > 0 inside */
            int corner = dx > 0 && dy > 0;
            double cov = corner ? (edge + 0.5 > 1 ? 1 : edge + 0.5 < 0 ? 0 : edge + 0.5) : 1.0;
            if (cov <= 0) continue;
            int on_border = (border >> 24) &&
                            (xx == 0 || yy == 0 || xx == w - 1 || yy == h - 1 || (corner && edge < 1.0));
            uint32_t col = on_border ? border : fill;
            if (!(col >> 24)) continue;
            rs_blend(c, x + xx, y + yy, col, (int)(cov * 255.0 + 0.5));
        }
    }
}

void rs_disc(rs_canvas *c, int cx, int cy, int r, uint32_t color)
{
    for (int yy = -r - 1; yy <= r + 1; yy++)
        for (int xx = -r - 1; xx <= r + 1; xx++) {
            double d = RS_SQRT((double)(xx * xx + yy * yy));
            double cov = r + 0.5 - d;
            if (cov <= 0) continue;
            rs_blend(c, cx + xx, cy + yy, color, cov >= 1 ? 255 : (int)(cov * 255));
        }
}

/* Anti-aliased line: for each step along the major axis, coverage of the two pixels around
 * the exact position (Wu); thicker lines repeat across the minor axis. */
void rs_line(rs_canvas *c, double x0, double y0, double x1, double y1, uint32_t color, double width)
{
    double dx = x1 - x0, dy = y1 - y0;
    double adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int steep = ady > adx;
    if (steep) {
        double t = x0; x0 = y0; y0 = t;
        t = x1; x1 = y1; y1 = t;
        t = dx; dx = dy; dy = t;
    }
    if (x0 > x1) {
        double t = x0; x0 = x1; x1 = t;
        t = y0; y0 = y1; y1 = t;
        dx = -dx;
        dy = -dy;
    }
    double grad = dx == 0 ? 0 : dy / dx;
    double extra = width - 1.0;
    if (extra < 0) extra = 0;
    int xs = (int)RS_FLOOR(x0 + 0.5), xe = (int)RS_FLOOR(x1 + 0.5);
    /* clip the major axis to the visible area */
    int lo = steep ? c->cy0 - 2 : c->cx0 - 2, hi = steep ? c->cy1 + 2 : c->cx1 + 2;
    if (xs < lo) xs = lo;
    if (xe > hi) xe = hi;
    for (int x = xs; x <= xe; x++) {
        double y = y0 + grad * (x - x0) - extra / 2.0;
        int yi = (int)RS_FLOOR(y);
        double f = y - yi;
        int a0 = (int)((1.0 - f) * 255.0), a1 = (int)(f * 255.0);
        int full = (int)extra;
        if (steep) {
            rs_blend(c, yi, x, color, a0);
            for (int k = 1; k <= full; k++) rs_blend(c, yi + k, x, color, 255);
            rs_blend(c, yi + full + 1, x, color, a1);
        } else {
            rs_blend(c, x, yi, color, a0);
            for (int k = 1; k <= full; k++) rs_blend(c, x, yi + k, color, 255);
            rs_blend(c, x, yi + full + 1, color, a1);
        }
    }
}

double rs_map_x(const rs_axes *a, double x) { return a->px + (x - a->x0) / (a->x1 - a->x0) * a->pw; }
double rs_map_y(const rs_axes *a, double y) { return a->py + a->ph - (y - a->y0) / (a->y1 - a->y0) * a->ph; }

void rs_series(rs_canvas *c, const rs_axes *a, const double *xs, const double *ys, int n, uint32_t color,
               double width, int dashed)
{
    if (n <= 0 || a->x1 <= a->x0 || a->y1 <= a->y0) return;
    int sx0 = c->cx0, sy0 = c->cy0, sx1 = c->cx1, sy1 = c->cy1;
    rs_clip(c, imax(a->px, sx0), imax(a->py, sy0), imin(a->px + a->pw, sx1) - imax(a->px, sx0),
            imin(a->py + a->ph, sy1) - imax(a->py, sy0));
    /* dense: more than ~2 samples per column -> per-column min/max spans */
    int dense = n > 2 * a->pw;
    double prev_x = 0, prev_y = 0;
    int have_prev = 0;
    int col = -1;
    double cmin = 0, cmax = 0, cfirst = 0, clast = 0;
    double dash_len = 0;
    for (int i = 0; i <= n; i++) {
        int end = i == n;
        double x = 0, y = 0;
        int gap = 1;
        if (!end) {
            if (xs[i] < a->x0 - (a->x1 - a->x0) || xs[i] > a->x1 + (a->x1 - a->x0)) continue;
            gap = RS_ISNAN(ys[i]);
            if (!gap) {
                x = rs_map_x(a, xs[i]);
                y = rs_map_y(a, ys[i]);
            }
        }
        if (dense) {
            int cx = gap ? -1 : (int)RS_FLOOR(x);
            if (col >= 0 && (cx != col || end || gap)) {
                /* flush the column: its span, joined to the previous column */
                int y_lo = (int)RS_FLOOR(cmin), y_hi = (int)RS_FLOOR(cmax);
                for (int yy = y_lo; yy <= y_hi; yy++) rs_blend(c, col, yy, color, 255);
                if (width > 1.5)
                    for (int yy = y_lo; yy <= y_hi; yy++) rs_blend(c, col + 1, yy, color, 160);
                if (have_prev) rs_line(c, prev_x, prev_y, col + 0.5, cfirst, color, width);
                prev_x = col + 0.5;
                prev_y = clast;
                have_prev = 1;
                col = -1;
            }
            if (gap) {
                have_prev = 0;
                continue;
            }
            if (col < 0) {
                col = cx;
                cmin = cmax = cfirst = clast = y;
            } else {
                if (y < cmin) cmin = y;
                if (y > cmax) cmax = y;
                clast = y;
            }
        } else {
            if (end) break;
            if (gap) {
                have_prev = 0;
                continue;
            }
            if (have_prev) {
                if (dashed) {
                    double ddx = x - prev_x, ddy = y - prev_y;
                    double len = RS_SQRT(ddx * ddx + ddy * ddy);
                    if (((int)(dash_len / 6.0)) % 2 == 0) rs_line(c, prev_x, prev_y, x, y, color, width);
                    dash_len += len;
                } else {
                    rs_line(c, prev_x, prev_y, x, y, color, width);
                }
            }
            prev_x = x;
            prev_y = y;
            have_prev = 1;
        }
    }
    c->cx0 = sx0;
    c->cy0 = sy0;
    c->cx1 = sx1;
    c->cy1 = sy1;
}

/* ---------------------------------------------------------------- text */

static const font_glyph *glyph(const font_face *f, unsigned cp)
{
    if (cp >= 0x20 && cp <= 0x7E) return &f->glyphs[cp - 0x20];
    for (int k = 95; k < f->n; k++)
        if (f->glyphs[k].cp == cp) return &f->glyphs[k];
    return &f->glyphs['?' - 0x20];
}

static unsigned next_utf8(const char **s)
{
    const unsigned char *p = (const unsigned char *)*s;
    unsigned c = *p;
    unsigned cp;
    if (c < 0x80) { cp = c; *s += 1; }
    else if ((c & 0xE0) == 0xC0 && p[1]) { cp = ((c & 0x1Fu) << 6) | (p[1] & 0x3Fu); *s += 2; }
    else if ((c & 0xF0) == 0xE0 && p[1] && p[2]) { cp = ((c & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu); *s += 3; }
    else if ((c & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
        cp = ((c & 0x07u) << 18) | ((p[1] & 0x3Fu) << 12) | ((p[2] & 0x3Fu) << 6) | (p[3] & 0x3Fu);
        *s += 4;
    } else { cp = '?'; *s += 1; }
    return cp;
}

int rs_text_width(const font_face *f, const char *s)
{
    int w = 0;
    while (*s) w += glyph(f, next_utf8(&s))->adv;
    return w;
}

int rs_text(rs_canvas *c, const font_face *f, int x, int y, const char *s, uint32_t color)
{
    int x0 = x;
    while (*s) {
        const font_glyph *g = glyph(f, next_utf8(&s));
        int rb = (g->adv + 1) / 2;
        if (x + g->adv > c->cx0 && x < c->cx1 && y + f->height > c->cy0 && y < c->cy1) {
            const unsigned char *bits = f->bits + g->off;
            for (int yy = 0; yy < f->height; yy++) {
                for (int xx = 0; xx < g->adv; xx++) {
                    unsigned b = bits[yy * rb + xx / 2];
                    unsigned a = (xx & 1) ? (b & 15u) : (b >> 4);
                    if (a) rs_blend(c, x + xx, y + yy, color, (int)(a * 17u));
                }
            }
        }
        x += g->adv;
    }
    return x - x0;
}

int rs_text_right(rs_canvas *c, const font_face *f, int xr, int y, const char *s, uint32_t color)
{
    int w = rs_text_width(f, s);
    rs_text(c, f, xr - w, y, s, color);
    return w;
}

int rs_text_center(rs_canvas *c, const font_face *f, int xm, int y, const char *s, uint32_t color)
{
    int w = rs_text_width(f, s);
    rs_text(c, f, xm - w / 2, y, s, color);
    return w;
}

void rs_text_up(rs_canvas *c, const font_face *f, int x, int y, const char *s, uint32_t color)
{
    int pos = 0;
    while (*s) {
        const font_glyph *g = glyph(f, next_utf8(&s));
        int rb = (g->adv + 1) / 2;
        const unsigned char *bits = f->bits + g->off;
        for (int yy = 0; yy < f->height; yy++)
            for (int xx = 0; xx < g->adv; xx++) {
                unsigned b = bits[yy * rb + xx / 2];
                unsigned a = (xx & 1) ? (b & 15u) : (b >> 4);
                if (a) rs_blend(c, x + yy, y - pos - xx, color, (int)(a * 17u));
            }
        pos += g->adv;
    }
}

/* ---------------------------------------------------------------- PNG */

typedef struct {
    uint8_t *out;
    size_t cap, n;
    uint32_t bitbuf;
    int bitcnt;
    int overflow;
} bw;

static void put8(bw *b, uint8_t v)
{
    if (b->n < b->cap) b->out[b->n++] = v;
    else b->overflow = 1;
}

static void put32be(bw *b, uint32_t v)
{
    put8(b, (uint8_t)(v >> 24));
    put8(b, (uint8_t)(v >> 16));
    put8(b, (uint8_t)(v >> 8));
    put8(b, (uint8_t)v);
}

static void bits(bw *b, uint32_t v, int n) /* LSB first, as deflate wants */
{
    b->bitbuf |= v << b->bitcnt;
    b->bitcnt += n;
    while (b->bitcnt >= 8) {
        put8(b, (uint8_t)b->bitbuf);
        b->bitbuf >>= 8;
        b->bitcnt -= 8;
    }
}

static uint32_t rev(uint32_t v, int n)
{
    uint32_t r = 0;
    for (int i = 0; i < n; i++) r = (r << 1) | ((v >> i) & 1u);
    return r;
}

static void lit(bw *b, unsigned v) /* fixed Huffman literal/length code */
{
    if (v < 144) bits(b, rev(0x30 + v, 8), 8);
    else if (v < 256) bits(b, rev(0x190 + v - 144, 9), 9);
    else if (v < 280) bits(b, rev(v - 256, 7), 7);
    else bits(b, rev(0xC0 + v - 280, 8), 8);
}

static const uint16_t LBASE[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
                                   35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
static const uint8_t LEXT[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
static const uint16_t DBASE[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193,
                                   257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
static const uint8_t DEXT[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

static void match(bw *b, unsigned len, unsigned dist)
{
    int li = 28;
    while (LBASE[li] > len) li--;
    lit(b, 257u + (unsigned)li);
    if (LEXT[li]) bits(b, len - LBASE[li], LEXT[li]);
    int di = 29;
    while (DBASE[di] > dist) di--;
    bits(b, rev((uint32_t)di, 5), 5);
    if (DEXT[di]) bits(b, dist - DBASE[di], DEXT[di]);
}

static uint32_t crc_table[256];
static int crc_ready;

static uint32_t crc32(uint32_t crc, const uint8_t *p, size_t n)
{
    if (!crc_ready) {
        for (uint32_t i = 0; i < 256; i++) {
            uint32_t c = i;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
        crc_ready = 1;
    }
    crc = ~crc;
    for (size_t i = 0; i < n; i++) crc = crc_table[(crc ^ p[i]) & 255] ^ (crc >> 8);
    return ~crc;
}

/* byte i of the filtered image stream (filter type 0 per row) */
typedef struct {
    const rs_canvas *c;
    size_t row_len; /* 1 + 4 * w */
} img;

static inline uint8_t img_byte(const img *m, size_t i, size_t row, size_t col)
{
    (void)i;
    if (col == 0) return 0;
    const uint8_t *p = (const uint8_t *)&m->c->px[row * (size_t)m->c->w];
    return p[col - 1];
}

size_t rs_png_bound(int w, int h) { return (size_t)(w * 4 + 1) * (size_t)h * 9 / 8 + 1024; }

size_t rs_png(const rs_canvas *c, uint8_t *out, size_t cap)
{
    bw b = {out, cap, 0, 0, 0, 0};
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', 13, 10, 26, 10};
    for (int i = 0; i < 8; i++) put8(&b, sig[i]);
    /* IHDR */
    size_t at = b.n;
    put32be(&b, 13);
    put8(&b, 'I'); put8(&b, 'H'); put8(&b, 'D'); put8(&b, 'R');
    put32be(&b, (uint32_t)c->w);
    put32be(&b, (uint32_t)c->h);
    put8(&b, 8); put8(&b, 6); put8(&b, 0); put8(&b, 0); put8(&b, 0);
    if (!b.overflow) put32be(&b, crc32(0, out + at + 4, 17));
    /* IDAT: zlib header, fixed-Huffman deflate with matches at distance 4 (same pixel to the
     * left) and one row up (same pixel above): flat chart areas become long matches */
    size_t len_at = b.n;
    put32be(&b, 0);
    put8(&b, 'I'); put8(&b, 'D'); put8(&b, 'A'); put8(&b, 'T');
    size_t data_at = b.n;
    put8(&b, 0x78);
    put8(&b, 0x01);
    bits(&b, 1, 1); /* final block */
    bits(&b, 1, 2); /* fixed Huffman */
    img m = {c, (size_t)c->w * 4 + 1};
    size_t total = m.row_len * (size_t)c->h;
    uint32_t a1 = 1, a2 = 0;
    size_t row = 0, col = 0;
    size_t i = 0;
    while (i < total && !b.overflow) {
        unsigned best = 0, bdist = 0;
        size_t dists[2] = {4, m.row_len};
        for (int k = 0; k < 2; k++) {
            size_t d = dists[k];
            if (d > i || d > 32768) continue;
            unsigned l = 0;
            size_t r1 = row, c1 = col, r0 = (i - d) / m.row_len, c0 = (i - d) % m.row_len;
            while (l < 258 && i + l < total && img_byte(&m, 0, r1, c1) == img_byte(&m, 0, r0, c0)) {
                l++;
                if (++c1 == m.row_len) { c1 = 0; r1++; }
                if (++c0 == m.row_len) { c0 = 0; r0++; }
            }
            if (l > best) {
                best = l;
                bdist = (unsigned)d;
            }
        }
        unsigned step;
        if (best >= 3) {
            match(&b, best, bdist);
            step = best;
        } else {
            lit(&b, img_byte(&m, i, row, col));
            step = 1;
        }
        for (unsigned k = 0; k < step; k++) {
            uint8_t v = img_byte(&m, i, row, col);
            a1 = (a1 + v) % 65521u;
            a2 = (a2 + a1) % 65521u;
            i++;
            if (++col == m.row_len) { col = 0; row++; }
        }
    }
    lit(&b, 256); /* end of block */
    if (b.bitcnt) bits(&b, 0, 8 - b.bitcnt);
    put32be(&b, (a2 << 16) | a1);
    if (b.overflow) return 0;
    size_t data_len = b.n - data_at;
    out[len_at] = (uint8_t)(data_len >> 24);
    out[len_at + 1] = (uint8_t)(data_len >> 16);
    out[len_at + 2] = (uint8_t)(data_len >> 8);
    out[len_at + 3] = (uint8_t)data_len;
    put32be(&b, crc32(0, out + len_at + 4, data_len + 4));
    /* IEND */
    put32be(&b, 0);
    at = b.n;
    put8(&b, 'I'); put8(&b, 'E'); put8(&b, 'N'); put8(&b, 'D');
    if (!b.overflow) put32be(&b, crc32(0, out + at, 4));
    return b.overflow ? 0 : b.n;
}
