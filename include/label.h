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

/* What is drawn of a circuit from its component `first` on: the parts, their wires, every text and
   what the probes say. Left, top, right, bottom in world units; false when there is nothing. */
bool circuit_drawn_extent(const Circuit *c, int first, float box[4]);

/* The zoom that shows such a box in a canvas of this size with a little room around it. A circuit opens
   with it, and Fit returns to it. */
#define FIT_MARGIN 12.0f
#define FIT_MOST 1.5f           /* a small circuit is shown larger than life, but no larger than this */
float circuit_fit_zoom(const float box[4], float w, float h);

/* The value label of a part, on its clear side: returns the size of its letters, or zero when
   there is none. Position and size are in world units. */
int circuit_value_label(const Circuit *c, const Component *part, char *buf, size_t cap,
                        float *x, float *y);

/* What a sweeping source is at, under its value label while it runs: its frequency, its amplitude, or both. The room
   from room_x on is for the longest the text gets. Returns how many there are. */
typedef struct { char s[24]; float x, y, room_x, room_w; } SweepReading;
int circuit_sweep_readings(const Circuit *c, const Component *part, double time, SweepReading out[2]);

/* The name drawn beside a transistor ("NPN", "2N7000") and its place, in world units. False for other parts.
   Without a circuit it is the place it has when nothing is in the way. */
bool circuit_part_name(const Circuit *c, const Component *part, const char **name, float *x, float *y);

/* What a symbol writes over, under or beside its body: a chip's name, a meter's reading. The text stands in the middle
   of the box, which for a reading has room for more letters than it has now. False when there is none. */
bool component_title(const Component *part, char *text, size_t cap, float box[4]);

/* The drawing itself, without its leads. False for text and labels. */
/* The straight lead from this pin to the drawing, if the pin has one */
bool component_lead(const Component *part, int terminal, float *ax, float *ay, float *bx, float *by);
bool component_drawn_box(const Component *part, float *x0, float *y0, float *x1, float *y1);
/* The same and everything a symbol draws past it, such as the arrows of an LED: left, top, right, bottom */
bool component_symbol_box(const Component *part, float box[4]);

/* A probe reaches this far from its tip, to the left or the right and up or down, and is about this wide on either side. */
#define PROBE_BODY_X 25.0f
#define PROBE_BODY_Y 35.0f
#define PROBE_BODY_R 4.0f

/* Where each probe leans and where its two pieces of text go. The voltage has room from room_x to
   room_x + room_w, for the length it can grow to while the circuit runs. */
typedef struct { float body_x, body_y, name_x, name_y, volt_x, volt_y, room_x, room_w; } ProbePlace;
void circuit_probe_places(const Circuit *c, ProbePlace out[MAX_PROBES]);
/* How deep the body of a placed probe reaches into a box. Its needle is thin and does not count. */
/* The cable that leaves its cap, from the tip: where it bends and where it ends, clear of the name over the cap */
void probe_cable(const ProbePlace *at, float bend[2], float end[2]);
float probe_depth(const Probe *p, const ProbePlace *at, float x0, float y0, float x1, float y1);
/* The flag with the name of a net, at a pin or a wire end that wears one: the node, the side of it that the flag is
   on (0 left, 1 right, 2 above, 3 below) and its box. A stem leads from the node to the box. A pin on the ground that
   has no wire gets the sign for the ground instead. Returns how many. */
typedef struct { const Node *node; float x0, y0, x1, y1; int side; bool ground; } NetTag;
int circuit_net_tags(const Circuit *c, NetTag *out, int max);

/* The probe drawn over this point, or -1. */
int circuit_probe_at(const Circuit *c, float wx, float wy);

#endif
