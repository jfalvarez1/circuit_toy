/*
 * Circuit Playground - the value label a component draws beside itself
 *
 * Split out of render.c so the headless tools can ask what a part's label says and where it
 * goes without linking SDL. tools/template_smoke.c uses it to audit text that lands on other
 * text; keeping one copy is the point, since a second one would drift.
 */

#include <stdio.h>
#include <string.h>
#include <math.h>
#include "types.h"
#include "component.h"
#include "label.h"
#include "mathtext.h"
#include "logic.h"
#include "va_part.h"

/* Value label next to a component: R / C / L / source volts / line miles / transformer ratio ...
   The text and where it goes are worked out here, without touching the renderer, so that the
   schematic audit in tools/template_smoke.c can ask for exactly what will be drawn instead of
   keeping its own copy of this switch and drifting away from it. */
/* Schematic notation: 10k, 4.7k, 100nF, 2.2uF. format_engineering writes "10.0 kOhm", which is
   nine characters for a value a schematic writes in three - and at 80 px between parts, two of
   those labels side by side overlap. A resistor carries no unit at all, which is what every
   printed schematic does; a capacitor and an inductor keep one letter. */
static void compact_eng(double v, const char *unit, char *buf, size_t n) {
    static const struct { double e; const char *p; } P[] = {
        {1e12,"T"},{1e9,"G"},{1e6,"M"},{1e3,"k"},{1,""},{1e-3,"m"},{1e-6,"u"},{1e-9,"n"},{1e-12,"p"}
    };
    double a = fabs(v);
    if (a == 0) { snprintf(buf, n, "0%s", unit); return; }
    for (size_t i = 0; i < sizeof P / sizeof P[0]; i++) {
        if (a >= P[i].e * 0.999) {
            double s = v / P[i].e;
            char num[24];
            if (fabs(s) < 10)       snprintf(num, sizeof num, "%.2f", s);
            else if (fabs(s) < 100) snprintf(num, sizeof num, "%.1f", s);
            else                    snprintf(num, sizeof num, "%.0f", s);
            char *dot = strchr(num, '.');           /* 10.00 -> 10, 4.70 -> 4.7 */
            if (dot) {
                char *e = num + strlen(num) - 1;
                while (e > num && *e == '0') *e-- = '\0';
                if (*e == '.') *e = '\0';
            }
            snprintf(buf, n, "%s%s%s", num, P[i].p, unit);
            return;
        }
    }
    snprintf(buf, n, "%.2g%s", v, unit);
}

static void size_and_rate(double size, const char *unit, double hertz, char *buf, size_t n) {
    char a[24], f[24];
    compact_eng(size, unit, a, sizeof a);
    compact_eng(hertz, "Hz", f, sizeof f);
    snprintf(buf, n, "%s %s", a, f);
}

/* How a canvas annotation is broken into lines.
   The notes are written as one long sentence each, and at 11 px a character a 120-character
   line is 1300 px wide - wider than the circuit it describes, so reading the note means zooming
   out until the schematic is too small to read. Wrapping at a fixed column turns that into a
   paragraph the same shape as the circuit. The renderer and the geometry audit both call this,
   so what is measured is what is drawn. */
static int label_wrap_greedy(const char *s, int len, int max_chars,
                             int *starts, int *lens, int max_lines) {
    int n = 0, i = 0;
    while (i < len && n < max_lines) {
        int remaining = len - i;
        if (remaining <= max_chars) {
            if (starts) { starts[n] = i; lens[n] = remaining; }
            n++;
            break;
        }
        /* break on the last space that fits; if there is none, break at the column */
        int brk = -1;
        for (int k = max_chars; k > 0; k--)
            if (s[i + k] == ' ') { brk = k; break; }
        if (brk <= 0) brk = max_chars;
        if (starts) { starts[n] = i; lens[n] = brk; }
        n++;
        i += brk;
        while (s[i] == ' ') i++;    /* the space itself is not drawn at the start of a line */
    }
    return n;
}

int label_wrap(const char *s, int max_chars, int *starts, int *lens, int max_lines) {
    int len = (int)strlen(s);
    if (len <= 0 || max_lines <= 0) return 0;
    /* Never break a math equation across lines: it fits whole in one text part. */
    if (mathtext_has_math(s)) {
        if (starts) { starts[0] = 0; lens[0] = len; }
        return 1;
    }
    if (max_chars < 8) max_chars = 8;

    int n = label_wrap_greedy(s, len, max_chars, starts, lens, max_lines);

    /* Filling each line to the column and letting the remainder fall off the end puts a stub
       under a full line: a 92-character caption at a 88-column wrap draws as 88 and then 4.
       Once the line COUNT is known, the narrowest column that still yields that many lines
       spreads the words evenly across them - 46 and 46 - for the same height and never a
       wider line, so no text that fits today can start overlapping a symbol. */
    if (n < 2 || n >= max_lines) return n;   /* one line, or truncated: nothing to balance */

    int longest_word = 1;
    for (int i = 0, run = 0; i <= len; i++) {
        if (i < len && s[i] != ' ') { run++; if (run > longest_word) longest_word = run; }
        else run = 0;
    }

    int lo = longest_word, hi = max_chars;   /* never break a word that fits whole */
    while (lo < hi) {
        int mid = lo + (hi - lo) / 2;
        if (label_wrap_greedy(s, len, mid, NULL, NULL, max_lines) <= n) hi = mid;
        else lo = mid + 1;
    }
    if (lo < max_chars) {
        int m = label_wrap_greedy(s, len, lo, starts, lens, max_lines);
        if (m == n) return m;
        /* the narrower column did not land on the same count; keep the greedy layout */
        return label_wrap_greedy(s, len, max_chars, starts, lens, max_lines);
    }
    return n;
}

/* Which parts draw their pin names, and where.
 *
 * The four controlled sources have two pins that sense and two that drive, they look identical,
 * and the names in the type table used to be "+" and "-" on all four - the polarity, and not a
 * word about which pair was which. The OTA's bias pin had no name drawn and no lead either.
 */
bool label_part_shows_pin_names(ComponentType type) {
    switch (type) {
        case COMP_VCVS: case COMP_VCCS: case COMP_CCVS: case COMP_CCCS:
        case COMP_OTA: case COMP_UJT: case COMP_7SEG_DISPLAY: case COMP_SOURCE_3PH:
        case COMP_555_TIMER: case COMP_WATTMETER:
            return true;
        default:
            return false;
    }
}

bool label_pin_name_box(Component *comp, int terminal, const char **name,
                        float *x0, float *y0, float *x1, float *y1) {
    if (!comp || !label_part_shows_pin_names(comp->type)) return false;
    const ComponentTypeInfo *ci = component_get_info(comp->type);
    if (!ci || terminal < 0 || terminal >= comp->num_terminals || terminal >= ci->num_terminals)
        return false;
    const char *nm = ci->terminals[terminal].name;
    if (!nm || !nm[0]) return false;
    if (comp->type == COMP_OTA && (!strcmp(nm, "-") || !strcmp(nm, "+"))) return false;     /* in the symbol */
    if (comp->type == COMP_7SEG_DISPLAY && comp->props.seven_seg.inline_inputs) return false;  /* its decoder names them */

    float tx = 0, ty = 0;
    component_get_terminal_pos(comp, terminal, &tx, &ty);
    float w = (float)strlen(nm) * CANVAS_TEXT_STEP;
    float lx, ly;
    if (comp->type == COMP_SOURCE_3PH && terminal >= 0 && terminal < 4) {
        /* Tuck A, B, C, N beside the generator's own leads so fan-out wires and
           the bottom ground on N stay completely clear. */
        static const float ax[4] = { 34.5f, 33.5f, 34.5f, -7.5f };
        static const float ay[4] = { -29.0f, -8.0f, 29.0f, 32.0f };
        float rx, ry;
        int rot = ((comp->rotation % 360) + 360) % 360;
        switch (rot) {
            case 90:  rx = -ay[terminal]; ry =  ax[terminal]; break;
            case 180: rx = -ax[terminal]; ry = -ay[terminal]; break;
            case 270: rx =  ay[terminal]; ry = -ax[terminal]; break;
            default:  rx =  ax[terminal]; ry =  ay[terminal]; break;
        }
        lx = comp->x + rx - w * 0.5f;
        ly = comp->y + ry - CANVAS_TEXT_PX * 0.5f;
    } else {
        float dx = tx - comp->x;
        /* Outboard of the pin and one line below it - the same rule render_pin_labels draws by.
           Beside a middle pin, whose wire leaves straight on. */
        lx = dx < 0 ? tx - w - 4 : dx > 0 ? tx + 4 : tx + 6;
        bool upright = dx == 0 || ((comp->type == COMP_7SEG_DISPLAY || comp->type == COMP_555_TIMER) && comp->rotation % 180);     /* its wire leaves up or down */
        ly = upright && ty < comp->y ? ty - 4 - CANVAS_TEXT_PX : ty + 4;     /* over the part, the other way */
    }
    if (name) *name = nm;
    if (x0) *x0 = lx;
    if (y0) *y0 = ly;
    if (x1) *x1 = lx + w;
    if (y1) *y1 = ly + CANVAS_TEXT_PX;
    return true;
}

/* The probe's voltage readout. Here rather than in render.c because --geom-test measures the box
   this text occupies and template_smoke does not link the renderer - the same reason
   render_component_value_label lives here. What is checked is then what is drawn. */
void render_volt_str(char *out, size_t n, double v) {
    double a = fabs(v);
    if (a < .005) snprintf(out, n, "0.00V");            /* and not -0.00V */
    else if (a < 999.995) snprintf(out, n, "%.2fV", v);
    else {
        double unit = a < 999950 ? 1e3 : a < 999.95e6 ? 1e6 : 1e9;
        snprintf(out, n, a / unit < 9999 ? "%.4g%sV" : "%.0f%sV", v / unit, unit < 1e6 ? "k" : unit < 1e9 ? "M" : "G");
    }
}

/* ---------------------------------------------------------------------------------------------
   Text on the canvas, and getting a probe's readout out of the way of it.

   The audit that finds text printed over other text could only see half the text: it walked
   components, and a probe is not a component. A probe draws its channel name by the grip and its
   live voltage at tip + (10, 10), and that put "0.09V" straight through the coupling capacitor's
   "10uF" on Common Emitter - on 47 of 188 templates, once the audit could finally see it.

   The readout is the thing that gives way. A value label is placed hard against the part it
   belongs to and a template's annotation was written where its author wanted it; a probe's number
   only has to be near its own tip. So it tries a short ladder of offsets around the tip and takes
   the first that is clear, and if none is clear it stays where it was rather than wandering off.
   --------------------------------------------------------------------------------------------- */

static const char *part_name(const Component *p) {
    const char *own = p->part[0] ? p->part : NULL;
    switch (p->type) {
        case COMP_NPN_BJT: return own ? own : "NPN";
        case COMP_PNP_BJT: return own ? own : "PNP";
        case COMP_NMOS:    return own ? own : "NMOS";
        case COMP_PMOS:    return own ? own : "PMOS";
        case COMP_MOS_BSIM3: return own ? own : p->props.bsim3.gate_only ? "GATE" : "BSIM3";
        case COMP_NJFET:   return "NJFET";
        case COMP_PJFET:   return "PJFET";
        case COMP_NPN_DARLINGTON: return "NPN-D";
        case COMP_PNP_DARLINGTON: return "PNP-D";
        default: return NULL;
    }
}

/* Half the width and the height of a part as it stands, from those of the upright one */
static void as_turned(int rotation, float *w, float *h) {
    float across = *w, up = *h;
    if (rotation % 90) *w = *h = .75f * (across + up);
    else if (rotation % 180) *w = up, *h = across;
}

/* A title stands on the line that leaves (x, y) of the upright symbol along (dx, dy), 3 clear of that point. On a
   turned part it still reads across, so it backs off by its width or by its height. */
typedef struct { ComponentType type; const char *text; signed char x, y, dx, dy; } SymbolTitle;
static const SymbolTitle TITLES[] = {
    { COMP_D_FLIPFLOP, "D FF", 0, -28, 0, -1 },       { COMP_JK_FLIPFLOP, "JK FF", 0, -28, 0, -1 },
    { COMP_T_FLIPFLOP, "T FF", 0, -28, 0, -1 },       { COMP_SR_LATCH, "SR LATCH", 0, -28, 0, -1 },
    { COMP_SHIFT_REG, "SHIFT 2", 0, -28, 0, -1 },     { COMP_MUX_2TO1, "MUX", 0, -28, 0, -1 },
    { COMP_DEMUX_1TO2, "DEMUX", 0, -28, 0, -1 },      { COMP_DECODER, "DECODER", 0, -28, 0, -1 },
    { COMP_HALF_ADDER, "HALF ADD", 0, -28, 0, -1 },   { COMP_FULL_ADDER, "FULL ADD", 0, -28, 0, -1 },
    { COMP_DAC, "DAC", 0, -28, 0, -1 },               { COMP_ADC, "ADC", 0, -28, 0, -1 },
    { COMP_PLL, "PLL", 0, -28, 0, -1 },               { COMP_MONOSTABLE, "ONE-SHOT", 0, -28, 0, -1 },
    { COMP_LM317, "LM317", 0, -25, 0, -1 },           { COMP_7805, "7805", 0, -25, 0, -1 },
    { COMP_TL431, "TL431", 0, -25, 0, -1 },           { COMP_VCO, "VCO", 0, -18, 0, -1 },
    { COMP_OPTOCOUPLER, "OPTO", 0, -25, 0, -1 },      { COMP_LED_ARRAY, "LED BAR", 0, 32, 0, 1 },
    { COMP_BCD_DECODER, NULL, 0, 65, 0, 1 },             { COMP_COUNTER, NULL, 0, -70, 0, -1 },
    { COMP_VOLTMETER, NULL, 0, -20, 0, -1 },          { COMP_AMMETER, NULL, 0, -22, 0, -1 },
    { COMP_PWL_SOURCE, "PWL", 0, 0, 0, 0 },           { COMP_EXPR_SOURCE, "f(t)", 0, 0, 0, 0 },
    { COMP_EXPR_CURRENT, "f(t)", 0, 0, 0, 0 },        { COMP_7SEG_DISPLAY, NULL, 0, 0, 0, 1 },
    { COMP_HEX_DISPLAY, "HEX", 0, 65, 0, 1 },         { COMP_BCD_DISPLAY, "BCD", 0, 65, 0, 1 },
    { COMP_14SEG_DISPLAY, NULL, 0, 88, 0, 1 },
    { COMP_SUBCIRCUIT, NULL, 0, 0, 0, 1 },            { COMP_VA, NULL, 0, 0, 0, 1 },
    { COMP_LOGIC_CELL, NULL, 0, 0, 0, 1 },
};

bool component_title(const Component *p, char *text, size_t cap, float box[4]) {
    const SymbolTitle *t = NULL;
    for (size_t k = 0; p && k < sizeof TITLES / sizeof TITLES[0]; k++) if (TITLES[k].type == p->type) t = &TITLES[k];
    if (!t || !cap) return false;
    float lx = t->x, ly = t->y, dx = t->dx, dy = t->dy, side, ox, oy;
    int turn = p->rotation, letters = 0;
    snprintf(text, cap, "%s", t->text ? t->text : "");
    switch (p->type) {
        case COMP_COUNTER:      /* over the package: a lead leaves under it */
            snprintf(text, cap, "CNT mod%d", p->props.counter.modulus > 0 ? p->props.counter.modulus : 10);
            break;
        case COMP_VOLTMETER: {
            double v = p->props.voltmeter.reading;
            if (fabs(v) >= 1000.0) snprintf(text, cap, "%.2fkV", v / 1000.0);
            else if (fabs(v) >= 1.0) render_volt_str(text, cap, v);
            else if (fabs(v) >= 0.001) snprintf(text, cap, "%.2fmV", v * 1000.0);
            else snprintf(text, cap, "%.2fuV", v * 1e6);
            letters = 9;
            break;
        }
        case COMP_AMMETER: {
            char value[24];
            format_engineering(circuit_ammeter_display(p), "A", value, sizeof value);
            snprintf(text, cap, "%s%s", p->props.ammeter.average_period > 0 ? "avg " : "", value);
            letters = p->props.ammeter.average_period > 0 ? 13 : 9;
            break;
        }
        case COMP_PWL_SOURCE: case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT:
            /* The leads are over and under an upright source, and its value is on the left. */
            if (turn % 180) { ly = -20; dy = -1; } else { lx = 20; dx = 1; }
            turn = 0;
            break;
        case COMP_7SEG_DISPLAY: {
            const ComponentTypeInfo *info = component_symbol_info(p);
            ly = info ? (float)info->height / 2 - 5 : 60;
            snprintf(text, cap, "%s", p->props.seven_seg.common_cathode ? "7SEG" : "7SEG CA");      /* common anode */
            break;
        }
        case COMP_14SEG_DISPLAY: snprintf(text, cap, "%s", p->props.display14.common_anode ? "14SEG CA" : "14SEG"); break;
        case COMP_BCD_DECODER:
            snprintf(text, cap, "%s", !p->props.bcd_decoder.bcd ? "HEX 7SEG" : p->props.bcd_decoder.active_low ? "74LS247" : "74LS248");
            break;
        case COMP_SUBCIRCUIT: {     /* its name is under it whichever way it is turned */
            const SubCircuitDef *def = subcircuit_find_def(p->props.subcircuit.def_id);
            const char *name = def && def->name[0] ? def->name : p->props.subcircuit.name;
            float w, h;
            subcircuit_size(p, &w, &h);
            as_turned(p->rotation / 90 * 90, &w, &h);
            ly = h / 2 - 4;
            snprintf(text, cap, "%s", name[0] ? name : "IC");
            turn = 0;
            break;
        }
        case COMP_VA: case COMP_LOGIC_CELL:
            va_pin_place(p->num_terminals, (p->num_terminals + 1) / 2 - 1, &side, &ly);
            ly += 10;
            snprintf(text, cap, "%s", p->type == COMP_VA ? p->props.va.module : logic_cell_word(p->props.logic_cell.kind));
            break;
        default: break;
    }
    if (!text[0]) return false;
    int len = (int)strlen(text);
    float half_w = .5f * CANVAS_TEXT_STEP * (float)(len > letters ? len : letters), half_h = .5f * CANVAS_TEXT_PX;
    float sx = lx, sy = ly;
    component_turn(sx, sy, turn, &lx, &ly);
    component_turn(dx, dy, turn, &ox, &oy);
    lx += p->x + ox * (half_w + 3);
    ly += p->y + oy * (half_h + 3);
    box[0] = lx - half_w; box[1] = ly - half_h;
    box[2] = lx + half_w; box[3] = ly + half_h;
    return true;
}

/* The box of a note, as it is wrapped and drawn. */
static bool note_box(const Component *t, float *x0, float *y0, float *x1, float *y1) {
    const char *str = t->props.text.text;
    int len = (int)strlen(str), fs = t->props.text.font_size;
    if (len <= 0) return false;
    if (fs < 1) fs = 1;
    if (fs > 3) fs = 3;
    if (mathtext_has_math(str)) {
        float mw = 0.0f, mh = 0.0f;
        mathtext_measure(str, fs, &mw, &mh);
        if (mw <= 0.0f || mh <= 0.0f) return false;
        *x0 = t->x; *x1 = t->x + mw;
        *y0 = t->y; *y1 = t->y + mh;
        return true;
    }
    int st[CANVAS_TEXT_MAX_LINES], ln[CANVAS_TEXT_MAX_LINES];
    int nl = label_wrap(str, CANVAS_TEXT_WRAP, st, ln, CANVAS_TEXT_MAX_LINES);
    int widest = 0;
    for (int k = 0; k < nl; k++) if (ln[k] > widest) widest = ln[k];
    if (nl <= 0) { widest = len; nl = 1; }
    *x0 = t->x; *x1 = t->x + (float)(CANVAS_TEXT_STEP * fs * widest);
    *y0 = t->y; *y1 = t->y + (float)((CANVAS_TEXT_ROW * (nl - 1) + CANVAS_TEXT_PX) * fs);
    return true;
}

static bool segment_in_box(float ax, float ay, float bx, float by, float x0, float y0, float x1, float y1) {
    float t0 = 0, t1 = 1, d[2] = { bx - ax, by - ay }, from[2] = { ax, ay }, lo[2] = { x0, y0 }, hi[2] = { x1, y1 };
    for (int k = 0; k < 2; k++) {
        if (fabsf(d[k]) < 1e-3f) {
            if (from[k] <= lo[k] || from[k] >= hi[k]) return false;
            continue;
        }
        float a = (lo[k] - from[k]) / d[k], b = (hi[k] - from[k]) / d[k];
        t0 = fmaxf(t0, fminf(a, b));
        t1 = fminf(t1, fmaxf(a, b));
    }
    return t0 < t1;
}

bool component_drawn_box(const Component *part, float *x0, float *y0, float *x1, float *y1) {
    if (part->type == COMP_TEXT || part->type == COMP_LABEL) return false;
    const ComponentTypeInfo *shape = component_symbol_info((Component *)part);
    if (!shape) return false;
    float w = shape->width * .325f, h = shape->height * .425f;      /* the leads take the rest of the box */
    if (subcircuit_size(part, &w, &h)) {
        w = w / 2 - 3; h = h / 2 - 3;           /* where its edge is drawn */
        as_turned(part->rotation / 90 * 90, &w, &h);
        *x0 = part->x - w; *x1 = part->x + w;
        *y0 = part->y - h; *y1 = part->y + h;
        return true;
    }
    if (part->type == COMP_CAPACITOR || part->type == COMP_CAPACITOR_ELEC) h = 14;
    if (part->type == COMP_555_TIMER) w = h = 30;
    if (part->type == COMP_LED_ARRAY) { w = 78; h = 22; }
    if (part->type == COMP_OPAMP || part->type == COMP_OPAMP_FLIPPED || part->type == COMP_OPAMP_REAL) h = shape->height * .5f;
    if (part->num_terminals == 2 && shape->terminals[0].dx == 0 && shape->terminals[1].dx == 0) {   /* upright: over and under */
        w = shape->width * .45f;
        h = shape->height * .325f;
    }
    as_turned(part->rotation, &w, &h);
    *x0 = part->x - w; *x1 = part->x + w;
    *y0 = part->y - h; *y1 = part->y + h;
    return true;
}

bool component_lead(const Component *part, int terminal, float *ax, float *ay, float *bx, float *by) {
    float x0, y0, x1, y1;
    if (terminal >= part->num_terminals || !component_drawn_box(part, &x0, &y0, &x1, &y1)) return false;
    component_get_terminal_pos((Component *)part, terminal, ax, ay);
    *bx = fminf(fmaxf(*ax, x0), x1);
    *by = fminf(fmaxf(*ay, y0), y1);
    return (*ax == part->x) != (*ay == part->y) && (*ax != *bx || *ay != *by);
}

/* What a name in this box would cover: wires, its own leads, other parts, notes. */
static int name_hits(const Circuit *c, const Component *part, float x0, float y0, float x1, float y1) {
    int hits = 0;
    x0 += 1; y0 += 1; x1 -= 1; y1 -= 1;
    for (int w = 0; w < c->num_wires; w++) {
        const Node *a = circuit_get_node((Circuit *)c, c->wires[w].start_node_id);
        const Node *b = circuit_get_node((Circuit *)c, c->wires[w].end_node_id);
        if (a && b && segment_in_box(a->x, a->y, b->x, b->y, x0, y0, x1, y1)) hits++;
    }
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (!p || p == part || fabsf(p->y - part->y) > 1000) continue;
        float ax, ay, bx, by;
        if (p->type == COMP_TEXT) {
            if (!note_box(p, &ax, &ay, &bx, &by)) continue;
        } else {
            const ComponentTypeInfo *shape = component_symbol_info(p);
            if (!shape) continue;
            float w = shape->width * .5f, h = shape->height * .5f;
            as_turned(p->rotation, &w, &h);
            ax = p->x - w; bx = p->x + w; ay = p->y - h; by = p->y + h;
        }
        if (ax < x1 && x0 < bx && ay < y1 && y0 < by) hits++;
    }
    for (int k = 0; k < part->num_terminals; k++) {
        float tx, ty;
        component_get_terminal_pos((Component *)part, k, &tx, &ty);
        bool diagonal = part->rotation % 90 != 0, turned = part->rotation % 180 != 0;       /* a lead comes in along the part, then turns */
        float in = part->type == COMP_NJFET || part->type == COMP_PJFET ? 0 : 12.0f / 20.0f, mx = turned && !diagonal ? tx : part->x + (tx - part->x) * in, my = turned ? part->y + (ty - part->y) * in : ty;
        if (segment_in_box(tx, ty, mx, my, x0, y0, x1, y1)) hits++;
    }
    return hits;
}

bool circuit_part_name(const Circuit *c, const Component *part, const char **name, float *x, float *y) {
    const char *nm = part ? part_name(part) : NULL;
    if (!nm) return false;
    float w = (float)CANVAS_TEXT_STEP * (float)strlen(nm);
    bool pair = part->type == COMP_NPN_DARLINGTON || part->type == COMP_PNP_DARLINGTON;
    float up = pair ? -34.0f : -28.0f, down = pair ? 23.0f : 17.0f;
    /* Between the leads first, then outside them, then under the part and beside it. */
    float at[][2] = { { -10, up }, { 10 - w, up }, { 4, up }, { -4 - w, up }, { 24, up }, { -24 - w, up },
                      { 10 - w, down }, { -10, down }, { 4, down }, { -4 - w, down }, { 24, down }, { -24 - w, down },
                      { 24, -5 }, { -24 - w, -5 } };
    int tries = (int)(sizeof at / sizeof at[0]), best = 0, fewest = 1 << 30;
    if (part->type == COMP_MOS_BSIM3) { at[0][0] = -12 - w; at[0][1] = -24; }
    for (int k = 0; c && k < tries && fewest > 0; k++) {
        float x0 = part->x + at[k][0], y0 = part->y + at[k][1];
        int hits = name_hits(c, part, x0, y0, x0 + w, y0 + CANVAS_TEXT_PX);
        if (hits < fewest) { fewest = hits; best = k; }
    }
    *name = nm;
    *x = part->x + at[best][0];
    *y = part->y + at[best][1];
    return true;
}

/* the static text: annotations, names, and the value labels; no probes */
static int canvas_static_boxes(const Circuit *c, CanvasTextBox *out, int max, int with_values) {
    int n = 0;
    for (int i = 0; i < c->num_components && n < max; i++) {
        Component *t = c->components[i];
        if (!t) continue;
        /* Pin names are part of the symbol, drawn whether or not values are shown. */
        if (label_part_shows_pin_names(t->type)) {
            for (int k = 0; k < t->num_terminals && n < max; k++) {
                const char *nm = NULL;
                float a0, b0, a1, b1;
                if (!label_pin_name_box(t, k, &nm, &a0, &b0, &a1, &b1)) continue;
                out[n].x0 = a0; out[n].y0 = b0; out[n].x1 = a1; out[n].y1 = b1;
                snprintf(out[n].s, sizeof out[n].s, "%.20s", nm);
                out[n].is_value = 1;   /* a readout may be moved out of its way, not vice versa */
                out[n].owner = t;
                n++;
            }
        }
        if (n < max && component_title(t, out[n].s, sizeof out[n].s, &out[n].x0)) {     /* the four numbers of the box */
            out[n].is_value = 1; out[n].owner = t;
            n++;
        }
        const char *name;
        float nx, ny;
        if (n < max && circuit_part_name(c, t, &name, &nx, &ny)) {      /* drawn with or without the values */
            out[n].x0 = nx; out[n].x1 = nx + (float)CANVAS_TEXT_STEP * (float)strlen(name);
            out[n].y0 = ny; out[n].y1 = ny + (float)CANVAS_TEXT_PX;
            snprintf(out[n].s, sizeof out[n].s, "%.20s", name);
            out[n].is_value = 1; out[n].owner = t;
            if (++n >= max) break;
        }
        if (t->type != COMP_TEXT && !with_values) continue;
        if (t->type == COMP_TEXT) {
            if (!note_box(t, &out[n].x0, &out[n].y0, &out[n].x1, &out[n].y1)) continue;
            snprintf(out[n].s, sizeof out[n].s, "%.20s", t->props.text.text);
            out[n].is_value = 0; out[n].owner = t;
            n++;
        } else {
            char buf[96]; float lx, ly;
            int size = circuit_value_label(c, t, buf, sizeof buf, &lx, &ly);
            if (!size) continue;
            int len = (int)strlen(buf);
            if (len <= 0) continue;
            out[n].x0 = lx; out[n].x1 = lx + (float)(size * len) * CANVAS_TEXT_STEP / CANVAS_TEXT_PX;
            out[n].y0 = ly; out[n].y1 = ly + (float)CANVAS_TEXT_PX;
            snprintf(out[n].s, sizeof out[n].s, "%.20s", buf);
            out[n].is_value = 1; out[n].owner = t;
            n++;
            SweepReading now[2];
            for (int k = 0, lines = circuit_sweep_readings(c, t, 0, now); k < lines && n < max; k++, n++) {
                out[n].x0 = now[k].room_x; out[n].x1 = now[k].room_x + now[k].room_w;
                out[n].y0 = now[k].y; out[n].y1 = now[k].y + (float)CANVAS_TEXT_PX;
                snprintf(out[n].s, sizeof out[n].s, "%.20s", now[k].s);
                out[n].is_value = 1; out[n].owner = t;
            }
        }
    }
    return n;
}

/* the probe's channel name, at its home position by the grip - the far end of the handle */
static const char *probe_name_home(const Probe *p, const ProbePlace *at, float *x, float *y) {
    const char *name = p->label[0] ? p->label : "CH?";
    *x = p->x + (at->body_x < 0 ? at->body_x - 18 : at->body_x + 18 - (float)CANVAS_TEXT_STEP * (float)strlen(name));
    *y = p->y + at->body_y + 5;
    return name;
}

void probe_cable(const ProbePlace *at, float bend[2], float end[2]) {
    float length = sqrtf(at->body_x * at->body_x + at->body_y * at->body_y), ux = at->body_x / length, uy = at->body_y / length;
    float side = ux * uy > 0 ? 1.0f : -1.0f;
    bend[0] = at->body_x + ux * 7 + uy * 7 * side;  bend[1] = at->body_y + uy * 7 - ux * 7 * side;
    end[0] = at->body_x + ux * 8 + uy * 18 * side;  end[1] = at->body_y + uy * 8 - ux * 18 * side;
}

float probe_depth(const Probe *p, const ProbePlace *at, float x0, float y0, float x1, float y1) {
    float deepest = 0;
    for (int k = 6; k <= 20; k++) {
        float x = p->x + at->body_x * k / 20, y = p->y + at->body_y * k / 20;
        float r = (k == 20) ? (PROBE_BODY_R + 2.5f) : PROBE_BODY_R;
        deepest = fmaxf(deepest, fminf(fminf(x - x0, x1 - x), fminf(y - y0, y1 - y)) + r);
    }
    /* the finger guard, a crossbar 10 up the needle */
    float long_ = sqrtf(at->body_x * at->body_x + at->body_y * at->body_y), ux = at->body_x / long_, uy = at->body_y / long_;
    for (int side = -1; side <= 1; side += 2) {
        float x = p->x + ux * 10 - uy * 6 * (float)side, y = p->y + uy * 10 + ux * 6 * (float)side;
        deepest = fmaxf(deepest, fminf(fminf(x - x0, x1 - x), fminf(y - y0, y1 - y)) + 2);
    }
    float bend[2], end[2];
    probe_cable(at, bend, end);
    for (int k = 0; k <= 4; k++) {
        float x = p->x + bend[0] + (end[0] - bend[0]) * (float)k / 4, y = p->y + bend[1] + (end[1] - bend[1]) * (float)k / 4;
        deepest = fmaxf(deepest, fminf(fminf(x - x0, x1 - x), fminf(y - y0, y1 - y)) + 2);
    }
    return deepest;
}

/* The parts and wires around a place, which text should not cover. */
enum { AROUND_PARTS = 64, AROUND_WIRES = 192 };     /* a lead is a wire here */
typedef struct {
    CanvasTextBox part[AROUND_PARTS];
    struct { float ax, ay, bx, by; } wire[AROUND_WIRES];
    int parts, wires;
} Surroundings;

static void reach_symbol(float box[4], const Component *p);
static void look_around(const Circuit *c, float x, float y, float far, const Component *own, Surroundings *s) {
    s->parts = s->wires = 0;
    for (int i = 0; i < c->num_components && s->parts < AROUND_PARTS; i++) {
        CanvasTextBox *b = &s->part[s->parts];
        for (int k = 0; c->components[i] && c->components[i] != own && k < c->components[i]->num_terminals && s->wires < AROUND_WIRES; k++) {
            float ax, ay, bx, by;
            if (!component_lead(c->components[i], k, &ax, &ay, &bx, &by) ||
                !segment_in_box(ax, ay, bx, by, x - far, y - far, x + far, y + far)) continue;
            s->wire[s->wires].ax = ax; s->wire[s->wires].ay = ay;
            s->wire[s->wires].bx = bx; s->wire[s->wires++].by = by;
        }
        if (!c->components[i] || c->components[i] == own || !component_drawn_box(c->components[i], &b->x0, &b->y0, &b->x1, &b->y1)) continue;
        float box[4] = { b->x0, b->y0, b->x1, b->y1 };
        reach_symbol(box, c->components[i]);
        b->x0 = box[0]; b->y0 = box[1]; b->x1 = box[2]; b->y1 = box[3];
        if (b->x0 < x + far && b->x1 > x - far && b->y0 < y + far && b->y1 > y - far) s->parts++;
    }
    for (int i = 0; i < c->num_wires && s->wires < AROUND_WIRES; i++) {
        const Node *a = circuit_get_node((Circuit *)c, c->wires[i].start_node_id);
        const Node *b = circuit_get_node((Circuit *)c, c->wires[i].end_node_id);
        if (!a || !b || !segment_in_box(a->x, a->y, b->x, b->y, x - far, y - far, x + far, y + far)) continue;
        s->wire[s->wires].ax = a->x; s->wire[s->wires].ay = a->y;
        s->wire[s->wires].bx = b->x; s->wire[s->wires++].by = b->y;
    }
}

/* What text in this box would cover. Other text is worst, then a part, then a wire. */
static float text_cost(const Surroundings *s, const CanvasTextBox *b, int n, float x, float y, float w) {
    float x1 = x + w, y1 = y + CANVAS_TEXT_PX, cost = 0;
    for (int i = 0; i < n + s->parts; i++) {
        const CanvasTextBox *o = i < n ? &b[i] : &s->part[i - n];
        float slack = i < n ? .5f : 1.f, side = i < n ? 2.f : 0.f;
        if (i < n && o->x0 < x1 && x < o->x1 && o->y0 < y1 + 2 && y < o->y1 + 2) cost += 3;         /* lines that touch */
        if (o->y0 >= y1 - slack || y >= o->y1 - slack) continue;
        if (o->x0 < x1 - side && x < o->x1 - side) cost += i < n ? 40 : 12;
        else if (i < n && o->x0 < x1 + 4 && x < o->x1 + 4) cost += 4;       /* two values that read as one */
    }
    for (int i = 0; i < s->wires; i++)
        cost += 2 * segment_in_box(s->wire[i].ax, s->wire[i].ay, s->wire[i].bx, s->wire[i].by, x - 1, y + 1, x1 + 1, y1 - .5f);      /* letters stand on the lower edge */
    return cost;
}

static void add_box(CanvasTextBox *b, int *n, int max, float x0, float y0, float x1, float y1) {
    if (*n < max) b[(*n)++] = (CanvasTextBox){ .x0 = x0, .y0 = y0, .x1 = x1, .y1 = y1, .is_value = 1 };
}

/* The text a value has to leave alone: notes, names, and where the values of the parts before it would like to be. */
static int text_near(const Circuit *c, const Component *part, CanvasTextBox *b, int max) {
    int n = 0;
    bool before = true;
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        float x0, y0, x1, y1;
        if (p == part) before = false;
        if (!p) continue;
        if (p->type == COMP_TEXT) {
            if (p->y < part->y + 90 && p->y > part->y - 400 && p->x < part->x + 260 && note_box(p, &x0, &y0, &x1, &y1))
                add_box(b, &n, max, x0, y0, x1, y1);
            continue;
        }
        if (fabsf(p->x - part->x) > 400 || fabsf(p->y - part->y) > 160) continue;
        for (int k = 0; label_part_shows_pin_names(p->type) && k < p->num_terminals; k++)
            if (label_pin_name_box(p, k, NULL, &x0, &y0, &x1, &y1)) add_box(b, &n, max, x0, y0, x1, y1);
        char title[64];
        float box[4];
        if (component_title(p, title, sizeof title, box)) add_box(b, &n, max, box[0], box[1], box[2], box[3]);
        const char *name;
        if (circuit_part_name(c, p, &name, &x0, &y0))
            add_box(b, &n, max, x0, y0, x0 + (float)CANVAS_TEXT_STEP * (float)strlen(name), y0 + CANVAS_TEXT_PX);
        char value[96];
        if (before && render_component_value_label(p, value, sizeof value, &x0, &y0))
            add_box(b, &n, max, x0, y0, x0 + (float)CANVAS_TEXT_STEP * (float)strlen(value), y0 + CANVAS_TEXT_PX);
    }
    return n;
}

/* How many letters a value may come to while the circuit runs */
static int value_room(const Component *part, const char *value) {
    int room = (int)strlen(value);
    if (part->type != COMP_RESISTOR || !part->props.resistor.high_power) return room;
    if (part->props.resistor.power_dissipated > 0)
        while (room > 0 && value[room - 1] != ' ') room--;        /* the watts are what comes last */
    else room += 2;
    return room + 6;
}

int circuit_value_label(const Circuit *c, const Component *part, char *buf, size_t cap, float *x, float *y) {
    if (!render_component_value_label(part, buf, cap, x, y)) return 0;
    if (!c) return CANVAS_TEXT_PX;
    static Surroundings around;
    CanvasTextBox text[96];
    look_around(c, part->x, part->y, 260, part, &around);
    int n = text_near(c, part, text, 96);

    /* A power resistor shows its watts while it runs. Keep room for them, so that nothing moves when they appear. */
    int len = (int)strlen(buf), room = value_room(part, buf);
    const ComponentTypeInfo *shape = component_symbol_info((Component *)part);
    float w = shape ? shape->width * .5f : 30, h = shape ? shape->height * .5f : 20;
    if (shape) as_turned(part->rotation, &w, &h);
    float home_x = *x, home_y = *y, least = 1e30f;
    int size = CANVAS_TEXT_PX;
    bool tall = h > w;
    for (int k = 0; k < 28; k++) {
        static const signed char dy[7] = { 0, 0, -14, 14, -14, 14, -26 };
        int cell = k < 14 ? CANVAS_TEXT_PX : 8, j = k % 14;     /* smaller text is the way out of a tight bay */
        float step = (float)(cell * CANVAS_TEXT_STEP) / CANVAS_TEXT_PX, wide = step * len, all = step * room, at_x = home_x, at_y = home_y, right = 0;
        if (tall) {             /* beside the part, on its usual side or the other, then a line up or down */
            bool left = (home_x < part->x) != (j % 2 == 1);
            if (j >= 7) { left = !left; j -= 7; }
            at_x = left ? part->x - w - 4 - wide : part->x + w + 4;
            at_y = home_y + dy[j];
            if (left) right = all - wide;
        } else if (j) {         /* under or over it, from its left end, its middle or its right end */
            bool over = (home_y < part->y) != (j % 2 == 1);
            int along = j / 2 % 3, out = j / 6 * 12;
            at_x = along == 0 ? home_x : along == 1 ? part->x - all / 2 : part->x + w - 4 - all;
            at_y = over ? part->y - h - CANVAS_TEXT_PX - 3 - (float)out : part->y + h + 3 + (float)out;
        }
        float cost = text_cost(&around, text, n, at_x - right, at_y, all) + (k ? .3f + .01f * (float)k : 0) + (cell < CANVAS_TEXT_PX ? .5f : 0);
        if (cost >= least) continue;
        least = cost;
        *x = at_x; *y = at_y;
        size = cell;
        if (cost < .3f) break;
    }
    return size;
}

int circuit_sweep_readings(const Circuit *c, const Component *part, double time, SweepReading out[2]) {
    if (part->type != COMP_AC_VOLTAGE) return 0;
    const SweepConfig *f = &part->props.ac_voltage.frequency_sweep, *a = &part->props.ac_voltage.amplitude_sweep;
    char value[96];
    float x = part->x, y = part->y;
    int n = 0;
    if (!f->enabled && !a->enabled) return 0;
    int size = circuit_value_label(c, part, value, sizeof value, &x, &y);
    float right = x + (float)(size * (int)strlen(value)) * CANVAS_TEXT_STEP / CANVAS_TEXT_PX;
    bool left = right <= part->x;
    if (f->enabled) {
        double hz = sweep_get_value(f, part->props.ac_voltage.frequency, time);
        if (hz >= 1e6) snprintf(out[n].s, sizeof out[n].s, "f=%.2fMHz", hz / 1e6);
        else if (hz >= 1e3) snprintf(out[n].s, sizeof out[n].s, "f=%.2fkHz", hz / 1e3);
        else snprintf(out[n].s, sizeof out[n].s, "f=%.1fHz", hz);
        out[n++].room_w = 11 * CANVAS_TEXT_STEP;        /* f=100.00kHz */
    }
    if (a->enabled) {
        snprintf(out[n].s, sizeof out[n].s, "A=%.2fV", sweep_get_value(a, part->props.ac_voltage.amplitude, time));
        out[n++].room_w = 9 * CANVAS_TEXT_STEP;         /* A=100.00V */
    }
    for (int i = 0; i < n; i++) {
        float w = (float)CANVAS_TEXT_STEP * (float)strlen(out[i].s);
        out[i].room_w = fmaxf(out[i].room_w, w);
        out[i].room_x = left ? right - out[i].room_w : x;
        out[i].x = left ? right - w : x;
        out[i].y = y + (float)((i + 1) * (CANVAS_TEXT_PX + 2));
    }
    return n;
}

/* Which way a probe leans, and its name with it: up and to the left unless that covers more than another way. */
static void place_probe(const Probe *p, const Surroundings *s, const CanvasTextBox *b, int n, ProbePlace *at) {
    static const float way[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    /* Outwards is positive. Text at the grip would cross the barrel, so past its end first. */
    static const float out[8] = { 0, 28, 0, 0, 0, 14, -14, 0 }, up[8] = { 24, 0, 0, 14, -14, 0, 0, 28 };
    float least = 1e30f;
    for (int d = 0; d < 4; d++) {
        ProbePlace here = { .body_x = way[d][0] * PROBE_BODY_X, .body_y = way[d][1] * PROBE_BODY_Y };
        float body = d ? 1.5f : 0, hx, hy;
        for (int k = 0; k < n + s->parts; k++) {
            const CanvasTextBox *o = k < n ? &b[k] : &s->part[k - n];
            body += (k < n ? 5 : .5f) * probe_depth(p, &here, o->x0, o->y0, o->x1, o->y1);
        }
        float w = (float)CANVAS_TEXT_STEP * (float)strlen(probe_name_home(p, &here, &hx, &hy));
        for (int k = 0; k < 10; k++) {
            float x = hx + out[k % 8] * way[d][0], y = hy + (d < 2 ? -up[k % 8] : (k ? up[k % 8] : 6));
            if (k >= 8) {       /* a long name ends beside the probe, or it runs back over the wire */
                x = way[d][0] < 0 ? p->x - 8 - w : p->x + 8;
                y = hy + way[d][1] * (k == 8 ? 24 : 34);
            }
            float cost = body + text_cost(s, b, n, x, y, w) + .01f * k;
            if (probe_depth(p, &here, x, y, x + w, y + CANVAS_TEXT_PX) >= 3) cost += 40;
            if (cost >= least) continue;
            least = cost;
            *at = here;
            at->name_x = x;
            at->name_y = y;
        }
    }
}

void circuit_probe_places(const Circuit *c, ProbePlace out[MAX_PROBES]) {
    if (!c) return;
    enum { MAX_B = 512 };
    static CanvasTextBox b[MAX_B];
    static Surroundings around[MAX_PROBES];
    static NetTag tag[MAX_NODES];
    int n = canvas_static_boxes(c, b, MAX_B, 1), probes = c->num_probes < MAX_PROBES ? c->num_probes : MAX_PROBES;
    for (int i = 0, tags = probes ? circuit_net_tags(c, tag, MAX_NODES) : 0; i < tags; i++) add_box(b, &n, MAX_B, tag[i].x0, tag[i].y0, tag[i].x1, tag[i].y1);

    /* Each one placed is in the way of the next, so two probes on a node do not step into the same space. */
    for (int i = 0; i < probes; i++) {
        const Probe *p = &c->probes[i];
        look_around(c, p->x, p->y, 130, NULL, &around[i]);
        place_probe(p, &around[i], b, n, &out[i]);
        for (int k = 8; k <= 20; k += 4) {
            float x = p->x + out[i].body_x * k / 20, y = p->y + out[i].body_y * k / 20;
            add_box(b, &n, MAX_B, x - 5, y - 5, x + 5, y + 5);
        }
        add_box(b, &n, MAX_B, out[i].name_x, out[i].name_y,
                out[i].name_x + (float)CANVAS_TEXT_STEP * (float)strlen(p->label[0] ? p->label : "CH?"), out[i].name_y + CANVAS_TEXT_PX);
    }
    /* The voltages last: their length changes as the circuit runs, and nothing else should move with it. */
    for (int i = 0; i < probes; i++) {
        static const struct { signed char left, dx, dy; } step[] = {
            { 0, 0, 0 }, { 0, 0, -32 }, { 0, 0, 16 }, { 1, 0, 0 }, { 1, 0, -32 }, { 0, 0, -44 }, { 0, 0, 28 }, { 1, 0, 16 },
            { 1, 0, -44 }, { 0, -20, 0 }, { 0, -20, -32 }, { 0, -20, 16 }, { 0, 16, 0 }, { 0, 16, -32 }, { 0, -20, 28 }, { 1, 0, 28 },
            { 0, 32, 16 }, { 0, 32, -32 }, { 1, -16, 0 }, { 1, -16, -32 }, { 0, 0, -26 }, { 1, 0, -26 }, { 0, 0, 8 }, { 1, 0, 8 },
            { 0, 0, 40 }, { 1, 0, 40 }, { 0, 0, -56 }, { 1, 0, -56 }, { 0, 32, 0 }, { 0, 48, 0 }, { 0, 48, -32 }, { 0, 48, 16 }, { 0, 6, 0 }
        };
        const Probe *p = &c->probes[i];
        char vs[16];
        render_volt_str(vs, sizeof vs, p->voltage);
        enum { ROOM = 8 };              /* -123.45V */
        float w = (float)CANVAS_TEXT_STEP * (float)strlen(vs), room = fmaxf(w, CANVAS_TEXT_STEP * ROOM), least = 1e30f;
        for (int k = 0; k < (int)(sizeof step / sizeof step[0]) && least >= 1; k++) {
            /* A vertical load can start just below the probe. Leave room for its body. */
            float x = p->x + (step[k].left ? -10 - room : 16) + step[k].dx, y = p->y + 10 + step[k].dy;
            float cost = text_cost(&around[i], b, n, x, y, room) + .01f * k;
            if (cost >= least) continue;
            least = cost;
            out[i].volt_x = step[k].left ? x + room - w : x;
            out[i].volt_y = y;
            out[i].room_x = x;
            out[i].room_w = room;
        }
        add_box(b, &n, MAX_B, out[i].room_x, out[i].volt_y, out[i].room_x + room, out[i].volt_y + CANVAS_TEXT_PX);
    }
}

int circuit_probe_at(const Circuit *c, float wx, float wy) {
    ProbePlace at[MAX_PROBES];
    circuit_probe_places(c, at);
    for (int i = 0; i < c->num_probes && i < MAX_PROBES; i++) {
        float dx = at[i].body_x, dy = at[i].body_y, x = wx - c->probes[i].x, y = wy - c->probes[i].y;
        float t = (x * dx + y * dy) / (dx * dx + dy * dy);
        t = t < 0 ? 0 : t > 1 ? 1 : t;
        if ((x - t * dx) * (x - t * dx) + (y - t * dy) * (y - t * dy) < 15 * 15) return i;
    }
    return -1;
}

int canvas_text_boxes(const Circuit *c, CanvasTextBox *out, int max, int with_values) {
    int n = canvas_static_boxes(c, out, max, with_values);
    if (!with_values) return n;   /* the annotations-only set is read for its owner pointers */

    ProbePlace at[MAX_PROBES];
    circuit_probe_places(c, at);

    for (int i = 0; i < c->num_probes && i < MAX_PROBES && n < max; i++) {
        const Probe *p = &c->probes[i];

        char vs[16];
        render_volt_str(vs, sizeof vs, p->voltage);
        int vlen = (int)strlen(vs);
        if (vlen > 0) {
            out[n].x0 = at[i].volt_x; out[n].x1 = at[i].volt_x + (float)CANVAS_TEXT_STEP * vlen;
            out[n].y0 = at[i].volt_y; out[n].y1 = at[i].volt_y + (float)CANVAS_TEXT_PX;
            snprintf(out[n].s, sizeof out[n].s, "%.20s", vs);
            out[n].is_value = 1; out[n].owner = NULL;
            n++;
        }
        if (n >= max) break;

        const char *nm = p->label[0] ? p->label : "CH?";
        out[n].x0 = at[i].name_x; out[n].x1 = at[i].name_x + (float)CANVAS_TEXT_STEP * (float)strlen(nm);
        out[n].y0 = at[i].name_y; out[n].y1 = at[i].name_y + (float)CANVAS_TEXT_PX;
        snprintf(out[n].s, sizeof out[n].s, "%.20s", nm);
        out[n].is_value = 1; out[n].owner = NULL;
        n++;
    }
    return n;
}

static void reach(float box[4], float x0, float y0, float x1, float y1) {
    box[0] = fminf(box[0], x0); box[1] = fminf(box[1], y0);
    box[2] = fmaxf(box[2], x1); box[3] = fmaxf(box[3], y1);
}

/* ---- the names of nets ---- */

#define TAG_STEM 9.0f
#define TAG_PAD 4.0f            /* from the edge of the flag to its letters */

/* Where the flag may hang: the side, how much longer the stem is, and over or under a pin whether the flag starts or
   ends there instead of being centred on it. */
static void hang_tag(NetTag *t, int side, float longer, int along) {
    float w = t->ground ? 16.0f : (float)CANVAS_TEXT_STEP * (float)strlen(t->node->name) + 2 * TAG_PAD;
    float h = t->ground ? 9.0f : CANVAS_TEXT_PX + 6.0f, stem = TAG_STEM + longer;
    if (t->ground && side < 2) { float turned = w; w = h; h = turned; }
    float x = t->node->x, y = t->node->y;
    t->side = side;
    t->x0 = side == 0 ? x - stem - w : side == 1 ? x + stem : along < 0 ? x - w + 6 : along > 0 ? x - 6 : x - w / 2;
    t->y0 = side == 2 ? y - stem - h : side == 3 ? y + stem : y - h / 2;
    t->x1 = t->x0 + w;
    t->y1 = t->y0 + h;
}

/* What the flag and its stem would cover: text and other flags are worst, then a part, then a wire. */
static float tag_cost(const NetTag *t, const Surroundings *s, const CanvasTextBox *text, int texts, const NetTag *other, int others) {
    float cost = 0, x = t->node->x, y = t->node->y;
    float ex = t->side == 0 ? t->x1 : t->side == 1 ? t->x0 : x, ey = t->side == 2 ? t->y1 : t->side == 3 ? t->y0 : y;
    x += (ex - x) * .15f; y += (ey - y) * .15f;         /* it may touch what its pin is on */
    for (int i = 0; i < texts; i++) {
        if (text[i].x0 < t->x1 + 2 && t->x0 < text[i].x1 + 2 && text[i].y0 < t->y1 + 1 && t->y0 < text[i].y1 + 1) cost += 40;
        if (segment_in_box(t->node->x, t->node->y, ex, ey, text[i].x0, text[i].y0, text[i].x1, text[i].y1)) cost += 20;
    }
    for (int i = 0; i < others; i++) {
        const NetTag *o = &other[i];
        if (o->x0 < t->x1 + 2 && t->x0 < o->x1 + 2 && o->y0 < t->y1 + 2 && t->y0 < o->y1 + 2) cost += 40;
        if (segment_in_box(x, y, ex, ey, o->x0 + 1, o->y0 + 1, o->x1 - 1, o->y1 - 1)) cost += 20;
    }
    for (int i = 0; i < s->parts; i++) {
        const CanvasTextBox *o = &s->part[i];
        if (o->x0 < t->x1 && t->x0 < o->x1 && o->y0 < t->y1 && t->y0 < o->y1) cost += 12;
        if (segment_in_box(x, y, ex, ey, o->x0 + 1, o->y0 + 1, o->x1 - 1, o->y1 - 1)) cost += 8;
    }
    for (int i = 0; i < s->wires; i++) {
        if (segment_in_box(s->wire[i].ax, s->wire[i].ay, s->wire[i].bx, s->wire[i].by, t->x0 - 1, t->y0 - 1, t->x1 + 1, t->y1 + 1)) cost += 6;
        if (segment_in_box(s->wire[i].ax, s->wire[i].ay, s->wire[i].bx, s->wire[i].by, fminf(x, ex) - .5f, fminf(y, ey) - .5f, fmaxf(x, ex) + .5f, fmaxf(y, ey) + .5f)) cost += 5;
    }
    return cost;
}

/* The pins beside it have tags as well. It keeps off them, and leaves the ones whose tags are still to come, the first
   `waiting` of them, a way out. */
static float pins_cost(const NetTag *t, const Node *const *pin, int pins, int waiting) {
    float cost = 0, x = t->node->x, y = t->node->y;
    for (int i = 0; i < pins; i++) {
        float px = pin[i]->x, py = pin[i]->y;
        bool on_box = px > t->x0 - 4 && px < t->x1 + 4 && py > t->y0 - 4 && py < t->y1 + 4;
        bool on_stem = t->side < 2 ? fabsf(py - y) < 4 && (px - x) * (t->x0 - x) > 0 && fabsf(px - x) < fminf(fabsf(t->x0 - x), fabsf(t->x1 - x))
                                   : fabsf(px - x) < 4 && (py - y) * (t->y0 - y) > 0 && fabsf(py - y) < fminf(fabsf(t->y0 - y), fabsf(t->y1 - y));
        if (on_box || on_stem) cost += 10;
        else if (i < waiting && t->side >= 2 && fabsf(py - y) < 4 && px > t->x0 + 1 && px < t->x1 - 1) cost += 3;
    }
    return cost;
}

static unsigned long long mix(unsigned long long key, const void *data, size_t size) {
    const unsigned char *at = data;
    for (size_t i = 0; i < size; i++) key = (key ^ at[i]) * 1099511628211ull;
    return key;
}

/* Everything the places of the names hang on: where parts, wires and points are, and how long the texts of the parts are.
   Where those texts go takes far longer to find out, and follows from this. */
static unsigned long long tags_key(const Circuit *c, int max) {
    const int sizes[4] = { c->num_nodes, c->num_wires, c->num_components, max };
    unsigned long long key = mix(14695981039346656037ull, sizes, sizeof sizes);
    for (int i = 0; i < c->num_nodes; i++) {
        const Node *node = &c->nodes[i];
        const float at[4] = { (float)node->id, node->x, node->y, node->is_ground ? 1.0f : 0.0f };
        key = mix(mix(key, at, sizeof at), node->name, strlen(node->name) + 1);
    }
    for (int i = 0; i < c->num_wires; i++) {
        const int ends[2] = { c->wires[i].start_node_id, c->wires[i].end_node_id };
        key = mix(key, ends, sizeof ends);
    }
    for (int i = 0; i < c->num_components; i++) {
        const Component *p = c->components[i];
        const int kind[4] = { p->type, p->rotation, p->num_terminals, p->type == COMP_SUBCIRCUIT ? p->props.subcircuit.def_id : 0 };
        const float at[2] = { p->x, p->y };
        key = mix(mix(mix(key, kind, sizeof kind), at, sizeof at), p->node_ids, sizeof p->node_ids[0] * (size_t)p->num_terminals);
        char text[96];
        float box[4] = { 0 }, x = 0, y = 0;
        SweepReading now[2];
        int room[3] = { 0, 0, 0 };
        if (p->type == COMP_TEXT) note_box(p, &box[0], &box[1], &box[2], &box[3]);
        else {
            if (component_title(p, text, sizeof text, box)) room[0] = (int)strlen(text);
            if (render_component_value_label(p, text, sizeof text, &x, &y)) room[1] = value_room(p, text);
            room[2] = circuit_sweep_readings(c, p, 0, now);
        }
        key = mix(mix(mix(key, box, sizeof box), room, sizeof room), p->part, strlen(p->part) + 1);
        key = mix(key, p->label, strlen(p->label) + 1);
    }
    return key;
}

int circuit_net_tags(const Circuit *c, NetTag *out, int max) {
    enum { TEXTS = 4096, NEAR_BY = 64, MANY = 2048 };
    static unsigned char side[MAX_NODES], joined[MAX_NODES];
    static CanvasTextBox text[TEXTS], close_by[NEAR_BY];
    static Surroundings around;
    int n = 0;
    for (int i = 0; i < c->num_nodes && n < max; i++) {
        const Node *node = &c->nodes[i];
        if (node->name[0]) out[n++] = (NetTag){ .node = node, .ground = !strcmp(node->name, "0") };
    }
    if (!n) return 0;

    /* Every frame asks, and the answer changes only when something was moved, joined or named. */
    static struct { const Node *nodes; unsigned long long key; int count; NetTag tag[MAX_NODES]; } known[2];    /* the sheet, and a block that is open over it */
    static int latest;
    const int slot = known[0].nodes == c->nodes ? 0 : known[1].nodes == c->nodes ? 1 : !latest;
    const unsigned long long key = tags_key(c, max);
    latest = slot;
    if (known[slot].nodes == c->nodes && known[slot].key == key) {
        memcpy(out, known[slot].tag, sizeof *out * (size_t)known[slot].count);
        return known[slot].count;
    }
    const int texts = canvas_static_boxes(c, text, TEXTS, 1);

    /* Away from its part, as far as that is one way: the ends of a resistor, the pins of a block, which stand close
       below each other. Above for the rest. */
    memset(side, 2, sizeof side);
    memset(joined, 0, sizeof joined);
    for (int i = 0; i < c->num_wires; i++) {
        int a = c->wires[i].start_node_id, b = c->wires[i].end_node_id;
        if (a > 0 && a < MAX_NODES) joined[a] = 1;
        if (b > 0 && b < MAX_NODES) joined[b] = 1;
    }
    for (int i = 0; i < c->num_components; i++) {
        /* Clockwise from the left, and the quarter turns of each pin. */
        static const unsigned char around_it[4] = {0, 2, 1, 3}, quarter[4] = {0, 2, 1, 3}, bsim3[4] = {0, 1, 3, 2};
        const Component *p = c->components[i];
        const SubCircuitDef *def = p->type == COMP_SUBCIRCUIT ? subcircuit_find_def(p->props.subcircuit.def_id) : NULL;
        int turned = p->rotation / 90 % 4 + 4;
        for (int t = 0; t < p->num_terminals; t++) {
            int id = p->node_ids[t], from_left;
            if (id <= 0 || id >= MAX_NODES) continue;
            if (p->type == COMP_GROUND) joined[id] = 1;
            if (def && t < def->num_pins) from_left = quarter[def->pins[t].side & 3];
            else if (p->type == COMP_VA || p->type == COMP_LOGIC_CELL) from_left = t < (p->num_terminals + 1) / 2 ? 0 : 2;
            else if (p->type == COMP_MOS_BSIM3 && t < 4) from_left = bsim3[t];          /* its body pin is right below its drain */
            else {
                float x, y, box[4];
                component_get_terminal_pos((Component *)p, t, &x, &y);
                if (!component_drawn_box(p, &box[0], &box[1], &box[2], &box[3])) continue;
                side[id] = fmaxf(box[0] - x, x - box[2]) > fmaxf(box[1] - y, y - box[3]) ? (x < p->x ? 0 : 1) : y > p->y ? 3 : 2;
                continue;
            }
            side[id] = around_it[(from_left + turned) % 4];
        }
    }
    int kept = 0;
    for (int i = 0; i < n; i++) {
        /* The ground's own symbol says it already, and so does the wire that leads there. */
        const Node *node = out[i].node;
        int id = node->id;
        if (id <= 0 || id >= MAX_NODES || (out[i].ground && joined[id]) || (!out[i].ground && node->is_ground)) continue;
        NetTag t = out[i], best = t;
        if (n > MANY) {         /* nobody reads thousands at a time, and a look at what is around each takes seconds */
            hang_tag(&t, t.ground ? 3 : side[id], 0, 0);
            out[kept++] = t;
            continue;
        }
        float least = 1e30f, far = 175 + (float)CANVAS_TEXT_STEP * (float)strlen(node->name);
        int texts_near = 0, pins_near = 0, waiting = 0;
        const Node *pin[NEAR_BY];
        for (int k = i + 1; k < n && pins_near < NEAR_BY; k++)
            if (fabsf(out[k].node->x - node->x) < far && fabsf(out[k].node->y - node->y) < far) pin[pins_near++] = out[k].node;
        waiting = pins_near;
        for (int k = 0; k < kept && pins_near < NEAR_BY; k++)
            if (fabsf(out[k].node->x - node->x) < far && fabsf(out[k].node->y - node->y) < far) pin[pins_near++] = out[k].node;
        look_around(c, node->x, node->y, far, NULL, &around);
        for (int k = 0; k < texts && texts_near < NEAR_BY; k++)
            if (text[k].x0 < node->x + far && text[k].x1 > node->x - far && text[k].y0 < node->y + far && text[k].y1 > node->y - far) close_by[texts_near++] = text[k];
        static const struct { signed char side, longer, along; } way[] = {
            {2, 0, 0}, {0, 0, 0}, {1, 0, 0}, {3, 0, 0}, {2, 0, -1}, {2, 0, 1}, {3, 0, -1}, {3, 0, 1}, {0, 10, 0}, {1, 10, 0}, {2, 12, 0}, {3, 12, 0},
            {2, 12, -1}, {2, 12, 1}, {3, 12, -1}, {3, 12, 1}, {0, 24, 0}, {1, 24, 0}, {2, 24, 0}, {3, 24, 0}, {0, 40, 0}, {1, 40, 0}, {2, 40, 0}, {3, 40, 0},
            {0, 56, 0}, {1, 56, 0}, {2, 56, 0}, {3, 56, 0}, {0, 72, 0}, {1, 72, 0}, {2, 72, 0}, {3, 72, 0} };
        enum { WAYS = sizeof way / sizeof way[0], STAIRS = 8 };
        int first = t.ground ? 3 : side[id];
        for (int k = 0; k < WAYS + 4 * STAIRS; k++) {
            /* The last ones are stairs, for a row of pins that stand closer than their names are wide. */
            int stair = k - WAYS, to = stair < 0 ? way[k].side : 2 + stair % 2, along = stair < 0 ? way[k].along : stair / 2 % 2 ? 1 : -1;
            float cost = .02f * (float)k + (to == first ? 0 : t.ground && to == 2 ? 4 : .5f);
            if (cost >= least) continue;
            hang_tag(&t, to, stair < 0 ? way[k].longer : 18.0f * (float)(stair / 4 + 1), along);
            cost += tag_cost(&t, &around, close_by, texts_near, out, kept);
            cost += pins_cost(&t, pin, pins_near, waiting);
            if (cost < least) { least = cost; best = t; }
        }
        out[kept++] = best;
    }
    memcpy(known[slot].tag, out, sizeof *out * (size_t)kept);
    known[slot].count = kept;
    known[slot].key = key;
    known[slot].nodes = c->nodes;
    return kept;
}

bool component_symbol_box(const Component *part, float box[4]) {
    if (!component_drawn_box(part, &box[0], &box[1], &box[2], &box[3])) return false;
    reach_symbol(box, part);
    return true;
}

/* Symbols that are drawn past component_drawn_box, and how far they go from their middle as placed: the arrows of an
   LED, a gate's lead, the body of a block. --legible-test draws every part and holds it to what is fitted. */
static void reach_symbol(float box[4], const Component *p) {
    static const struct { ComponentType type; float x0, y0, x1, y1; } far[] = {
        { COMP_LED, -40, -22, 40, 12 },             { COMP_PHOTODIODE, -40, -22, 40, 12 },
        { COMP_SCR, -20, -20, 30, 20 },             { COMP_TRIAC, -20, -20, 36, 20 },
        { COMP_CCII_PLUS, -40, -40, 40, 25 },       { COMP_CCII_MINUS, -40, -40, 40, 25 },
        { COMP_DPDT_SWITCH, -50, -23, 50, 23 },     { COMP_RELAY, -50, -23, 50, 23 },
        { COMP_LOGIC_INPUT, -15, -15, 40, 15 },     { COMP_TEST_POINT, -8, -8, 8, 20 },
        { COMP_COUNTER, -40, -70, 40, 70 },         { COMP_BCD_DECODER, -40, -70, 40, 65 },
        { COMP_HEX_DISPLAY, -40, -70, 40, 65 },     { COMP_BCD_DISPLAY, -40, -70, 40, 65 },
        { COMP_14SEG_DISPLAY, -60, -93, 60, 88 },   { COMP_TLINE, -40, -22, 40, 33 },
        { COMP_MCU, -70, -140, 70, 160 },
    };
    for (size_t i = 0; i < sizeof far / sizeof far[0]; i++) {
        if (far[i].type != p->type) continue;
        float x0 = far[i].x0, y0 = far[i].y0, x1 = far[i].x1, y1 = far[i].y1;
        bool upright = p->type == COMP_MCU;     /* drawn the same way however it is turned */
        switch (upright ? 0 : (p->rotation % 360 + 360) % 360) {
            case 90:  reach(box, p->x - y1, p->y + x0, p->x - y0, p->y + x1); break;
            case 180: reach(box, p->x - x1, p->y - y1, p->x - x0, p->y - y0); break;
            case 270: reach(box, p->x + y0, p->y - x1, p->x + y1, p->y - x0); break;
            default:  reach(box, p->x + x0, p->y + y0, p->x + x1, p->y + y1); break;
        }
    }
}

bool circuit_drawn_extent(const Circuit *c, int first, float box[4]) {
    enum { MOST = 4096 };
    static CanvasTextBox text[MOST];
    box[0] = box[1] = 1e30f;
    box[2] = box[3] = -1e30f;
    if (!c || first >= c->num_components) return false;
    for (int i = first; i < c->num_components; i++) {
        const Component *p = c->components[i];
        float x0, y0, x1, y1;
        if (!p || p->type == COMP_TEXT) continue;
        if (component_drawn_box(p, &x0, &y0, &x1, &y1)) reach(box, x0, y0, x1, y1);
        else reach(box, p->x, p->y, p->x, p->y);
        reach_symbol(box, p);
        for (int k = 0; k < p->num_terminals; k++) {
            component_get_terminal_pos((Component *)p, k, &x0, &y0);
            reach(box, x0, y0, x0, y0);
        }
    }
    /* A wire belongs to the parts it reaches, and so do the corners it goes round */
    for (int more = 1, turn = 0; more && turn < c->num_wires; turn++) {
        more = 0;
        for (int i = 0; i < c->num_wires; i++) {
            const Node *a = circuit_get_node((Circuit *)c, c->wires[i].start_node_id);
            const Node *b = circuit_get_node((Circuit *)c, c->wires[i].end_node_id);
            if (!a || !b) continue;
            bool in[2];
            for (int k = 0; k < 2; k++) {
                const Node *n = k ? b : a;
                in[k] = n->x >= box[0] && n->x <= box[2] && n->y >= box[1] && n->y <= box[3];
            }
            if (in[0] == in[1] && (in[0] || first > 0)) continue;
            reach(box, a->x, a->y, a->x, a->y);
            reach(box, b->x, b->y, b->x, b->y);
            more = 1;
        }
    }
    float drawn[4] = { box[0], box[1], box[2], box[3] };
    int n = canvas_text_boxes(c, text, MOST, 1);
    for (int i = 0; i < n; i++) {
        const CanvasTextBox *b = &text[i];
        bool ours = first == 0;
        for (int k = first; !ours && b->owner && k < c->num_components; k++) ours = c->components[k] == b->owner;
        if (!ours && !b->owner)     /* what a probe says */
            ours = b->x0 < drawn[2] + 40 && b->x1 > drawn[0] - 40 && b->y0 < drawn[3] + 40 && b->y1 > drawn[1] - 40;
        if (!ours) continue;
        reach(box, b->x0, b->y0, b->x1, b->y1);
        char value[96];
        if (!b->owner || b->owner->type != COMP_RESISTOR || !render_component_value_label(b->owner, value, sizeof value, NULL, NULL)) continue;
        float more = (float)((value_room(b->owner, value) - (int)strlen(value)) * CANVAS_TEXT_STEP);
        if (more > 0) reach(box, b->x0 < b->owner->x ? b->x0 - more : b->x0, b->y0, b->x0 < b->owner->x ? b->x1 : b->x1 + more, b->y1);
    }
    static NetTag tag[MAX_NODES];
    for (int i = 0, tags = circuit_net_tags(c, tag, MAX_NODES); i < tags; i++) {
        const Node *at = tag[i].node;
        if (first == 0 || (at->x > drawn[0] - 1 && at->x < drawn[2] + 1 && at->y > drawn[1] - 1 && at->y < drawn[3] + 1))
            reach(box, tag[i].x0, tag[i].y0, tag[i].x1, tag[i].y1);
    }
    ProbePlace at[MAX_PROBES];
    circuit_probe_places(c, at);
    for (int i = 0; i < c->num_probes && i < MAX_PROBES; i++)
        if (first == 0 || (c->probes[i].x > drawn[0] - 40 && c->probes[i].x < drawn[2] + 40 && c->probes[i].y > drawn[1] - 40 && c->probes[i].y < drawn[3] + 40))
            reach(box, at[i].room_x, at[i].volt_y, at[i].room_x + at[i].room_w, at[i].volt_y + CANVAS_TEXT_PX);
    return box[2] >= box[0];
}

float circuit_fit_zoom(const float box[4], float w, float h) {
    float z = fminf(w / (box[2] - box[0] + 2 * FIT_MARGIN), h / (box[3] - box[1] + 2 * FIT_MARGIN));
    return z < MIN_ZOOM ? MIN_ZOOM : z > FIT_MOST ? FIT_MOST : z;
}

bool render_component_value_label(const Component *comp, char *out, size_t outn,
                                  float *out_x, float *out_y) {
    char buf[64] = "";
    switch (comp->type) {
        case COMP_GROUND: case COMP_TEXT: case COMP_LABEL: case COMP_PIN: case COMP_SUBCIRCUIT:
        case COMP_VOLTMETER: case COMP_AMMETER: case COMP_WATTMETER: case COMP_TEST_POINT:
        case COMP_NOT_GATE: case COMP_AND_GATE: case COMP_OR_GATE: case COMP_NAND_GATE: case COMP_NOR_GATE: case COMP_XOR_GATE: case COMP_XNOR_GATE:
        case COMP_BUFFER: case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF:
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_DPDT_SWITCH:
        case COMP_DIODE: case COMP_SCHOTTKY: case COMP_NPN_BJT: case COMP_PNP_BJT: case COMP_NMOS: case COMP_PMOS:
        case COMP_MOS_BSIM3: case COMP_VA: case COMP_LOGIC_CELL:
            return false;
        /* Switches say what state they are in. A closed switch is a straight line between two
           small circles, which on a busy schematic is a wire - and then a template that says
           "open the breaker" gives you nothing to look for. */
        case COMP_SPST_SWITCH:
            snprintf(buf, sizeof buf, comp->props.switch_spst.closed ? "CLOSED" : "OPEN");
            break;
        case COMP_SPDT_SWITCH:
            snprintf(buf, sizeof buf, "POS %d", comp->props.switch_spdt.position + 1);
            break;
        case COMP_PUSH_BUTTON:
            snprintf(buf, sizeof buf, comp->props.push_button.pressed ? "PRESSED" : "BUTTON");
            break;
        case COMP_ANALOG_SWITCH: {
            /* Told to open and still carrying its current to a zero, it is neither on nor off. The word is as
               short as OFF, so it takes no more room than the label it replaces. */
            bool arcing = !comp->props.analog_switch.state && comp->props.analog_switch.at_zero &&
                          (comp->latch.on[0] || comp->latch.on[1]);
            snprintf(buf, sizeof buf, "%s%s", arcing ? "ARC" : comp->props.analog_switch.state ? "ON" : "OFF",
                     comp->props.analog_switch.manual ? " MAN" : "");
            break;
        }
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:
            snprintf(buf, sizeof buf, "1:%.4g", comp->props.transformer.turns_ratio);
            break;
        case COMP_TLINE: {
            double R, L, C; tline_params(comp, &R, &L, &C);
            snprintf(buf, sizeof buf, "%.4gmi %.3g+j%.3g", comp->props.tline.length_mi, R, 2 * M_PI * 60 * L);
            break;
        }
        case COMP_DELAY_LINE: {
            double td = comp->props.delay_line.delay;
            if (td >= 1e-6)      snprintf(buf, sizeof buf, "%.3gohm %.4gus", comp->props.delay_line.z0, td * 1e6);
            else if (td >= 1e-9) snprintf(buf, sizeof buf, "%.3gohm %.4gns", comp->props.delay_line.z0, td * 1e9);
            else                 snprintf(buf, sizeof buf, "%.3gohm %.4gps", comp->props.delay_line.z0, td * 1e12);
            break;
        }
        case COMP_SOURCE_3PH:
            compact_eng(comp->props.source_3ph.v_peak / 1.41421356 * 1.7320508, "V", buf, sizeof buf - 4);
            strcat(buf, " 3ph");
            break;
        case COMP_AC_VOLTAGE:
            /* "170V 60Hz", not "170.0 Vpk 60Hz": three-phase templates put these sources 100 px
               apart and the long form ran one label into the next. */
            size_and_rate(comp->props.ac_voltage.amplitude, "V", comp->props.ac_voltage.frequency, buf, sizeof buf);
            break;
        case COMP_ZENER: snprintf(buf, sizeof buf, "%.3gV", comp->props.zener.vz); break;
        /* The four that appear over and over, in the notation a schematic uses */
        case COMP_RESISTOR:  compact_eng(comp->props.resistor.resistance, "", buf, sizeof buf); break;
        case COMP_CAPACITOR: compact_eng(comp->props.capacitor.capacitance, "F", buf, sizeof buf); break;
        case COMP_INDUCTOR:  compact_eng(comp->props.inductor.inductance, "H", buf, sizeof buf); break;
        case COMP_DC_VOLTAGE: compact_eng(comp->props.dc_voltage.voltage, "V", buf, sizeof buf); break;
        case COMP_DC_CURRENT: compact_eng(comp->props.dc_current.current, "A", buf, sizeof buf); break;
        case COMP_CAPACITOR_ELEC: compact_eng(comp->props.capacitor_elec.capacitance, "F", buf, sizeof buf); break;
        case COMP_POTENTIOMETER: compact_eng(comp->props.potentiometer.resistance, "", buf, sizeof buf); break;
        case COMP_THERMISTOR: compact_eng(comp->props.thermistor.r_25, "", buf, sizeof buf); break;
        case COMP_FUSE: compact_eng(comp->props.fuse.rating, "A", buf, sizeof buf); break;
        case COMP_BATTERY: compact_eng(comp->props.battery.nominal_voltage, "V", buf, sizeof buf); break;
        case COMP_TOROID: compact_eng(toroid_capacitance(comp), "F", buf, sizeof buf); break;
        case COMP_SPARK_GAP: compact_eng(spark_gap_breakdown(comp), "V", buf, sizeof buf); break;
        case COMP_PULSE_SOURCE: compact_eng(comp->props.pulse_source.v_high, "V", buf, sizeof buf); break;
        case COMP_PULSE_CURRENT: compact_eng(comp->props.pulse_source.v_high, "A", buf, sizeof buf); break;
        case COMP_NOISE_SOURCE: compact_eng(comp->props.noise_source.amplitude, "V", buf, sizeof buf); break;
        case COMP_AC_CURRENT: size_and_rate(comp->props.ac_current.amplitude, "A", comp->props.ac_current.frequency, buf, sizeof buf); break;
        case COMP_CLOCK: size_and_rate(comp->props.clock.v_high, "V", comp->props.clock.frequency, buf, sizeof buf); break;
        case COMP_PWM_SOURCE: size_and_rate(comp->props.pwm_source.amplitude, "V", comp->props.pwm_source.frequency, buf, sizeof buf); break;
        case COMP_SQUARE_WAVE: size_and_rate(comp->props.square_wave.amplitude, "V", comp->props.square_wave.frequency, buf, sizeof buf); break;
        case COMP_TRIANGLE_WAVE: size_and_rate(comp->props.triangle_wave.amplitude, "V", comp->props.triangle_wave.frequency, buf, sizeof buf); break;
        case COMP_SAWTOOTH_WAVE: size_and_rate(comp->props.sawtooth_wave.amplitude, "V", comp->props.sawtooth_wave.frequency, buf, sizeof buf); break;
        default:
            component_get_value_string(comp, buf, sizeof buf);
            break;
    }
    if (comp->type == COMP_RESISTOR && comp->props.resistor.high_power && comp->props.resistor.power_dissipated > 0) {
        double watts = comp->props.resistor.power_dissipated;
        char pw[24]; compact_eng(watts < 1e-12 ? 0 : watts, "W", pw, sizeof pw);
        size_t n = strlen(buf); snprintf(buf + n, sizeof buf - n, "  %s", pw);   // show the real dissipation instead of a warning
    }
    /* A named device shows its part number - that is what a schematic is labelled with. The
       transistor symbols draw their own label, so those are already covered; everything else
       gets it in front of the value. */
    if (comp->part[0] && comp->type != COMP_NMOS && comp->type != COMP_PMOS &&
        comp->type != COMP_NPN_BJT && comp->type != COMP_PNP_BJT) {
        char merged[96];
        if (buf[0] && !strstr(comp->part, buf)) snprintf(merged, sizeof merged, "%s  %s", comp->part, buf);
        else snprintf(merged, sizeof merged, "%s", comp->part);     /* "LiPo 2S 7.4V" says it already */
        snprintf(buf, sizeof buf, "%s", merged);
    }
    if (!buf[0]) return false;
    const ComponentTypeInfo *info = component_symbol_info(comp);
    int rot = ((comp->rotation % 360) + 360) % 360;
    float w = info ? info->width : 60, h = info ? info->height : 40;
    float lx, ly;
    /* The side is chosen by the shape as drawn, not by the rotation field. A voltage source has
       its terminals top and bottom at rotation 0, so the old rule called it horizontal and put
       the label underneath - which is exactly where its ground symbol and the lead to it are.
       Tall parts label to the right, wide parts underneath. */
    float ew = w, eh = h;       /* as drawn */
    as_turned(rot, &ew, &eh);
    if (eh > ew) {
        lx = comp->x + ew / 2 + 4;
        ly = comp->y - 5;
        /* A source stands at the edge of the schematic with its ground below and its first
           series part to the right: below is the ground lead, right is that part's own label,
           and the outside is empty. Its label goes there, right-aligned to the symbol. */
        switch (comp->type) {
            case COMP_DC_VOLTAGE: case COMP_AC_VOLTAGE: case COMP_DC_CURRENT:
            case COMP_SQUARE_WAVE: case COMP_TRIANGLE_WAVE: case COMP_SAWTOOTH_WAVE:
            case COMP_PULSE_CURRENT: case COMP_PULSE_SOURCE: case COMP_CLOCK: case COMP_NOISE_SOURCE:
            case COMP_ARB_SOURCE: case COMP_SOURCE_3PH: case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT:
            case COMP_AC_CURRENT: case COMP_PWM_SOURCE: case COMP_BATTERY:
                lx = comp->x - ew / 2 - 4 - (float)CANVAS_TEXT_STEP * (float)strlen(buf);
                break;
            default: break;
        }
    } else {
        lx = comp->x - ew / 2 + 4;
        ly = comp->y + eh / 2 + 3;
    }
    /* A transmission line's label carries its length and its impedance, which is wider than the
       gap to the next part in a substation bay - it landed on the breaker's own CLOSED. Above
       the symbol there is nothing to compete with, and a line's rating reads naturally there. */
    if (comp->type == COMP_TLINE && rot != 90 && rot != 270)        /* upside down, its capacitors are on top */
        ly = comp->y - (rot == 180 && comp->props.tline.model >= 2 ? 33 : h / 2) - CANVAS_TEXT_PX - 3;
    /* Keep the state opposite the switch control pin and its probe. */
    if (comp->type == COMP_ANALOG_SWITCH && rot == 0)
        ly = comp->y - h / 2 - CANVAS_TEXT_PX - 3;
    if (out && outn) { snprintf(out, outn, "%s", buf); }
    if (out_x) *out_x = lx;
    if (out_y) *out_y = ly;
    return true;
}
