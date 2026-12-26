/* Vector output from the real canvas. Measure the same drawing first,
   including rotated pins, probe leaders and wrapped annotations. */
#include <stdio.h>
#include <math.h>
#include <float.h>
#include <string.h>
#include "render_svg.h"
#include "style.h"

struct SvgWriter {
    FILE *file;
    float left, top, right, bottom;
    bool invalid;
    float width;        /* of a line, unless it says otherwise */
};

static void extent(struct SvgWriter *w, float x, float y) {
    if (!isfinite(x) || !isfinite(y)) w->invalid = true;
    w->left = fminf(w->left, x);
    w->top = fminf(w->top, y);
    w->right = fmaxf(w->right, x);
    w->bottom = fmaxf(w->bottom, y);
}

static void paint(RenderContext *ctx, bool solid) {
    Color c;
    SDL_GetRenderDrawColor(ctx->renderer, &c.r, &c.g, &c.b, &c.a);
    fprintf(ctx->svg->file, " %s=\"#%02x%02x%02x\" opacity=\"%.3g\"/>\n",
            solid ? "fill" : "stroke", c.r, c.g, c.b, c.a / 255.0);
}

void svg_line(RenderContext *ctx, float x1, float y1, float x2, float y2) {
    struct SvgWriter *w = ctx->svg;
    extent(w, x1, y1);
    extent(w, x2, y2);
    if (!w->file) return;
    fprintf(w->file, "<path d=\"M%.3f %.3f L%.3f %.3f\"", x1,y1,x2,y2);
    if (g_render_line_weight != w->width) fprintf(w->file, " stroke-width=\"%.2f\"", g_render_line_weight);
    paint(ctx, false);
}

void svg_circle(RenderContext *ctx, float x, float y, float radius, bool solid) {
    struct SvgWriter *w = ctx->svg;
    if (radius <= 0) return;
    extent(w, x-radius, y-radius);
    extent(w, x+radius, y+radius);
    if (!w->file) return;
    fprintf(w->file, "<circle cx=\"%.3f\" cy=\"%.3f\" r=\"%.3f\"", x,y,radius);
    paint(ctx, solid);
}

void svg_rect(RenderContext *ctx, const SDL_Rect *r, bool solid) {
    struct SvgWriter *w = ctx->svg;
    if (r->w <= 0 || r->h <= 0) return;
    extent(w, (float)r->x, (float)r->y);
    extent(w, (float)(r->x + r->w), (float)(r->y + r->h));
    if (!w->file) return;
    fprintf(w->file, "<rect x=\"%d\" y=\"%d\" width=\"%d\" height=\"%d\"", r->x,r->y,r->w,r->h);
    paint(ctx, solid);
}

void svg_text(RenderContext *ctx, const char *text, int x, int y, int px,
              Color color, bool bold, bool italic, bool underline) {
    struct SvgWriter *w = ctx->svg;
    float width = (float)px * CANVAS_TEXT_STEP / CANVAS_TEXT_PX * (float)strlen(text);
    extent(w, (float)x, y - px * 0.25f);
    extent(w, x + width + px * 0.3f, y + px * 1.45f);
    if (!w->file || width <= 0) return;
    style_map_rgb(&color.r, &color.g, &color.b);
    fprintf(w->file, "<text x=\"%d\" y=\"%.2f\" fill=\"#%02x%02x%02x\" font-size=\"%.2f\" "
            "textLength=\"%.1f\" lengthAdjust=\"spacingAndGlyphs\" font-weight=\"%d\"%s%s>",
            x, y + px * 0.93, color.r, color.g, color.b, px * 1.38, width, bold ? 700 : 500,
            italic ? " font-style=\"italic\"" : "", underline ? " text-decoration=\"underline\"" : "");
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p == '&') fputs("&amp;", w->file);
        else if (*p == '<') fputs("&lt;", w->file);
        else if (*p == '>') fputs("&gt;", w->file);
        else fputc(*p < 32 ? ' ' : *p, w->file);
    }
    fputs("</text>\n", w->file);
}

void svg_math(RenderContext *ctx, const MathLayout *layout, float ox, float oy,
              Color color, bool bold, bool underline) {
    struct SvgWriter *w = ctx->svg;
    if (!w || !layout || layout->width <= 0.0f || layout->height <= 0.0f) return;
    float z = ctx->zoom > 0.0f ? ctx->zoom : 1.0f;
    extent(w, ox, oy);
    extent(w, ox + layout->width * z, oy + layout->height * z);
    if (!w->file) return;
    style_map_rgb(&color.r, &color.g, &color.b);
    fprintf(w->file,
            "<g fill=\"#%02x%02x%02x\" stroke=\"none\" opacity=\"%.3g\" "
            "font-family=\"'Cambria Math', 'STIX Two Math', 'Times New Roman', serif\">\n",
            color.r, color.g, color.b, color.a / 255.0);
    for (int i = 0; i < layout->count; i++) {
        const MathItem *it = &layout->items[i];
        if (it->kind == MATH_ITEM_GLYPH) {
            fprintf(w->file, "<text x=\"%.2f\" y=\"%.2f\" font-size=\"%.2f\"%s%s>",
                    ox + it->x * z, oy + it->y * z, it->size * z,
                    it->style == MATH_STYLE_ITALIC ? " font-style=\"italic\"" : "",
                    bold ? " font-weight=\"700\"" : "");
            if (it->codepoint == '&') fputs("&amp;", w->file);
            else if (it->codepoint == '<') fputs("&lt;", w->file);
            else if (it->codepoint == '>') fputs("&gt;", w->file);
            else if (it->codepoint >= 32 && it->codepoint < 127) fputc((int)it->codepoint, w->file);
            else fprintf(w->file, "&#x%04X;", (unsigned)it->codepoint);
            fputs("</text>\n", w->file);
        } else if (it->kind == MATH_ITEM_RULE) {
            fprintf(w->file, "<rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\"/>\n",
                    ox + it->x * z, oy + it->y * z, it->w * z, it->h * z);
        } else if (it->kind == MATH_ITEM_STROKE) {
            fprintf(w->file,
                    "<path d=\"M%.2f %.2f L%.2f %.2f\" fill=\"none\" stroke=\"#%02x%02x%02x\" "
                    "stroke-width=\"%.2f\" stroke-linecap=\"round\"/>\n",
                    ox + it->x * z, oy + it->y * z, ox + it->w * z, oy + it->h * z,
                    color.r, color.g, color.b, it->size * z);
        }
    }
    if (underline) {
        float uh = fmaxf(1.0f, 0.85f * z);
        fprintf(w->file, "<rect x=\"%.2f\" y=\"%.2f\" width=\"%.2f\" height=\"%.2f\"/>\n",
                ox, oy + layout->height * z, layout->width * z, uh);
    }
    fputs("</g>\n", w->file);
}

bool render_export_svg(Circuit *circuit, const char *filename) {
    if (!circuit || !filename) return false;
    /* Use a private colour state. Nothing touches the window, the viewport,
       or the user's current zoom, selection and simulation. */
    SDL_Surface *pixel = SDL_CreateRGBSurfaceWithFormat(0, 1, 1, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!pixel) return false;
    SDL_Renderer *r = SDL_CreateSoftwareRenderer(pixel);
    if (!r) { SDL_FreeSurface(pixel); return false; }
    struct SvgWriter w = {NULL, FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX, false, g_render_line_weight};
    RenderContext ctx = {0};
    ctx.renderer = r;
    ctx.svg = &w;
    ctx.zoom = 1;
    ctx.show_values = true;
    int saved = g_style_in_canvas;
    g_style_in_canvas = 1;
    render_circuit(&ctx, circuit);
    bool ok = false;
    if (!w.invalid && w.right >= w.left && w.bottom >= w.top) {
        float x = floorf(w.left)-24, y = floorf(w.top)-24;
        float width = ceilf(w.right)-x+24, height = ceilf(w.bottom)-y+24;
        FILE *out = fopen(filename, "wb");
        if (out) {
            fprintf(out, "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"%.0f %.0f %.0f %.0f\" "
                    "width=\"%.0f\" height=\"%.0f\">\n", x,y,width,height,2*width,2*height);
            fprintf(out, "<rect x=\"%.0f\" y=\"%.0f\" width=\"%.0f\" height=\"%.0f\" fill=\"%s\"/>\n",
                    x,y,width,height,g_draw_style == STYLE_SCHEMATIC ? "#ffffff" : "#18182d");
            fprintf(out, "<g fill=\"none\" stroke-linecap=\"round\" stroke-linejoin=\"round\" "
                    "stroke-width=\"%.2f\" font-family=\"Consolas, 'Liberation Mono', monospace\" "
                    "xml:space=\"preserve\">\n", g_render_line_weight);
            w.file = out;
            render_circuit(&ctx, circuit);
            fputs("</g>\n</svg>\n", out);
            ok = !w.invalid && !ferror(out);
            if (fclose(out)) ok = false;
        }
    }
    g_style_in_canvas = saved;
    g_style_readback = 0;
    SDL_DestroyRenderer(r);
    SDL_FreeSurface(pixel);
    return ok;
}
