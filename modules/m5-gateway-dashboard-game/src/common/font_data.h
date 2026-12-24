/* Anti-aliased bitmap fonts for the software renderer (see font_data.c). */
#ifndef FONT_DATA_H
#define FONT_DATA_H

typedef struct {
    unsigned int cp;      /* Unicode code point */
    unsigned char adv;    /* advance width = bitmap width, px */
    unsigned int off;     /* offset into the face's bits */
} font_glyph;

typedef struct {
    int height;           /* line height, px */
    int ascent;
    int n;                /* glyphs: 0x20..0x7E first (index cp - 0x20), then extras */
    const font_glyph *glyphs;
    const unsigned char *bits;
} font_face;

extern const font_face font_small;  /* 11 px */
extern const font_face font_normal; /* 13 px */
extern const font_face font_bold;   /* 13 px bold */
extern const font_face font_big;    /* 20 px bold */

#endif
