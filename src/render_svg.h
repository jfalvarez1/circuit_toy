/* Internal vector destinations for the canvas primitives. */
#ifndef RENDER_SVG_H
#define RENDER_SVG_H
#include "render.h"
#include "mathtext.h"

void svg_line(RenderContext *ctx, float x1, float y1, float x2, float y2);
void svg_circle(RenderContext *ctx, float x, float y, float radius, bool solid);
void svg_rect(RenderContext *ctx, const SDL_Rect *rect, bool solid);
void svg_text(RenderContext *ctx, const char *text, int x, int y, int px,
              Color color, bool bold, bool italic, bool underline);
void svg_math(RenderContext *ctx, const MathLayout *layout, float ox, float oy,
              Color color, bool bold, bool underline);

#endif
