/*
 * Circuit Playground - small LaTeX-subset math typesetter
 *
 * Pure C11, no SDL or external library dependency, so both the GUI renderer
 * (canvas, screenshots, print mode, SVG export) and headless tools (layout,
 * geometry audit, text audit) measure and place identical boxes.
 *
 * Two stages:
 *   1. mathtext_layout() parses text with $...$ math spans and produces a flat
 *      list of drawing primitives (glyphs, filled rules, stroked segments) in
 *      drawing units inside [0, width] x [0, height].
 *   2. render.c / render_svg.c paint those primitives on screen or into SVG.
 */

#ifndef MATHTEXT_H
#define MATHTEXT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Base em size in world drawing units for font_size == 1.
   The serif's small letters are lower and thinner than those of the text around
   it. A little over the text's cap height makes the two look the same size. */
#define MATH_BASE_EM 17.5f

typedef enum {
    MATH_STYLE_UPRIGHT = 0,
    MATH_STYLE_ITALIC  = 1
} MathGlyphStyle;

typedef enum {
    MATH_ITEM_GLYPH  = 0,  /* Unicode glyph at baseline (x, y), em size `size` */
    MATH_ITEM_RULE   = 1,  /* filled axis-aligned rule [x, y, x + w, y + h] */
    MATH_ITEM_STROKE = 2   /* stroked segment (x, y) -> (w, h) with width `size` */
} MathItemKind;

typedef struct {
    MathItemKind kind;
    uint32_t codepoint;
    MathGlyphStyle style;
    float x, y;            /* GLYPH: baseline origin; RULE: top-left; STROKE: p1 */
    float w, h;            /* GLYPH: ink w/h; RULE: width/height; STROKE: p2 (x2, y2) */
    float bx0, by0, bx1, by1; /* visual bounding box, guaranteed within [0, width] x [0, height] */
    float size;            /* GLYPH: em size; STROKE: stroke thickness */
} MathItem;

#define MATH_MAX_ITEMS 512

typedef struct {
    MathItem items[MATH_MAX_ITEMS];
    int count;
    float width;
    float height;
    float baseline;
    bool ok;
    char error[96];
} MathLayout;

/* Shared glyph atlas inventory (used by src/render.c to build the math atlas). */
int mathtext_atlas_count(void);
void mathtext_atlas_glyph(int slot, uint32_t *codepoint, MathGlyphStyle *style);
int mathtext_atlas_slot(uint32_t codepoint, MathGlyphStyle style);

/* True when s contains at least one paired $...$ math span (not escaped \$). */
bool mathtext_has_math(const char *s);

/* Lay out s at the given base em size. Always produces a valid bounding box
   even on malformed input; check out->ok (and out->error) for parse errors. */
bool mathtext_layout(const char *s, float base_em, MathLayout *out);

/* Convenience wrapper for layout/hit-testing at a COMP_TEXT font_size (1..3). */
void mathtext_measure(const char *s, int font_size, float *w, float *h);

/* Count visible glyph items in a laid-out math string. */
int mathtext_glyph_count(const MathLayout *layout);

#endif
