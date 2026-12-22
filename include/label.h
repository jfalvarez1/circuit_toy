/*
 * The value label a component would draw next to itself, and where it goes, in world
 * coordinates. Returns false for the parts that do not carry one.
 */

#ifndef LABEL_H
#define LABEL_H

#include <stdbool.h>
#include <stddef.h>
#include "types.h"
#include "circuit.h"

/* Canvas annotations wrap at this many characters: a note is a paragraph the shape of the
   circuit, not one line wider than it.
   This number is load-bearing in a way that is easy to miss: the view fits the whole drawing,
   annotations included, so a wider column zooms the schematic DOWN. Widening it to 88 to stop
   the notes wrapping twice cost enough circuit size that --style could no longer find colour
   in the middle of the canvas. The notes are authored to this width instead, and label_wrap
   balances anything longer rather than filling to the column and leaving a stub. */
#define CANVAS_TEXT_WRAP 68
#define CANVAS_TEXT_MAX_LINES 12

int label_wrap(const char *s, int max_chars, int *starts, int *lens, int max_lines);

/* The parts that draw their pin names on the canvas, and where each name goes.
   One copy, because the renderer draws these and --geom-test measures them: a second copy of
   either the list or the offsets would drift, and the audit would then be checking text that is
   not where it says it is. Returns false for a terminal that draws no name. */
bool label_part_shows_pin_names(ComponentType type);
bool label_pin_name_box(Component *comp, int terminal, const char **name,
                        float *x0, float *y0, float *x1, float *y1);

/* The probe's voltage readout, exactly as the renderer draws it */
void render_volt_str(char *out, size_t n, double v);

bool render_component_value_label(const Component *comp, char *out, size_t outn,
                                  float *out_x, float *out_y);

/* Every piece of text the canvas draws, as a box in world coordinates: the annotations a template
   places, the value label each component draws beside itself, and - when with_values is set -
   each probe's channel name and live voltage.

   This lives here rather than in the audit that used to own it because the probe readout now MOVES
   to avoid what is already on the canvas. Two copies of that rule, one in the renderer and one in
   the check, would agree only until one of them changed. */
typedef struct {
    float x0, y0, x1, y1;
    char s[40];
    int is_value;
    const Component *owner;    /* NULL for probe text, which belongs to no component */
} CanvasTextBox;

int canvas_text_boxes(const Circuit *c, CanvasTextBox *out, int max, int with_values);

/* Return the character advance at the clear side of the part, or zero
   when there is no label. Positions and advance are in world units. */
int circuit_value_label(const Circuit *c, const Component *part, char *buf, size_t cap,
                        float *x, float *y);

/* Where each probe draws its two pieces of text - the channel name by the grip and the voltage by
   the tip - in world coordinates, after stepping clear of the text already on the canvas. Every
   probe at once, because each has to avoid the ones placed before it. Any of the four arrays may
   be NULL. The renderer draws them there and the audit measures them there. */
void probe_text_positions(const Circuit *c, float *name_x, float *name_y,
                          float *volt_x, float *volt_y);

#endif
