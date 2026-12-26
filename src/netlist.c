/**
 * Circuit Playground - a written-down circuit becomes a drawn one.
 *
 * See include/netlist.h for what this is for. The short version: the course hands a reader a
 * table of parts and the nets they connect to, and this places those parts and names those
 * nets. Nothing is routed. Two terminals carrying the same net name are one node - see the
 * name pass in circuit_build_node_map - so a table transfers without a wire being drawn.
 */

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <math.h>

#include "netlist.h"
#include "component.h"
#include "logic.h"
#include "formula.h"
#include "spice_deck.h"
#include "blocks.h"
#include "spice.h"

/* A MOSFET carrying W, L and LAMBDA is already 11 tokens - "M1C n1 n1 0 NMOS W 90u L 1u LAMBDA
   0.02", since '=' is a delimiter here. At the old cap of 12 the next parameter anyone added
   would have been dropped in silence, taking its default and answering a different question.
   Raised, and nl_split now REFUSES a line it could not finish rather than truncating it. */
#define NL_MAX_TOK 320     /* a whole BSIM3 card is about 250 */
#define NL_LINE 8192

/* A value with a SPICE suffix.

   The trap here is old and still catches people: M is milli and MEG is mega, so 1M is a
   thousandth of what someone who has only used engineering notation expects. Longest suffix
   first, and the comparison is case-insensitive because netlists are written both ways. */
static bool nl_value(const char *s, double *out) {
    if (!s || !*s) return false;
    char *end = NULL;
    double v = strtod(s, &end);
    if (end == s) return false;
    while (*end == ' ') end++;
    double mult = 1.0;
    if (!_strnicmp(end, "meg", 3))       mult = 1e6,  end += 3;
    else if (!_strnicmp(end, "mil", 3))  mult = 25.4e-6, end += 3;
    else if (*end == 'T' || *end == 't') mult = 1e12, end++;
    else if (*end == 'G' || *end == 'g') mult = 1e9,  end++;
    else if (*end == 'K' || *end == 'k') mult = 1e3,  end++;
    else if (*end == 'M' || *end == 'm') mult = 1e-3, end++;   /* milli, not mega */
    else if (*end == 'U' || *end == 'u') mult = 1e-6, end++;
    else if (*end == 'N' || *end == 'n') mult = 1e-9, end++;
    else if (*end == 'P' || *end == 'p') mult = 1e-12, end++;
    else if (*end == 'F' || *end == 'f') mult = 1e-15, end++;
    /* R is the notation's own decimal point, for values below a kilohm: 1R5 is 1.5 ohm and 4R7
       is 4.7. It multiplies by one, so it does nothing but stand where the point would - which
       is the whole reason it is written that way. Without it here 1R5 read as 1. */
    else if (*end == 'R' || *end == 'r') end++;
    v *= mult;
    /* R-notation: 4k7 is 4.7k, with the multiplier standing where the decimal point would be.
       It exists because a printed decimal point is the first thing to disappear off a
       photocopy or a silkscreen, and it is how most of the world writes a resistor. Read
       without it, 4k7 is 4k - a value that is wrong by 15 % and looks entirely reasonable. */
    if (isdigit((unsigned char)*end)) {
        double frac = 0.0, scale = 0.1;
        while (isdigit((unsigned char)*end)) { frac += (*end - '0') * scale; scale *= 0.1; end++; }
        v += copysign(frac * mult, v);  /* e.g. VOS=-1m5 is -1.5 mV */
    }
    *out = v;
    return true;
}

static bool nl_is_ground(const char *net) {
    return net && (!strcmp(net, "0") || !_stricmp(net, "gnd") || !_stricmp(net, "ground"));
}

/* Split a line into tokens, dropping comments and treating ( ) , = as whitespace so that
   SIN(0 10m 1k) and PULSE(0 12 0 1n 1n 400n 833n) fall apart into their numbers. */
static int nl_split(char *line, char *tok[NL_MAX_TOK]) {
    for (char *p = line; *p; p++)
        if (*p == '(' || *p == ')' || *p == ',' || *p == '=' || isspace((unsigned char)*p)) *p = ' ';
    char *semi = strchr(line, ';');  if (semi) *semi = 0;
    int n = 0;
    char *p = line;
    /* MOS geometry and op-amp calibration can exceed 24 fields. */
    while (*p == ' ') ++p;
    int kind = toupper((unsigned char)*p);
    int limit = strchr("MXQDVINU", kind) ? NL_MAX_TOK : 24;
    while (*p && n < limit) {
        while (*p == ' ') p++;
        if (!*p) break;
        tok[n++] = p;
        while (*p && *p != ' ') p++;
        if (*p) *p++ = 0;
    }
    while (*p == ' ') p++;
    if (*p) return -1;      /* more line than tokens: the caller must refuse it, not use half */
    return n;
}

/* Give one of a part's terminals a net name, and remember whether the net is the reference. */
static void nl_set_net(Circuit *c, Component *p, int term, const char *net) {
    if (!c || !p || term < 0 || term >= p->num_terminals) return;
    Node *n = circuit_get_node(c, p->node_ids[term]);
    if (!n) return;
    snprintf(n->name, NET_NAME_MAX, "%s", nl_is_ground(net) ? "0" : net);
}

#include "netlist_models.h"
#include "va_part.h"
#include "bsim4_va.h"

static bool nl_voltage_driver(ComponentType t) {
    return t == COMP_DC_VOLTAGE || t == COMP_AC_VOLTAGE || t == COMP_PULSE_SOURCE ||
           t == COMP_TRIANGLE_WAVE || t == COMP_PWL_SOURCE;
}

/* Passive sections sharing only the reference have no path for a signal.
   Ignore mixed devices (coupling or a control input could carry the signal)
   and existing drawings, where wires can also join dissimilar names. */
static int nl_root(int *parent, int n) {
    while (parent[n] != n) n = parent[n];
    return n;
}

static void nl_check_passives(Circuit *c, char *msg, size_t size) {
    int parent[MAX_NODES];
    bool driven[MAX_NODES] = {false};
    bool has_source = false, has_return = false;
    const char *sink = NULL;
    for (int i = 0; i < c->num_components; i++) {
        ComponentType t = c->components[i]->type;
        if (t == COMP_GROUND || t == COMP_CAPACITOR) continue;
        if (t == COMP_DC_CURRENT || t == COMP_PULSE_CURRENT || t == COMP_AC_CURRENT) {
            if (t != COMP_AC_CURRENT) sink = c->components[i]->label;
            has_source = true;
        } else if (nl_voltage_driver(t) || t == COMP_RESISTOR || t == COMP_INDUCTOR) {
            has_source |= nl_voltage_driver(t);
            has_return = true;
        } else return;
    }
    if (!has_source) return;
    if (sink && !has_return) {
        snprintf(msg, size, ", check %s: no DC return path", sink);
        return;
    }
    for (int i = 0; i < c->num_nodes; i++) {
        Node *n = &c->nodes[i];
        if (!n->name[0]) return;
        parent[i] = i;
        for (int j = 0; j < i; j++)
            if (!_stricmp(n->name, c->nodes[j].name)) { parent[i] = j; break; }
    }
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (p->type == COMP_GROUND) continue;
        Node *a = circuit_get_node(c, p->node_ids[0]), *b = circuit_get_node(c, p->node_ids[1]);
        if (!a || !b) return;
        int x = nl_root(parent, (int)(a - c->nodes)), y = nl_root(parent, (int)(b - c->nodes));
        if (p->type == COMP_RESISTOR || p->type == COMP_INDUCTOR || p->type == COMP_CAPACITOR) {
            if (!nl_is_ground(a->name) && !nl_is_ground(b->name)) {
                parent[x] = y;
                driven[y] |= driven[x];
            }
            if (p->type == COMP_CAPACITOR && p->props.capacitor.voltage != 0)
                driven[x] = driven[y] = true;
        } else driven[x] = driven[y] = true;
    }
    for (int i = 0; i < c->num_nodes; i++) {
        if (!nl_is_ground(c->nodes[i].name) && !driven[nl_root(parent, i)]) {
            snprintf(msg, size, ", check %s: passive network has no signal source", c->nodes[i].name);
            return;
        }
    }
}

static bool nl_unused_terminal(Circuit *c, const Node *n) {
    if (!n->name[0] || nl_is_ground(n->name)) return false;
    for (int j = 0; j < c->num_nodes; j++)
        if (&c->nodes[j] != n && !_stricmp(c->nodes[j].name, n->name)) return false;
    return true;
}

/* Only reason about rails whose voltage is explicit in the import. */
static double nl_rail_voltage(Circuit *c, const Node *rail) {
    if (!rail || !rail->name[0]) return NAN;
    if (nl_is_ground(rail->name)) return 0;
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (p->type != COMP_DC_VOLTAGE) continue;
        Node *a = circuit_get_node(c, p->node_ids[0]), *b = circuit_get_node(c, p->node_ids[1]);
        if (!a || !b) continue;
        if (nl_is_ground(b->name) && !_stricmp(a->name, rail->name)) return p->props.dc_voltage.voltage;
        if (nl_is_ground(a->name) && !_stricmp(b->name, rail->name)) return -p->props.dc_voltage.voltage;
    }
    return NAN;
}

/* A high-side PMOS normally has its source on the upper rail. A drain on
   that rail can be intentional for reverse protection, so only flag a
   complementary pair with the other end driving a low-side NMOS drain. */
static bool nl_check_bridge(Circuit *c, Component *p, char *msg, size_t size) {
    Node *d = circuit_get_node(c, p->node_ids[1]), *s = circuit_get_node(c, p->node_ids[2]);
    double high = nl_rail_voltage(c, d);
    if (!isfinite(high) || !s || !s->name[0] || isfinite(nl_rail_voltage(c, s))) return false;
    for (int j = 0; j < c->num_components; j++) {
        Component *n = c->components[j];
        if (n->type != COMP_NMOS) continue;
        Node *sw = circuit_get_node(c, n->node_ids[1]);
        if (!sw || _stricmp(sw->name, s->name)) continue;
        double low = nl_rail_voltage(c, circuit_get_node(c, n->node_ids[2]));
        if (high > low) {
            snprintf(msg, size, ", check PMOS %s: drain on upper rail %s, source at %s",
                     p->label, d->name, s->name);
            return true;
        }
    }
    return false;
}

/* Look for a PMOS and NMOS between known rails with a common switch
   node. Include a reversed high side, which still conducts in reverse.
   The operating regions are sampled after the solve so gate resistance,
   stored charge and the moving source potential all count. */
void netlist_find_bridges(Circuit *c, NetlistBridges *bridges) {
    bridges->count = bridges->samples = 0;
    for (int i = 0; i < c->num_components; ++i) {
        Component *p = c->components[i];
        if (p->type != COMP_PMOS) continue;
        Node *d = circuit_get_node(c, p->node_ids[1]), *s = circuit_get_node(c, p->node_ids[2]);
        double vd = nl_rail_voltage(c, d), vs = nl_rail_voltage(c, s);
        if (isfinite(vd) == isfinite(vs)) continue;
        double high = isfinite(vs) ? vs : vd;
        Node *sw = isfinite(vs) ? d : s;
        if (!sw || !sw->name[0]) continue;
        for (int j = 0; j < c->num_components; ++j) {
            Component *n = c->components[j];
            if (n->type != COMP_NMOS) continue;
            Node *other = circuit_get_node(c, n->node_ids[1]);
            if (!other || _stricmp(sw->name, other->name)) continue;
            double low = nl_rail_voltage(c, circuit_get_node(c, n->node_ids[2]));
            if (!(low < high)) continue;
            if (bridges->count >= MAX_COMPONENTS) return;
            int k = bridges->count++;
            bridges->pairs[k].high = p;
            bridges->pairs[k].low = n;
            bridges->pairs[k].both_on = 0;
            bridges->pairs[k].high_off = bridges->pairs[k].low_off = false;
        }
    }
}

void netlist_sample_bridges(NetlistBridges *bridges) {
    bridges->samples++;
    for (int k = 0; k < bridges->count; ++k) {
        bool high = bridges->pairs[k].high->props.mosfet.op_region != 0;
        bool low = bridges->pairs[k].low->props.mosfet.op_region != 0;
        if (!high) bridges->pairs[k].high_off = true;
        if (!low) bridges->pairs[k].low_off = true;
        if (high && low) bridges->pairs[k].both_on++;
    }
}

int netlist_bridge_overlap(const NetlistBridges *bridges, char *message, size_t size) {
    /* A continuously biased amplifier can have both channels on by
       design. Report only switching pairs and show the largest overlap. */
    int best = -1, count = 0;
    for (int k = 0; k < bridges->count; ++k) {
        if (bridges->pairs[k].high_off && bridges->pairs[k].low_off &&
            bridges->pairs[k].both_on > count) {
            best = k;
            count = bridges->pairs[k].both_on;
        }
    }
    if (best < 0) {
        if (size) message[0] = 0;
        return 0;
    }
    snprintf(message, size, "%s and %s both on for %d of %d steps. Check gate timing.",
             bridges->pairs[best].high->label, bridges->pairs[best].low->label,
             count, bridges->samples);
    return count;
}

/* Warn on the first suspect connection without changing the written topology.
   Terminal IDs are still distinct here, so compare the imported net names. */
static void nl_check_connections(Circuit *c, int first, char *msg, size_t size) {
    for (int i = first; i < c->num_components; i++) {
        Component *p = c->components[i];
        bool driver = nl_voltage_driver(p->type);
        bool choke = p->type == COMP_INDUCTOR;
        if (first == 0 && p->type == COMP_PMOS && nl_check_bridge(c, p, msg, size)) return;
        if (!driver && !choke && p->type != COMP_CRYSTAL) continue;
        Node *a = circuit_get_node(c, p->node_ids[0]), *b = circuit_get_node(c, p->node_ids[1]);
        if (!a || !b || !a->name[0] || !b->name[0]) continue;
        for (int j = 0; j < c->num_components; j++) {
            Component *q = c->components[j];
            if (i == j) continue;
            if (driver ? !nl_voltage_driver(q->type) :
                (q->type != COMP_RESISTOR || q->props.resistor.resistance > 0.1)) continue;
            Node *u = circuit_get_node(c, q->node_ids[0]), *v = circuit_get_node(c, q->node_ids[1]);
            if (!u || !v) continue;
            if ((!_stricmp(a->name, u->name) && !_stricmp(b->name, v->name)) ||
                (!_stricmp(a->name, v->name) && !_stricmp(b->name, u->name))) {
                if (driver)
                    snprintf(msg, size, ", check parallel voltage sources %s and %s", p->label, q->label);
                else
                    snprintf(msg, size, ", check %s (%.4g ohm) across %s",
                             q->label, q->props.resistor.resistance, p->label);
                return;
            }
        }
        if (choke) {
            for (int t = 0; t < 2; t++) {
                Node *n = t ? b : a;
                if (nl_unused_terminal(c, n)) {
                    snprintf(msg, size, ", check open end of %s at %s", p->label, n->name);
                    return;
                }
            }
        }
    }
    if (first != 0) return;
    nl_check_passives(c, msg, size);
    /* A 3-pin op-amp has internal rails. An otherwise unused VCC on the
       sheet will read zero current, even if its name looks like a supply. */
    bool amp = false;
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]->type == COMP_OPAMP) amp = true;
    if (!amp) return;
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (p->type != COMP_DC_VOLTAGE || p->props.dc_voltage.voltage == 0) continue;
        Node *a = circuit_get_node(c, p->node_ids[0]), *b = circuit_get_node(c, p->node_ids[1]);
        if (!a || !b || nl_is_ground(a->name) == nl_is_ground(b->name)) continue;
        Node *rail = nl_is_ground(a->name) ? b : a;
        if (nl_unused_terminal(c, rail)) {
            snprintf(msg, size, ", check %s: unused rail %s", p->label, rail->name);
            return;
        }
    }
}

/* Name and value pairs from `first` on, each name at most once and each value positive. */
typedef struct { const char *name; double *value; bool seen; } NlField;
static bool nl_fields(char **tok, int nt, int first, NlField *field, int fields) {
    for (int k = first; k < nt; k += 2) {
        int j = 0;
        while (j < fields && _stricmp(tok[k], field[j].name)) j++;
        if (j == fields || field[j].seen || k + 1 >= nt || !nl_value(tok[k+1], field[j].value) ||
            !isfinite(*field[j].value) || !(*field[j].value > 0)) return false;
        field[j].seen = true;
    }
    return true;
}

/* The parts whose settings are the rows of component_settings, written with every pin: X1 b2 e b1 UJT,
   X1 plus minus out bias OTA and X1 in fb out lock PLL. A block of the user's own with the name comes first. */
static const struct { const char *name; ComponentType type; } NL_SETTINGS[] = {
    {"UJT", COMP_UJT}, {"OTA", COMP_OTA}, {"PLL", COMP_PLL},
};
static ComponentType nl_settings_type(char **tok, int nt) {
    for (int k = 0; k < (int)(sizeof NL_SETTINGS / sizeof *NL_SETTINGS); k++) {
        int pins = component_get_info(NL_SETTINGS[k].type)->num_terminals;
        if (nt < pins + 2 || _stricmp(tok[pins + 1], NL_SETTINGS[k].name)) continue;
        const SubCircuitDef *own = block_called(tok[pins + 1]);
        if (!own || own->num_pins != pins) return NL_SETTINGS[k].type;
    }
    return COMP_NONE;
}
/* False, with the reason in `why`, for a name the part does not have and a value it cannot have */
static bool nl_settings(Component *p, char **tok, int nt, char *why, size_t size) {
    const PartSetting *s = NULL;
    double value[PART_SETTINGS] = {0};
    bool given[PART_SETTINGS] = {false}, moved = true;
    int count = component_settings(p->type, &s), left = 0;
    for (int k = p->num_terminals + 2; k < nt; k += 2) {
        int j = 0;
        while (j < count && _stricmp(tok[k], s[j].word)) j++;
        if (j == count) { snprintf(why, size, "it has no setting %.20s", tok[k]); return false; }
        if (given[j]) { snprintf(why, size, "%s is there twice", s[j].word); return false; }
        if (k + 1 >= nt || !nl_value(tok[k + 1], &value[j]) || !isfinite(value[j])) {
            snprintf(why, size, "%s has no value", s[j].word);
            return false;
        }
        if (!(value[j] >= s[j].low && value[j] <= s[j].high)) {
            snprintf(why, size, "%s goes from %g to %g", s[j].word, s[j].low, s[j].high);
            return false;
        }
        given[j] = true;
        left++;
    }
    /* One can depend on another, as the two ends of a range do: each goes in as soon as the part can have it. */
    while (left && moved) {
        moved = false;
        for (int j = 0; j < count; j++)
            if (given[j] && component_set_setting(p, j, value[j])) { given[j] = false; left--; moved = true; }
    }
    if (left) snprintf(why, size, p->type == COMP_PLL ? "FMAX has to be above FMIN" : "VCC has to be above VEE");
    return !left;
}

/* X1 a b ctl ANALOG_SWITCH, then any of VON, VOFF, RON, ROFF and ATZERO. Without VOFF it opens at the level
   it closed at. ATZERO=1 has it wait for its current to reach zero before it opens. */
static bool nl_switch(Component *p, char **tok, int nt) {
    double at_zero = 0;
    NlField field[] = {
        {"VON", &p->props.analog_switch.v_on}, {"VOFF", &p->props.analog_switch.v_off},
        {"RON", &p->props.analog_switch.r_on}, {"ROFF", &p->props.analog_switch.r_off},
        {"ATZERO", &at_zero},
    };
    if (!nl_fields(tok, nt, 5, field, 5)) return false;
    p->props.analog_switch.at_zero = at_zero != 0;
    if (!field[1].seen) p->props.analog_switch.v_off = p->props.analog_switch.v_on;
    return p->props.analog_switch.v_off <= p->props.analog_switch.v_on;
}

/* U1 vcc gnd a b y NAND TR 27n TF 19n: a logic cell. Its nets are the supply, ground, one to eight inputs
   and the output, then the kind. A flip-flop or latch takes preset, clear, the clock or gate and its data,
   and the kinds that end in N give its complement. TR and TF are the delays to a rising and a falling
   output, TSR and TSF the same from preset and clear. VIN is the sum of 1, 2, 4... for each input that is on
   a net of volts, which reads 0 below LOW and 1 above HIGH. VOUT 1 puts the output on a net of volts,
   between ground and the supply through R0L and R0H at 0 and R1L and R1H at 1. Pins without them talk
   to other cells in 0 V and 1 V. */
static const char *const NL_CELL_FIELD[] = {"TR", "TF", "TSR", "TSF", "LOW", "HIGH", "R0L", "R0H", "R1L", "R1H", "VIN", "VOUT"};
enum { NL_CELL_FIELDS = sizeof NL_CELL_FIELD / sizeof *NL_CELL_FIELD };

static bool nl_cell(Component *p, char **tok, int nt, int at) {
    int inputs = at - 4;
    bool invert = false;
    int kind = logic_cell_named(tok[at], &invert);
    double v[NL_CELL_FIELDS] = {0, 0, 0, 0, p->props.logic_cell.v_low, p->props.logic_cell.v_high,
                                p->props.logic_cell.r[0], p->props.logic_cell.r[1], p->props.logic_cell.r[2],
                                p->props.logic_cell.r[3], 0, 0};
    bool seen[NL_CELL_FIELDS] = {false};
    for (int k = at + 1; k < nt; k += 2) {
        int j = 0;
        while (j < NL_CELL_FIELDS && _stricmp(tok[k], NL_CELL_FIELD[j])) j++;
        if (j == NL_CELL_FIELDS || seen[j] || k + 1 >= nt || !nl_value(tok[k + 1], &v[j]) || !isfinite(v[j])) return false;
        seen[j] = true;
        if (j < 4 && v[j] < 0) return false;                        /* a delay */
        if (j >= 6 && j < 10 && !(v[j] > 0)) return false;          /* a resistance */
        if (j == 10 && (v[j] < 0 || v[j] >= (double)(1 << inputs) || v[j] != floor(v[j]))) return false;
        if (j == 11 && v[j] != 0 && v[j] != 1) return false;
    }
    if (v[4] > v[5] || !component_cell_become(p, kind, inputs)) return false;
    p->props.logic_cell.invert = invert;
    p->props.logic_cell.t_rise = v[0];
    p->props.logic_cell.t_fall = v[1];
    p->props.logic_cell.t_set_rise = v[2];
    p->props.logic_cell.t_set_fall = v[3];
    p->props.logic_cell.v_low = v[4];
    p->props.logic_cell.v_high = v[5];
    for (int k = 0; k < 4; k++) p->props.logic_cell.r[k] = v[6 + k];
    p->props.logic_cell.volts_in = (uint8_t)v[10];
    p->props.logic_cell.volts_out = v[11] != 0;
    return true;
}

/* Where on a U line the kind of cell stands, 0 if it is not such a line. Before it come the name, the
   supply, ground, the inputs and the output; after it pairs of a name and a value. */
static int nl_cell_at(char **tok, int nt) {
    for (int at = 5; at < nt && at <= 4 + LOGIC_CELL_INPUTS; at++) {
        bool invert;
        int kind = (nt - at) % 2 == 1 ? logic_cell_named(tok[at], &invert) : -1, takes = logic_cell_takes(kind);
        if (kind >= 0 && (!takes || takes == at - 4)) return at;
    }
    return 0;
}

/* X1 in out NOT_GATE or SCHMITT_INVERTER, then TPD. Without it the gate answers at once. */
static bool nl_gate(Component *p, char **tok, int nt) {
    NlField field[] = {{"TPD", &p->props.logic_gate.prop_delay}};
    if (!nl_fields(tok, nt, 4, field, 1)) return false;
    p->props.logic_gate.ideal = !field[0].seen;
    return true;
}

/* The digital parts that are written with every pin in order, as X1 d clk q qn D_FLIPFLOP. VDD sets
   their high output, and their threshold to half of it. */
static const struct { const char *name; ComponentType type; } NL_LOGIC[] = {
    {"D_FLIPFLOP", COMP_D_FLIPFLOP}, {"JK_FLIPFLOP", COMP_JK_FLIPFLOP}, {"T_FLIPFLOP", COMP_T_FLIPFLOP},
    {"COUNTER", COMP_COUNTER}, {"MUX", COMP_MUX_2TO1}, {"DEMUX", COMP_DEMUX_1TO2},
    {"HALF_ADDER", COMP_HALF_ADDER}, {"FULL_ADDER", COMP_FULL_ADDER}, {"BCD_DECODER", COMP_BCD_DECODER},
    {"TRISTATE", COMP_TRISTATE_BUF}, {"ADC", COMP_ADC}, {"DAC", COMP_DAC}, {"ONE_SHOT", COMP_MONOSTABLE},
};
static ComponentType nl_logic_type(char **tok, int nt) {
    for (int k = 0; k < (int)(sizeof NL_LOGIC / sizeof *NL_LOGIC); k++) {
        int pins = component_get_info(NL_LOGIC[k].type)->num_terminals;
        if (nt >= pins + 2 && !_stricmp(tok[pins + 1], NL_LOGIC[k].name)) return NL_LOGIC[k].type;
    }
    return COMP_NONE;
}
static bool nl_logic(Component *p, char **tok, int nt) {
    double vdd = 5, own = 0;
    NlField field[] = {{"VDD", &vdd}, {p->type == COMP_MONOSTABLE ? "WIDTH" : "MOD", &own}};
    bool counter = p->type == COMP_COUNTER, shot = p->type == COMP_MONOSTABLE;
    if (!nl_fields(tok, nt, p->num_terminals + 2, field, counter || shot ? 2 : 1)) return false;
    if (field[0].seen) {
        if (component_has_logic_levels(p->type)) {
            p->props.logic_gate.v_high = vdd;
            p->props.logic_gate.v_threshold = vdd / 2;
        } else if (counter) {
            p->props.counter.v_high = vdd;
            p->props.counter.v_threshold = vdd / 2;
        } else if (p->type == COMP_BCD_DECODER) {
            p->props.bcd_decoder.v_high = vdd;
            p->props.bcd_decoder.v_threshold = vdd / 2;
        } else if (shot) p->props.timer_555.vcc = vdd;
        else return false;
    }
    if (field[1].seen && shot) p->props.timer_555.c *= own / logic_pulse_width(p);
    if (field[1].seen && counter) {
        if (own < 1 || own > 16 || own != floor(own)) return false;
        p->props.counter.modulus = (int)own;
    }
    return true;
}

/* X1 a g k SCR or X1 mt2 g mt1 TRIAC, then any of VGT, IGT, IH and VF. X1 a b DIAC takes VBO
   and VF. The part is ideal once it conducts unless VF gives it a drop. */
static bool nl_thyristor(Component *p, char **tok, int nt) {
    bool scr = p->type == COMP_SCR, diac = p->type == COMP_DIAC;
    NlField field[] = {
        {"VF", diac ? &p->props.diac.vf : scr ? &p->props.scr.vf : &p->props.triac.vf, false},
        {diac ? "VBO" : "VGT", diac ? &p->props.diac.vbo : scr ? &p->props.scr.vgt : &p->props.triac.vgt, false},
        {"IGT", scr ? &p->props.scr.igt : &p->props.triac.igt, false},
        {"IH", scr ? &p->props.scr.ih : &p->props.triac.ih, false},
    };
    if (!nl_fields(tok, nt, p->num_terminals + 2, field, diac ? 2 : 4)) return false;
    *(diac ? &p->props.diac.ideal : scr ? &p->props.scr.ideal : &p->props.triac.ideal) = !field[0].seen;
    return true;
}

/* Import only the parasitics the deck actually specifies. Editing a
   fresh part in the GUI starts with typical values instead. */
static bool nl_passive(Component *p, char **tok, int nt) {
    bool cap = p->type == COMP_CAPACITOR;
    if (nt == 4 && !isdigit((unsigned char)tok[3][0])) {
        /* Underscores let a Part name occupy a single field. */
        char name[sizeof p->part];
        if (strlen(tok[3]) < sizeof name) {
            snprintf(name, sizeof name, "%s", tok[3]);
            for (char *s = name; *s; ++s) if (*s == '_') *s = ' ';
            if (component_apply_part(p, name)) return true;
        }
    }
    double value, series = -1, esl = -1, leak = -1, half = -1, sat = -1;
    double loss = -1, pole = -1, core = -1, coerc = -1;
    bool ic = false, smooth = false;
    if (nt < 4 || nt % 2 || !nl_value(tok[3], &value) || !isfinite(value) || value <= 0)
        return false;
    if (cap) p->props.capacitor.capacitance = value;
    else p->props.inductor.inductance = value;
    for (int j = 4; j < nt; j += 2) {
        const char *key = tok[j], *arg = tok[j+1];
        if (cap && !_stricmp(key, "BIAS") && !_stricmp(arg, "SMOOTH") && !smooth) {
            smooth = true;
            continue;
        }
        if (!nl_value(arg, &value) || !isfinite(value)) return false;
        if (cap && !_stricmp(key, "IC") && !ic) {
            ic = true;
            p->props.capacitor.voltage = value;
            p->props.capacitor.force_zero = value == 0;
            continue;
        }
        if (value < 0) return false;
        double *field = NULL;
        if (!_stricmp(key, "RSER") || !_stricmp(key, cap ? "ESR" : "DCR")) field = &series;
        else if (cap && (!_stricmp(key, "ESL") || !_stricmp(key, "LSER"))) field = &esl;
        else if (cap && !_stricmp(key, "RPAR") && value > 0) field = &leak;
        else if (cap && !_stricmp(key, "VHALF")) field = &half;
        else if (cap && !_stricmp(key, "RLOSS") && value > 0) field = &loss;
        else if (cap && !_stricmp(key, "FLOSS") && value > 0) field = &pole;
        else if (!cap && !_stricmp(key, "RCORE") && value > 0) field = &core;
        else if (!cap && !_stricmp(key, "ICOERC") && value > 0) field = &coerc;
        else if (!cap && !_stricmp(key, "ISAT")) field = &sat;
        if (!field || *field >= 0) return false;
        *field = value;
    }
    if (smooth && !(half > 0)) return false;
    if ((loss > 0) != (pole > 0)) return false;
    if (coerc > 0 && !(sat > 0)) return false;
    if (cap && (series >= 0 || esl >= 0 || leak >= 0 || half >= 0 || loss > 0)) {
        p->props.capacitor.ideal = false;
        p->props.capacitor.esr = fmax(0, series);
        p->props.capacitor.esl = fmax(0, esl);
        p->props.capacitor.leakage = fmax(0, leak);
        p->props.capacitor.v_half = fmax(0, half);
        p->props.capacitor.smooth_bias = smooth;
        p->props.capacitor.loss_r[0] = fmax(0, loss);
        p->props.capacitor.loss_hz[0] = fmax(0, pole);
    } else if (!cap && (series >= 0 || sat >= 0 || core > 0)) {
        p->props.inductor.ideal = false;
        p->props.inductor.dcr = fmax(0, series);
        p->props.inductor.i_sat = fmax(0, sat);
        p->props.inductor.r_parallel = fmax(0, core);
        p->props.inductor.i_coerc = fmax(0, coerc);
    }
    return true;
}

/* With zero initial winding currents an LC startup is an energy-decay
   experiment. Numerical damping accumulates over thousands of cycles.
   So autonomous RLC and BJT networks stay on the trapezoidal rule throughout.
   Switched or externally driven decks damp the step after a jump. */
static bool nl_free_lc(const Circuit *c, int first) {
    bool coil = false, cap = false;
    for (int i = first; i < c->num_components; ++i) {
        switch (c->components[i]->type) {
            case COMP_INDUCTOR: coil = true; break;
            case COMP_CAPACITOR: cap = true; break;
            case COMP_GROUND: case COMP_RESISTOR: case COMP_DC_VOLTAGE:
            case COMP_DC_CURRENT: case COMP_NPN_BJT: case COMP_PNP_BJT:
            case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON: break;
            default: return false;
        }
    }
    return coil && cap;
}

/* name a b VOLTS= formula, or AMPS= for a current that goes in at a and out at b. The part may have any
   name. Returns NULL if the line is not one of these. */
static const char *nl_formula(const char *line, char word[3][64], bool *amps) {
    for (int k = 0; k < 3; k++) {
        size_t n = strcspn(line, " \t");
        if (!n || n >= sizeof word[k]) return NULL;
        memcpy(word[k], line, n);
        word[k][n] = 0;
        line += n;
        line += strspn(line, " \t");
    }
    *amps = !_strnicmp(line, "AMPS=", 5);
    if (!*amps && _strnicmp(line, "VOLTS=", 6)) return NULL;
    line += *amps ? 5 : 6;
    return line + strspn(line, " \t");
}

/* The Darlington pairs, as placed from the palette. The two that are named for a data sheet have the rating of
   its package: a TO-92, and a SOT-23 on an FR-5 board. */
static const struct { const char *name; ComponentType type; double watts; } NL_PAIR[] = {
    {"NPN_DARLINGTON", COMP_NPN_DARLINGTON, -1}, {"PNP_DARLINGTON", COMP_PNP_DARLINGTON, -1},
    {"MPSA14", COMP_NPN_DARLINGTON, .625}, {"MMBTA64", COMP_PNP_DARLINGTON, .225},
};
static int nl_pair_named(const char *name) {
    for (int k = 0; name && k < (int)(sizeof NL_PAIR / sizeof *NL_PAIR); k++) if (!_stricmp(name, NL_PAIR[k].name)) return k;
    return -1;
}

/* The values of a transistor by the names of a model card, and which kind has them: a pair has no resistances of
   its own, and a card has no rating. */
enum { NL_ANY, NL_SINGLE, NL_DOUBLE };
#define BJT(of) offsetof(ComponentProps, bjt.of)
static const struct { const char *name; size_t at; int kind; } NL_GUMMEL[] = {
    {"IS", BJT(is)}, {"BF", BJT(bf)}, {"NF", BJT(nf)}, {"BR", BJT(br)}, {"NR", BJT(nr)}, {"VAF", BJT(vaf)},
    {"VAR", BJT(var_rev)}, {"IKF", BJT(ikf)}, {"IKR", BJT(ikr)}, {"ISE", BJT(ise)}, {"NE", BJT(ne)},
    {"ISC", BJT(isc)}, {"NC", BJT(nc)}, {"CJE", BJT(cje)}, {"VJE", BJT(vje)}, {"MJE", BJT(mje)},
    {"CJC", BJT(cjc)}, {"VJC", BJT(vjc)}, {"MJC", BJT(mjc)}, {"TF", BJT(tf)}, {"XTF", BJT(xtf)},
    {"VTF", BJT(vtf)}, {"ITF", BJT(itf)}, {"TR", BJT(tr)}, {"EG", BJT(eg)}, {"XTI", BJT(xti)},
    {"XTB", BJT(xtb)}, {"TNOM", BJT(tnom)}, {"NK", BJT(nk)},
    {"RB", BJT(rb), NL_SINGLE}, {"RBM", BJT(rbm), NL_SINGLE}, {"IRB", BJT(irb), NL_SINGLE}, {"RC", BJT(rc), NL_SINGLE},
    {"PMAX", BJT(power_rating), NL_DOUBLE},
};
#undef BJT
enum { NL_GUMMELS = sizeof NL_GUMMEL / sizeof *NL_GUMMEL };
static int nl_gummel_named(const char *name, bool pair) {
    int k = 0;
    while (k < NL_GUMMELS && (_stricmp(name, NL_GUMMEL[k].name) || NL_GUMMEL[k].kind == (pair ? NL_SINGLE : NL_DOUBLE))) k++;
    return k;
}

/* A transistor whose settings stand in the line, as X1 in Q1 c b e GP_NPN IS 1f BF 200 ..., or a pair, which keeps
   those that the line leaves out. Zero is allowed. False, with the reason in `why`, for one that cannot be. */
static bool nl_gummel(Component *p, char **tok, int nt, char *why, size_t size) {
    int pair = nl_pair_named(tok[4]);
    if (pair >= 0) p->props.bjt.power_rating = NL_PAIR[pair].watts;
    else {
        p->props.bjt.ideal = false;
        p->props.bjt.vaf = p->props.bjt.ise = p->props.bjt.isc = 0;
        p->props.bjt.ne = 1.5;
        p->props.bjt.tnom = 27 + 273.15;
    }
    bool seen[NL_GUMMELS] = {false};
    for (int k = 5; k < nt; k += 2) {
        int j = nl_gummel_named(tok[k], pair >= 0);
        double v;
        if (j == NL_GUMMELS) { snprintf(why, size, "it has no setting %.20s", tok[k]); return false; }
        const char *name = NL_GUMMEL[j].name;
        if (seen[j]) { snprintf(why, size, "%s is there twice", name); return false; }
        if (k + 1 >= nt || !nl_value(tok[k + 1], &v) || !isfinite(v)) { snprintf(why, size, "%s has no value", name); return false; }
        bool warmth = !strcmp(name, "TNOM");
        if (v < 0 && !warmth && strcmp(name, "XTB") && strcmp(name, "XTI")) {
            snprintf(why, size, "%s cannot be negative", name);
            return false;
        }
        *(double *)((char *)&p->props + NL_GUMMEL[j].at) = warmth ? v + 273.15 : v;
        seen[j] = true;
    }
    if (p->props.bjt.is > 0 && p->props.bjt.bf > 0 && p->props.bjt.nf > 0 && p->props.bjt.br > 0 && p->props.bjt.nr > 0 &&
        p->props.bjt.mje < 1 && p->props.bjt.mjc < 1 && p->props.bjt.tnom > 0 && (pair < 0 || p->props.bjt.power_rating != 0))
        return true;
    snprintf(why, size, "no transistor has such values");
    return false;
}

/* The rest of this program's own transistors, and what can follow them */
static const char *const NL_OWN_BJT[] = {"NPN", "PNP", "EM_NPN", "EM_PNP", "EM_2N3904", "EM_2N3906", "Q2N2222"};
static const char *const NL_BJT_TAKES[] = {"VAF", "IKF", "IKR", "PMAX"};
static bool nl_among(const char *word, const char *const *list, size_t count) {
    for (size_t k = 0; k < count; k++) if (!_stricmp(word, list[k])) return true;
    return false;
}
bool netlist_own_transistor(const char *name) {
    return nl_pair_named(name) >= 0 || nl_among(name, NL_OWN_BJT, sizeof NL_OWN_BJT / sizeof *NL_OWN_BJT);
}
bool netlist_transistor_takes(const char *name, const char *setting) {
    return nl_pair_named(name) >= 0 ? nl_gummel_named(setting, true) < NL_GUMMELS
                                    : nl_among(setting, NL_BJT_TAKES, sizeof NL_BJT_TAKES / sizeof *NL_BJT_TAKES);
}

/* J1 d g s NJF, or PJF, then IDSS, VP and LAMBDA. */
static bool nl_jfet(Component *p, char **tok, int nt) {
    struct { const char *name; double *value; } field[] = {
        {"IDSS", &p->props.jfet.idss}, {"VP", &p->props.jfet.vp}, {"LAMBDA", &p->props.jfet.lambda},
        {"BETA", &p->props.jfet.gain}, {"VTO", &p->props.jfet.turn_on}};
    const int fields = sizeof field / sizeof *field;
    for (int k = 5; k < nt; k += 2) {
        int j = 0;
        while (j < fields && _stricmp(tok[k], field[j].name)) j++;
        if (j == fields || k + 1 >= nt || !nl_value(tok[k+1], field[j].value) || !isfinite(*field[j].value)) return false;
    }
    if (p->type == COMP_PJFET) p->props.jfet.vp = fabs(p->props.jfet.vp);
    if (p->props.jfet.gain > 0 && p->props.jfet.turn_on < 0) {      /* on at rest, the ordinary kind */
        double vto = p->props.jfet.turn_on;
        p->props.jfet.idss = p->props.jfet.gain * vto * vto;
        p->props.jfet.vp = p->type == COMP_PJFET ? -vto : vto;
        p->props.jfet.gain = p->props.jfet.turn_on = 0;
    }
    return p->props.jfet.idss > 0 && p->props.jfet.lambda >= 0 && p->props.jfet.vp != 0 && p->props.jfet.gain >= 0;
}

static bool nl_mos4(const char *kind) {
    return !_stricmp(kind, "BSIM3N") || !_stricmp(kind, "BSIM3P") || !_stricmp(kind, "GATEN") || !_stricmp(kind, "GATEP");
}

/* M1 d g s b BSIM3N W 10u L 1u M 2 VTH0 .5 ... with any values of the card
   M2 d g s b GATEN W 10u L 1u TOX 20n VTO 1 GAMMA .5 PHI .7 ... for the charge of a gate alone */
static bool nl_bsim3(Component *p, char **tok, int nt) {
    p->props.bsim3.pmos = !_stricmp(tok[5], "BSIM3P") || !_stricmp(tok[5], "GATEP");
    bool gate = p->props.bsim3.gate_only = !_strnicmp(tok[5], "GATE", 4);
    if (gate) {
        p->props.bsim3.gate_phi = .6;
        p->props.bsim3.card.CGSO = p->props.bsim3.card.CGDO = p->props.bsim3.card.CGBO = 0;
    }
    for (int k = 6; k < nt; k += 2) {
        double *field = !_stricmp(tok[k], "W") ? &p->props.bsim3.w : !_stricmp(tok[k], "L") ? &p->props.bsim3.l :
                        !_stricmp(tok[k], "M") ? &p->props.bsim3.many :
                        gate && !_stricmp(tok[k], "VTO") ? &p->props.bsim3.gate_vto :
                        gate && !_stricmp(tok[k], "GAMMA") ? &p->props.bsim3.gate_gamma :
                        gate && !_stricmp(tok[k], "PHI") ? &p->props.bsim3.gate_phi :
                        bsim3_value(&p->props.bsim3.card, tok[k]);
        if (!field || k + 1 >= nt || !nl_value(tok[k+1], field) || !isfinite(*field)) return false;
    }
    if (gate) return p->props.bsim3.many > 0 && p->props.bsim3.w > 0 && p->props.bsim3.l > 0 &&
                     p->props.bsim3.card.TOX > 0 && p->props.bsim3.gate_phi > 0 && p->props.bsim3.gate_gamma >= 0;
    return p->props.bsim3.many > 0 && bsim3_resize(p, p->props.bsim3.w, p->props.bsim3.l);
}

/* N1 d g s b VA module FROM text SET settings M 2 NAME VALUE ...
   FROM and SET are the numbers of a text and of values that many parts share, see va_part.h. Without FROM it is the
   module of that name that was read last. */
static const VaModule *nl_module(char **tok, int nt, int *at, VaId *source) {
    for (*at = 2; *at + 1 < nt && _stricmp(tok[*at], "VA"); ++*at) {}
    if (*at + 1 >= nt) return NULL;
    bool from = *at + 3 < nt && !_stricmp(tok[*at + 2], "FROM");
    for (int pass = 0; pass < 2; pass++) {
        const VaModule *m;
        char why[160];
        if (from) {
            *source = strtoull(tok[*at + 3], NULL, 16);
            m = va_kept(*source, tok[*at + 1]);
        } else m = va_find(tok[*at + 1], source);
        /* The BSIM4 MOSFET is built in. Its module is there for whoever names it and has none of that name. */
        if (m || pass || _stricmp(tok[*at + 1], BSIM4_MODULE) || !va_keep(BSIM4_TEXT, "bsim4.va", NULL, NULL, why, sizeof why))
            return m;
    }
    return NULL;
}

static bool nl_va(Component *p, char **tok, int nt, int at, VaId source, const VaModule *module) {
    char *given = p->props.va.given;
    size_t size = sizeof p->props.va.given, used = 0;
    va_become(p, source, module, at - 1);
    for (int k = at + 2; k < nt; k += 2) {
        if (k + 1 >= nt) return false;
        if (!_stricmp(tok[k], "FROM")) continue;
        if (!_stricmp(tok[k], "SET")) p->props.va.settings = strtoull(tok[k+1], NULL, 16);
        else if (!_stricmp(tok[k], "M") && !va_has(module, "M")) {
            if (!nl_value(tok[k+1], &p->props.va.many) || !(p->props.va.many > 0)) return false;
        } else {
            int n = snprintf(given + used, size - used, "%s%s=%s", used ? " " : "", tok[k], tok[k+1]);
            if (n < 0 || (size_t)n >= size - used) return false;
            used += (size_t)n;
        }
    }
    return true;
}

/* Where a .ic line starts the net of this pin. 0 if there is none. */
static double nl_start(Circuit *c, const Component *p, int term) {
    Node *n = circuit_get_node(c, p->node_ids[term]);
    for (int i = 0; n && n->name[0] && i < c->num_components; i++) {
        const Component *l = c->components[i];
        if (l->type != COMP_LABEL || !l->props.text.starts) continue;
        Node *m = circuit_get_node(c, l->node_ids[0]);
        if (m && !_stricmp(m->name, n->name)) return l->props.text.start;
    }
    return 0;
}

static int nl_place(Circuit *circuit, const char *text, char *err, size_t err_size, bool ac_preview, bool whole) {
    if (err && err_size) err[0] = 0;
    if (!circuit || !text) return -1;

    int placed = 0, skipped = 0, needs_ground = 0, approx = 0;
    bool electrical_only = false, external_bjt_caps = false, zero_inductors = false;
    bool trapezoidal = false;
    bool cold_start = false, neutral_plates = false, zero_junctions = false;
    int adaptive = -1;
    double reltol = 0;
    char first_bad[128] = "";           /* a part's name, and where there is one the reason */
    char first_approx[64] = "";
    char first_unknown[80] = "";        /* a part, and the model name on its line that stands for nothing here */
    int unknown_models = 0;
    /* below anything already on the sheet, so a paste does not land on top of it */
    float base_y = 0;
    for (int i = 0; i < circuit->num_components; i++) {
        const Component *p = circuit->components[i];
        const SubCircuitDef *def = p->type == COMP_SUBCIRCUIT ? subcircuit_find_def(p->props.subcircuit.def_id) : NULL;
        float end = p->y + (def ? def->block_height / 2 : 0) + 200.0f;
        if (end > base_y) base_y = end;
    }
    /* Blocks come in all sizes, and stand one below the other to the left of the rest. */
    float block_y = base_y + 60.0f;

    const char *cur = text;
    char line[NL_LINE];
    while (*cur) {
        const char *nlp = strchr(cur, '\n');
        size_t len = nlp ? (size_t)(nlp - cur) : strlen(cur);
        const char *start = cur;
        cur += len + (nlp ? 1 : 0);
        while (len && isspace((unsigned char)*start)) { start++; len--; }
        if (!len || *start == '*' || *start == '#' || *start == ';') continue;
        if (*start == '.') {
            while (len && isspace((unsigned char)start[len - 1])) len--;
            char net[NET_NAME_MAX], extra;
            double at;
            if (!_strnicmp(start, ".ic ", 4) && len < sizeof line) {
                memcpy(line, start, len);
                line[len] = 0;
                Component *p = sscanf(line + 4, "%15s %lf %c", net, &at, &extra) == 2 && isfinite(at) && !nl_is_ground(net)
                             ? component_create(COMP_LABEL, 160.0f + 220.0f * (float)(placed % 8),
                                                base_y + 160.0f + 200.0f * (float)(placed / 8)) : NULL;
                if (p && circuit_add_component(circuit, p) >= 0) {
                    snprintf(p->props.text.text, sizeof p->props.text.text, "%s", net);
                    p->props.text.starts = true;
                    p->props.text.start = at;
                    nl_set_net(circuit, p, 0, net);
                    placed++;
                } else {
                    if (p) component_free(p);
                    skipped++;
                    if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, ".ic");
                }
                continue;
            }
            if (len == strlen(".option trapezoidal") &&
                !_strnicmp(start, ".option trapezoidal", len)) trapezoidal = true;
            if (len == strlen(".option zero_inductors") &&
                !_strnicmp(start, ".option zero_inductors", len)) zero_inductors = true;
            if (len == strlen(".option external_bjt_caps") &&
                !_strnicmp(start, ".option external_bjt_caps", len)) external_bjt_caps = true;
            if (len == strlen(".option electrical_only") &&
                !_strnicmp(start, ".option electrical_only", len)) electrical_only = true;
            if (len == strlen(".option adaptive") &&
                !_strnicmp(start, ".option adaptive", len)) adaptive = 1;
            if (len == strlen(".option fixed_step") &&
                !_strnicmp(start, ".option fixed_step", len)) adaptive = 0;
            if (len == strlen(".option cold_start") &&
                !_strnicmp(start, ".option cold_start", len)) cold_start = true;
            if (len == strlen(".option zero_junctions") &&
                !_strnicmp(start, ".option zero_junctions", len)) zero_junctions = true;
            if (len == strlen(".option neutral_plates") &&
                !_strnicmp(start, ".option neutral_plates", len)) neutral_plates = true;
            if (len > strlen(".option reltol=") && len < strlen(".option reltol=") + 40 &&
                !_strnicmp(start, ".option reltol=", strlen(".option reltol="))) {
                char number[40];
                size_t head = strlen(".option reltol="), size = len - head;
                double v;
                memcpy(number, start + head, size);
                number[size] = 0;
                if (nl_value(number, &v) && v > 0) reltol = v;
            }
            continue;
        }
        if (len >= sizeof line) {
            /* Never build a truncated device or parse its tail as a second device. */
            skipped++;
            if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "overlong line");
            continue;
        }
        memcpy(line, start, len);
        line[len] = 0;

        /* one cell per part, eight to a row */
        float px = 160.0f + 220.0f * (float)(placed % 8);
        float py = base_y + 160.0f + 200.0f * (float)(placed / 8);

        char word[3][64];
        bool amps;
        const char *formula = nl_formula(line, word, &amps);
        if (formula) {
            Component *p = component_create(amps ? COMP_EXPR_CURRENT : COMP_EXPR_SOURCE, px, py);
            if (!p || !component_set_formula(p, formula) || circuit_add_component(circuit, p) < 0) {
                if (p) component_free(p);
                skipped++;
                if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", word[0]);
                continue;
            }
            snprintf(p->label, sizeof p->label, "%s", word[0]);
            for (int t = 0; t < 2; t++) {
                nl_set_net(circuit, p, t, word[1 + t]);
                if (nl_is_ground(word[1 + t])) needs_ground = 1;
            }
            placed++;
            continue;
        }

        char *tok[NL_MAX_TOK];
        int nt = nl_split(line, tok);
        if (nt < 0) {           /* too many fields to hold: refuse rather than use the first 24 */
            skipped++;
            if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%.40s", line);
            continue;
        }
        if (nt == 0) continue;
        if (tok[0][0] == '*' || tok[0][0] == '#' || tok[0][0] == '.') continue;  /* comment / directive */

        char kind = (char)toupper((unsigned char)tok[0][0]);
        ComponentType ty = COMP_NONE;
        int nnodes = 0;
        bool open_drain = false, power_switch = false;
        ComponentType logic = COMP_NONE, settings = COMP_NONE;
        const SubCircuitDef *block = NULL;
        const VaModule *module = NULL;
        VaId module_in = 0;
        int module_at = 0, cell_at = 0;
        int amp_part = -1;
        double param = 0, gain = 0, xtal[4] = {0};
        double rout = -1, isource = -1, isink = -1, recovery = -1;
        double trec_hi = -1, trec_lo = -1, supply = -1;
        double tnom = -1, slew = -1;
        double open_loop = NAN, gbw = NAN, rate = NAN, cmrr = NAN, rin = NAN, vcc = NAN, vee = NAN;
        char why[96] = "";                 /* what is wrong with the line, where that is known */
        double vos = NAN, tcvos = NAN, ibias = NAN, iq = NAN, tcisc = NAN;
        double rth = NAN, cth = NAN;
        switch (kind) {
            case 'R': ty = COMP_RESISTOR;  nnodes = 2; break;
            case 'C': ty = COMP_CAPACITOR; nnodes = 2; break;
            case 'L': ty = COMP_INDUCTOR;  nnodes = 2; break;
            case 'I': ty = COMP_DC_CURRENT; nnodes = 2; break;
            case 'D': ty = COMP_DIODE;     nnodes = 2; break;
            case 'V': ty = COMP_DC_VOLTAGE; nnodes = 2; break;   /* may become AC or pulse */
            case 'Q': ty = COMP_NPN_BJT;   nnodes = 3; break;
            case 'M': ty = COMP_NMOS;      nnodes = 3;
                if (nt > 5 && nl_mos4(tok[5])) {
                    ty = COMP_MOS_BSIM3; nnodes = 4;
                }
                break;
            case 'J': ty = COMP_NJFET;     nnodes = 3; break;
            case 'N':
                module = nl_module(tok, nt, &module_at, &module_in);
                nnodes = module_at - 1;
                if (module && nnodes <= va_ports(module) && nnodes <= MAX_TERMINALS) { ty = COMP_VA; break; }
                skipped++;
                if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                continue;
            case 'U':
                cell_at = nl_cell_at(tok, nt);
                nnodes = cell_at - 1;
                if (cell_at) { ty = COMP_LOGIC_CELL; break; }
                skipped++;
                if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                continue;
            case 'E': ty = COMP_VCVS;      nnodes = 4; break;
            case 'G': ty = COMP_VCCS;      nnodes = 4; break;
            /* T1 near far 50 5n - a lossless line, written the way SPICE writes it except that
               the two ports share a return. Added so a question about what a driver sees at the
               far end of a track can be ASKED from outside this program; the model behind it is
               the one --line-test has been holding to matched/open/short reflection amplitudes
               and 2T timing all along. */
            case 'T': ty = COMP_DELAY_LINE; nnodes = 2; break;
            /* A subcircuit call is only worth as much as the model standing behind the name,
               so require a known name and the matching number of terminals. OPAMP
               is worth honouring because the part behind it is BETTER than the two-line
               equivalent a netlist would otherwise have to write: a bare VCVS of gain 100k
               has no rails, so a stage whose feedback is broken reports -165 kV instead of
               sitting on a rail where it is recognisable as saturated. That difference is not
               cosmetic - it is the whole reason a finite-gain macromodel sees faults an ideal
               op-amp cannot. Three nodes, written (+in, -in, out), which is the order the
               course writes them in and the order the commented E fallback beside each X line
               confirms. Rails come from the part: +/-15 V, because the netlist does not say. */
            case 'X':
                if (nt == 5 && !_stricmp(tok[4], "LDO_REGULATOR")) { ty = COMP_7805; nnodes = 3; break; }
                if (nt == 5 && !_stricmp(tok[4], "NPN_SWITCH")) { ty = COMP_ANALOG_SWITCH; nnodes = 3; break; }
                if (nt == 6 && !_stricmp(tok[4], "XOR_GATE") &&
                    nl_value(tok[5], &param) && param > 0 && isfinite(param)) {
                    ty = COMP_XOR_GATE; nnodes = 3; break;
                }
                if (nt == 5 && !_stricmp(tok[4], "SR_LATCH")) { ty = COMP_SR_LATCH; nnodes = 3; break; }
                logic = nl_logic_type(tok, nt);
                if (logic) { ty = logic; nnodes = component_get_info(ty)->num_terminals; break; }
                if (nt >= 5 && !_stricmp(tok[4], "SCR")) { ty = COMP_SCR; nnodes = 3; break; }
                if (nt >= 5 && !_stricmp(tok[4], "TRIAC")) { ty = COMP_TRIAC; nnodes = 3; break; }
                if (nt >= 4 && !_stricmp(tok[3], "DIAC")) { ty = COMP_DIAC; nnodes = 2; break; }
                settings = nl_settings_type(tok, nt);
                if (settings) { ty = settings; nnodes = component_get_info(ty)->num_terminals; break; }
                if (nt == 8 && !_stricmp(tok[7], "SHIFT_REGISTER")) {
                    ty = COMP_SHIFT8; nnodes = 6; break;
                }
                if (nt == 7 && !_stricmp(tok[5], "SHIFT2") &&
                    nl_value(tok[6], &param) && isfinite(param) && param > 0) {
                    ty = COMP_SHIFT_REG; nnodes = 4; break;
                }
                if (nt == 7 && !_stricmp(tok[5], "TRANSFORMER") &&
                    nl_value(tok[6], &param) && isfinite(param) && param > 0) {
                    ty = COMP_TRANSFORMER; nnodes = 4; break;
                }
                if (nt == 7 && !_stricmp(tok[4], "VCO") &&
                    nl_value(tok[5], &param) && isfinite(param) && param > 0 &&
                    nl_value(tok[6], &gain) && isfinite(gain)) {
                    ty = COMP_VCO; nnodes = 3; break;
                }
                /* Named and generic amplifiers share rail recovery options. */
                if (nt >= 5 && nt % 2) {
                    for (int j = 0; j < component_part_count(); ++j) {
                        const PartModel *m = component_part_at(j);
                        if (m->type == COMP_OPAMP && !_stricmp(tok[4], m->part)) {
                            amp_part = j;
                            break;
                        }
                    }
                }
                if (amp_part >= 0 || (nt >= 7 && !_stricmp(tok[4], "REAL_OPAMP"))) {
                    bool valid = true;
                    bool lm741 = !_stricmp(tok[4], "LM741");
                    while (valid && nt >= 7) {
                        const char *key = tok[nt-2];
                        double *field = NULL;
                        if (!_stricmp(key, "TREC")) field = &recovery;
                        else if (!_stricmp(key, "TRECHI")) field = &trec_hi;
                        else if (!_stricmp(key, "TRECLO")) field = &trec_lo;
                        else if (amp_part >= 0 && !_stricmp(key, "VS")) field = &supply;
                        else if (lm741 && !_stricmp(key, "TNOM")) field = &tnom;
                        else if (lm741 && !_stricmp(key, "SR")) field = &slew;
                        else if (amp_part < 0 && !_stricmp(key, "ROUT")) field = &rout;
                        else if ((amp_part < 0 || lm741) && !_stricmp(key, "ISOURCE")) field = &isource;
                        else if ((amp_part < 0 || lm741) && !_stricmp(key, "ISINK")) field = &isink;
                        else if (lm741 || amp_part < 0) {
                            /* Signed trims require a distinct unset value. These
                               are model bounds, not production tolerances. The second
                               half is what a REAL_OPAMP takes, the first the LM741. */
                            struct { const char *name; double *value, low, high; bool lm741; } trims[] = {
                                {"VOS", &vos, -.02, .02, true}, {"TCVOS", &tcvos, -200e-6, 200e-6, true},
                                {"IBIAS", &ibias, 0, 5e-6, true}, {"IQ", &iq, 1e-6, .02, true},
                                {"TCISC", &tcisc, -.01, .01, true}, {"RTH", &rth, .01, 1e4, true},
                                {"CTH", &cth, 1e-9, 1e3, true},
                                {"GAIN", &open_loop, 1, 1e12}, {"GBW", &gbw, 1e-3, 1e12}, {"SR", &rate, 1e-9, 1e6},
                                {"VOS", &vos, -1, 1}, {"IBIAS", &ibias, -1e-3, 1e-3}, {"CMRR", &cmrr, 1, 300},
                                {"RIN", &rin, 1, 1e15}, {"VCC", &vcc, -1000, 1000}, {"VEE", &vee, -1000, 1000}
                            };
                            for (size_t j = 0; j < sizeof trims / sizeof *trims; ++j) {
                                if (trims[j].lm741 != lm741 || _stricmp(key, trims[j].name)) continue;
                                field = trims[j].value;
                                bool twice = !isnan(*field), read = nl_value(tok[nt-1], field);
                                valid = !twice && read && *field >= trims[j].low && *field <= trims[j].high;
                                if (twice) snprintf(why, sizeof why, "%s is there twice", trims[j].name);
                                else if (!read) snprintf(why, sizeof why, "%s has no value", trims[j].name);
                                else if (!valid)
                                    snprintf(why, sizeof why, "%s goes from %g to %g", trims[j].name, trims[j].low, trims[j].high);
                                break;
                            }
                            if (!field) break;
                            nt -= 2;
                            continue;
                        }
                        if (!field) break;
                        valid = *field < 0 && nl_value(tok[nt-1], field) && isfinite(*field) && *field >= 0;
                        if (field == &isource || field == &isink || field == &slew)
                            valid = valid && *field > 0;
                        if (lm741 && (field == &isource || field == &isink))
                            valid = valid && *field >= .001 && *field <= .1;
                        if (field == &tnom) valid = valid && tnom >= 20 && tnom <= 30;
                        nt -= 2;
                    }
                    if (supply >= 0)
                        valid = valid && ((!_stricmp(tok[4], "MCP6001") && supply >= 1.8 && supply <= 5.5) ||
                                          (!_stricmp(tok[4], "LM358") && supply >= 3 && supply <= 30) ||
                                          (!_stricmp(tok[4], "LM741") && supply >= 10 && supply <= 22));
                    if (amp_part < 0 && valid) {
                        /* Bandwidth and slew rate can stand as bare numbers too, but not both ways. */
                        if ((nt > 5 && !isnan(rate)) || (nt == 7 && !isnan(gbw))) {
                            valid = false;
                            snprintf(why, sizeof why, "its %s is there twice", isnan(rate) ? "bandwidth" : "slew rate");
                        }
                        const ComponentProps *as_placed = &component_get_info(COMP_OPAMP)->default_props;
                        if (!((isnan(vcc) ? as_placed->opamp.vmax : vcc) > (isnan(vee) ? as_placed->opamp.vmin : vee))) {
                            valid = false;
                            snprintf(why, sizeof why, "VCC has to be above VEE");
                        }
                    }
                    if (!valid || (amp_part >= 0 && nt != 5) ||
                        ((trec_hi >= 0) != (trec_lo >= 0)) || (trec_hi >= 0 && recovery >= 0) ||
                        (rout == 0 && (isource > 0 || isink > 0))) {
                        skipped++;
                        if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%.40s%s%s", tok[0], why[0] ? ", " : "", why);
                        continue;
                    }
                    if (amp_part >= 0) { ty = COMP_OPAMP; nnodes = 3; break; }
                }
                if (nt == 5 && (!_stricmp(tok[4], "OPAMP") || !_stricmp(tok[4], "REAL_OPAMP") ||
                                !_stricmp(tok[4], "OPAMP_5V"))) { ty = COMP_OPAMP; nnodes = 3; break; }
                if (nt == 7 && !_stricmp(tok[4], "REAL_OPAMP") &&
                    nl_value(tok[5], &param) && isfinite(param) && param > 0 &&
                    nl_value(tok[6], &gain) && isfinite(gain) && gain > 0) {
                    ty = COMP_OPAMP; nnodes = 3; break;
                }
                if (nt == 9 && !_stricmp(tok[4], "REAL_OPAMP") &&
                    !_stricmp(tok[5], "ISLEW") && !_stricmp(tok[7], "CCOMP")) {
                    // Available charging current and dominant capacitance
                    // set the slew limit. This is not input pin bias current.
                    double current, cap;
                    if (nl_value(tok[6], &current) && isfinite(current) && current > 0 &&
                        nl_value(tok[8], &cap) && isfinite(cap) && cap > 0) {
                        gain = current / cap * 1e-6;
                        if (isfinite(gain) && gain > 0) { ty = COMP_OPAMP; nnodes = 3; break; }
                    }
                }
                /* Optional series Rs, Ls, Cs and parallel holder Cp. Keep
                   the existing teaching crystal for the two-pin shorthand. */
                if ((nt == 4 || nt == 8) && !_stricmp(tok[3], "CRYSTAL")) {
                    bool valid = true;
                    for (int j = 0; j < nt - 4; j++)
                        if (!nl_value(tok[j+4], &xtal[j]) || !isfinite(xtal[j]) ||
                            xtal[j] < 0 || ((j == 1 || j == 2) && xtal[j] == 0)) valid = false;
                    if (valid) { ty = COMP_CRYSTAL; nnodes = 2; break; }
                }
                if (nt >= 4 && !_stricmp(tok[3], "NOT_GATE")) { ty = COMP_NOT_GATE; nnodes = 2; break; }
                if (nt == 5 && !_stricmp(tok[4], "XOR_GATE")) { ty = COMP_XOR_GATE; nnodes = 3; break; }
                /* An active-high open drain sinks to ground. A power switch is written
                   (a,b,ctl+,ctl-). Our control is single-ended, so reject floating returns. */
                open_drain = nt == 5 && !_stricmp(tok[4], "OPEN_DRAIN_DRIVER") && nl_is_ground(tok[3]);
                power_switch = nt == 6 && (!_stricmp(tok[5], "IDEAL_SWITCH") ||
                                           !_stricmp(tok[5], "PWM_DRIVEN_SWITCH")) && nl_is_ground(tok[4]);
                if (open_drain || power_switch) { ty = COMP_ANALOG_SWITCH; nnodes = 3; break; }
                if (nt >= 5 && !_stricmp(tok[4], "ANALOG_SWITCH")) { ty = COMP_ANALOG_SWITCH; nnodes = 3; break; }
                if (nt >= 4 && !_stricmp(tok[3], "SCHMITT_INVERTER")) { ty = COMP_SCHMITT_INV; nnodes = 2; break; }
                if (nt == 7 && !_stricmp(tok[6], "TIMER_555")) { ty = COMP_555_TIMER; nnodes = 5; break; }
                if (nt == 5 && (!_stricmp(tok[4], "LOGIC_POWER_SWITCH") ||
                                !_stricmp(tok[4], "PUMP_SWITCH"))) {
                    ty = COMP_ANALOG_SWITCH; nnodes = 3; break;
                }
                /* SPDT_SWITCH now has one: COMP_SPDT_DRIVEN, the driven changeover. Written
                   (A, B, common, control), where A is the contact a high control selects - the
                   course's DAC bit switches put vref there and ground on B. Stored (C, NC, NO,
                   CTL), so the order is remapped below. */
                if (nt == 6 && !_stricmp(tok[5], "SPDT_SWITCH")) { ty = COMP_SPDT_DRIVEN; nnodes = 4; break; }
                {
                    /* One from My Circuits. Its name follows its nets, and NAME VALUE pairs after the name, or
                       after PARAMS:, set parameters of its SPICE file. */
                    int at = nt - 1;
                    while (at >= 2 && !((block = block_called(tok[at])) != NULL && block->num_pins == at - 1)) at--;
                    if (at < 2) block = NULL;
                    int from = at + 1 + (block && at + 1 < nt && !_stricmp(tok[at + 1], "PARAMS:"));
                    if (block && at + 1 < nt) {
                        char sets[sizeof block->settings] = "", why[80] = "";
                        size_t w = 0;
                        bool pairs = !((nt - from) & 1), fits = true;
                        for (int k = from; k < nt && pairs && fits; k++) {
                            const char *gap = (k - from) & 1 ? "=" : w ? " " : "";
                            fits = w + strlen(gap) + strlen(tok[k]) < sizeof sets;
                            if (fits) w += (size_t)snprintf(sets + w, sizeof sets - w, "%s%s", gap, tok[k]);
                        }
                        int id = pairs && fits ? spice_block_with(block, sets, why, sizeof why) : 0;
                        if (!id && !first_bad[0])
                            snprintf(first_bad, sizeof first_bad, "%.40s, %s", tok[0],
                                     !pairs ? "a parameter has no value" : !fits ? "its parameters are too long" : why);
                        block = id ? subcircuit_find_def(id) : NULL;
                        if (!block) { skipped++; continue; }
                    }
                    if (block) { ty = COMP_SUBCIRCUIT; nnodes = at - 1; nt = at + 1; break; }
                }
                skipped++;
                if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                continue;
            default:
                skipped++;
                if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                continue;
        }
        if (nt < 1 + nnodes) {
            skipped++;
            if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
            continue;
        }

        /* A model name after the nodes chooses the polarity for the parts that have one. */
        const char *model = (nt > 1 + nnodes) ? tok[1 + nnodes] : NULL;
        const int pair = kind == 'Q' ? nl_pair_named(model) : -1;
        if (pair >= 0) ty = NL_PAIR[pair].type;
        else if (kind == 'Q' && model && (strstr(model, "3906") || strstr(model, "PNP") || strstr(model, "pnp")))
            ty = COMP_PNP_BJT;
        if (kind == 'M' && model && (strstr(model, "PMOS") || strstr(model, "pmos") ||
                                     strstr(model, "9540") || !_stricmp(model, "BS250")))
            ty = COMP_PMOS;

        /* Preserve the rest of the named model when a measurement
           supplies an Early voltage or a gain roll-off current. */
        double early = 0, ikf = 0, ikr = 0, pmax = 0;
        bool gummel = kind == 'Q' && model && !_strnicmp(model, "GP_", 3);
        if (kind == 'J' && model && !_stricmp(model, "PJF")) ty = COMP_PJFET;
        if (kind == 'Q' && !gummel && pair < 0) {
            bool valid = true;
            for (int k = 5; valid && k < nt; k += 2) {
                double *param = !_stricmp(tok[k], "VAF") ? &early :
                                !_stricmp(tok[k], "IKF") ? &ikf :
                                !_stricmp(tok[k], "IKR") ? &ikr :
                                !_stricmp(tok[k], "PMAX") && pmax == 0 ? &pmax : NULL;
                valid = param && k+1 < nt && nl_value(tok[k+1], param) && isfinite(*param) && *param > 0;
            }
            if (!valid) {
                skipped++;
                if (!first_bad[0])
                    snprintf(first_bad, sizeof first_bad, "%.40s, only VAF, IKF, IKR and PMAX can follow its model", tok[0]);
                continue;
            }
        }
        double bv = 5.1, rz = 7.0;
        double cjo = 50e-12, vj = 0.75, grading = 0.5;
        if (kind == 'D' && model) {
            if (!_stricmp(model, "SCHOTTKY") || !_stricmp(model, "MBR1060")) ty = COMP_SCHOTTKY;
            if (!_stricmp(model, "1N4733A")) ty = COMP_ZENER;
            if (!_stricmp(model, "VARACTOR")) {
                ty = COMP_VARACTOR;
                bool valid = true;
                for (int k = 4; valid && k < nt; k += 2) {
                    double *param = !_stricmp(tok[k], "CJO") ? &cjo : !_stricmp(tok[k], "VJ") ? &vj :
                                    !_stricmp(tok[k], "M") ? &grading : NULL;
                    valid = param && k + 1 < nt && nl_value(tok[k+1], param) && isfinite(*param);
                }
                if (!valid || cjo <= 0 || cjo > 1e-3 || vj <= 0 || grading < 0 || grading >= 1) {
                    skipped++;
                    if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                    continue;
                }
            }
            if (!_stricmp(model, "ZENER")) {
                ty = COMP_ZENER;
                bool valid = true;
                for (int k = 4; valid && k < nt; k += 2) {
                    double *param = !_stricmp(tok[k], "BV") ? &bv : !_stricmp(tok[k], "RZ") ? &rz : NULL;
                    valid = param && k + 1 < nt && nl_value(tok[k + 1], param) &&
                            isfinite(*param) && *param > 0;
                }
                if (!valid) {
                    skipped++;
                    if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                    continue;
                }
            }
        }

        /* DC bias and sine offset must agree in this model. The amplitude
           for linear AC analysis can differ, including an explicit AC 0. */
        bool source = kind == 'V' || kind == 'I';
        int wave = source && nt >= 6 && !_stricmp(tok[3], "DC") ? 5 : 3;
        double offset = 0, amplitude = 0, frequency = 1000;
        double ac_magnitude = 0;
        bool has_ac = false;
        if (source && nt > wave && (!_stricmp(tok[wave], "SIN") ||
                                    (kind == 'V' && !_stricmp(tok[wave], "TRI")))) {
            bool tri = !_stricmp(tok[wave], "TRI");
            double dc = 0;
            int next = wave + 3;
            bool valid = nt >= next && nl_value(tok[wave+1], &offset) &&
                         nl_value(tok[wave+2], &amplitude);
            if (valid && next < nt && _stricmp(tok[next], "AC"))
                valid = nl_value(tok[next++], &frequency);
            if (valid && next < nt) {
                has_ac = !tri && nt == next + 2 && !_stricmp(tok[next], "AC") &&
                         nl_value(tok[next+1], &ac_magnitude) && isfinite(ac_magnitude);
                valid = has_ac;
            }
            if (!valid || !isfinite(offset) || !isfinite(amplitude) || !isfinite(frequency) ||
                frequency <= 0 ||
                (wave == 5 && (!nl_value(tok[4], &dc) || dc != (tri ? offset - amplitude : offset)))) {
                skipped++;
                if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                continue;
            }
            ty = tri ? COMP_TRIANGLE_WAVE : kind == 'I' ? COMP_AC_CURRENT : COMP_AC_VOLTAGE;
        }
        if (source && nt > wave && !_stricmp(tok[wave], "AC")) {
            /* A sweep magnitude has no time-domain frequency. Keep the
               teaching preview opt-out independent of explicit SIN/PULSE. */
            double phase = 0;
            bool valid = nt == wave + 2 ||
                         (nt == wave + 3 && nl_value(tok[wave+2], &phase) && phase == 0);
            if (!valid || !nl_value(tok[wave+1], &ac_magnitude) || !isfinite(ac_magnitude) ||
                (wave == 5 && (!nl_value(tok[4], &offset) || !isfinite(offset)))) {
                skipped++;
                if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                continue;
            }
            has_ac = true;
            amplitude = ac_preview ? ac_magnitude : 0;
            ty = kind == 'I' ? COMP_AC_CURRENT : COMP_AC_VOLTAGE;
        }
        double pulse_ac = 0;
        if (kind == 'V' && model && !_stricmp(model, "PULSE") && nt > 11 &&
            (nt != 13 || _stricmp(tok[11], "AC") || !nl_value(tok[12], &pulse_ac) ||
             !isfinite(pulse_ac) || pulse_ac < 0)) {
            skipped++;
            if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
            continue;
        }
        double pulse[7];
        if (kind == 'I' && model && !_stricmp(model, "PULSE")) {
            bool valid = nt == 11;
            for (int k = 0; valid && k < 7; k++)
                valid = nl_value(tok[4 + k], &pulse[k]) && isfinite(pulse[k]) &&
                        (k < 2 || pulse[k] >= 0);
            if (!valid || pulse[6] <= 0) {
                skipped++;
                if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                continue;
            }
            ty = COMP_PULSE_CURRENT;
        }

        Component *p = component_create(ty, px, py);
        if (!p) { skipped++; continue; }
        if (ty == COMP_SUBCIRCUIT) {
            block_become(p, block);
            p->x = -80.0f - block->block_width / 2;
            p->y = block_y + block->block_height / 2;
            block_y += block->block_height + 80.0f;
        }
        if (((kind == 'C' || kind == 'L') && !nl_passive(p, tok, nt)) ||
            ((gummel || pair >= 0) && !nl_gummel(p, tok, nt, why, sizeof why)) ||
            (settings && !nl_settings(p, tok, nt, why, sizeof why)) || (kind == 'J' && !nl_jfet(p, tok, nt)) ||
            (ty == COMP_MOS_BSIM3 && !nl_bsim3(p, tok, nt)) ||
            (ty == COMP_VA && !nl_va(p, tok, nt, module_at, module_in, module)) ||
            (ty == COMP_LOGIC_CELL && !nl_cell(p, tok, nt, cell_at)) ||
            (ty == COMP_ANALOG_SWITCH && !nl_switch(p, tok, _stricmp(tok[4], "ANALOG_SWITCH") ? 5 : nt)) ||
            ((ty == COMP_NOT_GATE || ty == COMP_SCHMITT_INV) && !nl_gate(p, tok, nt)) ||
            (logic && !nl_logic(p, tok, nt)) ||
            ((ty == COMP_SCR || ty == COMP_TRIAC || ty == COMP_DIAC) && !nl_thyristor(p, tok, nt))) {
            component_free(p);
            skipped++;
            if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%.40s%s%s", tok[0], why[0] ? ", " : "", why);
            continue;
        }
        if (ty == COMP_VA && nnodes > 12) {         /* too tall for the rows of parts */
            float tall = 10.0f * (float)nnodes;
            p->x = -200.0f;
            p->y = block_y + tall / 2;
            block_y += tall + 80.0f;
        }
        if (circuit_add_component(circuit, p) < 0) { component_free(p); skipped++; continue; }
        snprintf(p->label, sizeof p->label, "%s", tok[0]);

        if (ty == COMP_7805) {
            p->props.dc_voltage.voltage = 3.3;
        } else if (ty == COMP_CRYSTAL && nt == 8) {
            p->props.crystal.rs = xtal[0];
            p->props.crystal.ls = xtal[1];
            p->props.crystal.cs = xtal[2];
            p->props.crystal.cp = xtal[3];
        } else if (ty == COMP_OPAMP && (amp_part >= 0 || !_stricmp(tok[4], "REAL_OPAMP"))) {
            if (amp_part >= 0) {
                component_apply_part_idx(p, amp_part);
                if (supply > 0) {
                    p->props.opamp.vmax = supply;
                    if (!_stricmp(tok[4], "LM741")) p->props.opamp.vmin = -supply;
                }
                if (tnom >= 0) component_lm741_set_nominal(p, tnom);
                if (slew > 0) p->props.opamp.slew_rate = slew;
                if (!isnan(vos)) p->props.opamp.voffset = vos;
                if (!isnan(tcvos)) p->props.opamp.offset_tc = tcvos;
                if (!isnan(ibias)) p->props.opamp.i_bias = ibias;
                if (!isnan(iq)) p->props.opamp.iq = iq;
                if (!isnan(tcisc)) component_lm741_set_limit_tc(p, tcisc);
                if (!isnan(rth)) p->props.opamp.package.r = rth;
                if (!isnan(cth)) p->props.opamp.package.c = cth;
            } else {
                p->props.opamp.ideal = false;
                if (param > 0) p->props.opamp.gbw = param;
                if (gain > 0) p->props.opamp.slew_rate = gain;  /* V/us */
                if (rout >= 0) p->props.opamp.r_out = rout;
                if (!isnan(open_loop)) p->props.opamp.gain = open_loop;
                if (!isnan(gbw)) p->props.opamp.gbw = gbw;
                if (!isnan(rate)) p->props.opamp.slew_rate = rate;
                if (!isnan(vos)) p->props.opamp.voffset = vos;
                if (!isnan(ibias)) p->props.opamp.i_bias = ibias;
                if (!isnan(cmrr)) p->props.opamp.cmrr = cmrr;
                if (!isnan(rin)) p->props.opamp.r_in = rin;
                if (!isnan(vcc)) p->props.opamp.vmax = vcc;
                if (!isnan(vee)) p->props.opamp.vmin = vee;
            }
            if (isource > 0) p->props.opamp.i_source = isource;
            if (isink > 0) p->props.opamp.i_sink = isink;
            if (recovery >= 0 || trec_hi >= 0) {
                p->props.opamp.recovery_cm = false;
                p->props.opamp.recovery_supply = false;
                p->props.opamp.recovery_slew = 0;
                p->props.opamp.recovery_span = p->props.opamp.recovery_knee = 0;
                p->props.opamp.separate_low = trec_lo >= 0;
                p->props.opamp.recovery = trec_hi >= 0 ? trec_hi : recovery;
                p->props.opamp.recovery_low = fmax(0, trec_lo);
            }
        } else if (ty == COMP_OPAMP && !_stricmp(tok[4], "OPAMP_5V")) {
            p->props.opamp.vmin = 0;
            p->props.opamp.vmax = 5;
        } else if (ty == COMP_ANALOG_SWITCH && !_stricmp(tok[4], "PUMP_SWITCH")) {
            p->props.analog_switch.r_on = 0.05;
        } else if (ty == COMP_ANALOG_SWITCH && !_stricmp(tok[4], "NPN_SWITCH")) {
            p->props.analog_switch.r_on = 10;
        } else if (ty == COMP_ANALOG_SWITCH && !_stricmp(tok[4], "LOGIC_POWER_SWITCH")) {
            p->props.analog_switch.v_on = 0.5;
            p->props.analog_switch.r_on = 0.001;
        } else if (ty == COMP_XOR_GATE && param > 0) {
            p->props.logic_gate.v_high = param;
            p->props.logic_gate.v_threshold = param * 0.5;
        } else if (ty == COMP_TRANSFORMER) {
            p->props.transformer.ideal = true;
            p->props.transformer.turns_ratio = param;
        } else if (ty == COMP_SHIFT_REG) {
            p->props.logic_gate.v_high = param;
            p->props.logic_gate.v_threshold = param / 2;
        } else if (ty == COMP_VCO) {
            p->props.ac_voltage.frequency = param;
            p->props.ac_voltage.hz_per_volt = gain;
        }
        if (open_drain || power_switch) {
            p->props.analog_switch.r_on = open_drain ? 10.0 : 1e-3;
            if (power_switch) needs_ground = 1;
        }

        /* E and G are written output-first - "E1 out 0 in vm gain" - and this VCVS lists its
           control pair first. Swapping here rather than asking the reader to write it backwards
           is the whole job of a reader: an amplifier entered in the form every book prints it
           in would otherwise come out driving its own input. */
        static const int ctl_order[4] = { 2, 3, 0, 1 };
        /* And the same job for the three-terminal devices, which was left half done.
         *
         * Every netlist in the world writes a BJT collector-base-emitter and a MOSFET
         * drain-gate-source. This program's parts carry them base-first and gate-first, and the
         * reader was handing the tokens straight across in that internal order - so a line
         * copied from any book or any other tool built a transistor with its base where its
         * collector should be. It solved, too, which is what makes it worth a comment: a
         * diode-connected device has its drain and gate on one net, so the mirror and the
         * reference that check this kind of thing came out exactly right and the error only
         * showed on the first device whose gate went somewhere else. */
        static const int bjt_order[3] = { 1, 0, 2 };    /* C B E written -> B C E stored */
        static const int fet_order[4] = { 1, 0, 2, 3 }; /* D G S (B) written -> G D S (B) stored */
        /* And once more for the op-amp, whose terminals are stored minus-first. An X line
           writes the non-inverting input first; handing that straight across would build an
           inverting amplifier out of a non-inverting one and still solve. */
        static const int oa_order[4]  = { 1, 0, 2, 3 }; /* + - OUT written -> - + OUT stored, and an OTA's bias */
        static const int ujt_order[3] = { 1, 0, 2 };    /* B2 E B1 written -> E B2 B1 stored */
        static const int spdt_order[4] = { 2, 1, 0, 3 }; /* A B C CTL written -> C NC NO CTL stored */
        static const int drain_order[3] = { 2, 0, 1 }; /* gate, bus, ground -> bus, ground, gate */
        static const int scr_order[3] = { 1, 0, 2 };   /* A G K written -> G A K stored */
        static const int triac_order[3] = { 2, 0, 1 }; /* MT2 G MT1 written -> G MT1 MT2 stored */
        bool ctl = (kind == 'E' || kind == 'G');
        bool three = (kind == 'Q' || kind == 'M' || kind == 'J');      /* a JFET is stored as a MOSFET is */
        for (int t = 0; t < nnodes && t < p->num_terminals; t++) {
            int slot = ctl ? ctl_order[t]
                     : three ? (kind == 'Q' ? bjt_order[t] : fet_order[t])
                     /* the op-amp only, not every X: the analog switch stores its pins in the
                        order a netlist writes them, so remapping it would swap IN with OUT */
                     : (kind == 'X' && (ty == COMP_OPAMP || ty == COMP_OTA)) ? oa_order[t]
                     : ty == COMP_UJT ? ujt_order[t]
                     : (kind == 'X' && ty == COMP_SPDT_DRIVEN) ? spdt_order[t]
                     : open_drain ? drain_order[t]
                     : ty == COMP_SCR ? scr_order[t]
                     : ty == COMP_TRIAC ? triac_order[t]
                     : t;
            nl_set_net(circuit, p, slot, tok[1 + t]);
            if (nl_is_ground(tok[1 + t])) needs_ground = 1;
        }

        /* the value, or the waveform */
        double v = 0;
        switch (kind) {
            case 'R':
                /* The part's own 1 k would answer for a value that nobody wrote. */
                if (!nl_value(model, &v)) {
                    circuit_delete_component(circuit, p->id);
                    skipped++;
                    if (!first_bad[0] && model) snprintf(first_bad, sizeof first_bad, "%.40s, %.40s is no value", tok[0], model);
                    else if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%.40s, it has no value", tok[0]);
                    continue;
                }
                p->props.resistor.resistance = v;
                p->props.resistor.power_rating = 1e9;   /* a written-down circuit has no package */
                break;
            case 'T': {
                /* Z0 then the ONE-WAY delay. Both are required: a line with a default impedance
                   would answer a reflection question with a number the caller never supplied,
                   which is the one thing this element exists not to do. */
                double z0 = 0, td = 0;
                bool ok = model && nl_value(model, &z0) && nt > 4 && nl_value(tok[4], &td);
                double bias = 0;
                if (nt > 5 && !_stricmp(tok[5], "IC"))
                    ok = ok && nt == 7 && nl_value(tok[6], &bias) && isfinite(bias);
                if (!ok || z0 <= 0 || td <= 0) {
                    circuit_delete_component(circuit, p->id);
                    skipped++;
                    if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                    continue;
                }
                p->props.delay_line.z0 = z0;
                p->props.delay_line.delay = td;
                p->props.delay_line.bias = bias;
                p->props.delay_line.ideal = true;
                break;
            }
            case 'I': {
                /* The same forms V takes, and it should have taken them all along.
                 *
                 * "IREF1 vdd nref1 DC 200u" used to hand nl_value the token "DC", which is not
                 * a number, so the read failed and the source silently kept the part's default
                 * of 1 mA - five times the stated current, in a circuit that still converged
                 * and still looked entirely reasonable. That is the exact failure this reader
                 * exists to avoid, and it survived because nothing here distinguishes "the
                 * caller did not say" from "the caller said something I could not read". */
                const char *w = model ? model : "0";
                if (ty == COMP_AC_CURRENT) {
                    p->props.ac_current.offset = offset;
                    p->props.ac_current.amplitude = amplitude;
                    if (!_stricmp(tok[wave], "SIN")) p->props.ac_current.frequency = frequency;
                    p->props.ac_current.has_ac_magnitude = has_ac;
                    p->props.ac_current.ac_magnitude = ac_magnitude;
                } else if (ty == COMP_PULSE_CURRENT) {
                    p->props.pulse_source.v_low = pulse[0];
                    p->props.pulse_source.v_high = pulse[1];
                    p->props.pulse_source.delay = pulse[2];
                    p->props.pulse_source.rise_time = pulse[3];
                    p->props.pulse_source.fall_time = pulse[4];
                    p->props.pulse_source.pulse_width = pulse[5];
                    p->props.pulse_source.period = pulse[6];
                } else if (!_stricmp(w, "PWL") && nt >= 6) {
                    /* No piecewise current part yet. Report the DC-only approximation. */
                    if (nl_value(tok[5], &v))
                        p->props.dc_current.current = v;
                    approx++;
                    if (!first_approx[0]) snprintf(first_approx, sizeof first_approx, "%s", tok[0]);
                } else {
                    const char *val = !_stricmp(w, "DC") ? (nt > 4 ? tok[4] : NULL) : w;
                    /* Nor may the part's own current stand for a value or a waveform that could not be read. */
                    if (!nl_value(val, &v)) {
                        circuit_delete_component(circuit, p->id);
                        skipped++;
                        if (!first_bad[0])
                            snprintf(first_bad, sizeof first_bad, "%.40s, %.40s is no value or waveform that is read here", tok[0],
                                     val ? val : "DC alone");
                        continue;
                    }
                    p->props.dc_current.current = v;
                }
                break;
            }
            case 'E': case 'G':
                if (nt > 5 && nl_value(tok[5], &v)) p->props.controlled_source.gain = v;
                break;
            case 'D':
                /* A netlist's diode breaks down only where its part or its model card says so. */
                if (ty == COMP_DIODE) p->props.diode.bv = 0;
                if (!model) break;
                if (ty == COMP_VARACTOR) {
                    p->props.diode.cjo = cjo;
                    p->props.diode.vj = vj;
                    p->props.diode.grading = grading;
                    p->varactor_cap = 0;
                } else if (ty == COMP_SCHOTTKY) {
                    p->props.schottky.is = 3.17e-5;
                    p->props.schottky.n = 1.37;
                    p->props.schottky.ideal = false;
                } else if (!_stricmp(model, "ZENER")) {
                    p->props.zener.is = 1e-14;
                    p->props.zener.vz = bv;
                    p->props.zener.rz = rz;
                    p->props.zener.ideal = false;
                    p->props.zener.series_breakdown = true;
                } else if (!_stricmp(model, "DIODE")) {
                    p->props.diode.is = 1e-14;
                } else if (!component_apply_part(p, !_stricmp(model, "D1N4148") ? "1N4148" : model)) {
                    unknown_models++;
                    if (!first_unknown[0]) snprintf(first_unknown, sizeof first_unknown, "%.30s %.40s", tok[0], model);
                }
                if (ty == COMP_DIODE && nt > 4) {
                    bool valid = true;
                    double celsius = NAN, held = NAN;
                    for (int k = 4; valid && k < nt; k += 2) {
                        const char *a = tok[k];
                        if (p->props.diode.vj == 0 && (!_stricmp(a, "CJO") || !_stricmp(a, "VJ") || !_stricmp(a, "M"))) {
                            p->props.diode.vj = 1;
                            p->props.diode.grading = .5;
                        }
                        double *param = !_stricmp(a, "IS") ? &p->props.diode.is :
                                        !_stricmp(a, "N") ? &p->props.diode.n :
                                        !_stricmp(a, "CJO") ? &p->props.diode.cjo :
                                        !_stricmp(a, "VJ") ? &p->props.diode.vj :
                                        !_stricmp(a, "M") ? &p->props.diode.grading :
                                        !_stricmp(a, "TT") ? &p->props.diode.tt :
                                        !_stricmp(a, "BV") ? &p->props.diode.vbr :
                                        !_stricmp(a, "IBV") ? &p->props.diode.ibr :
                                        !_stricmp(a, "NBV") ? &p->props.diode.nbr :
                                        !_stricmp(a, "IBVL") ? &p->props.diode.ibl :
                                        !_stricmp(a, "NBVL") ? &p->props.diode.nbl :
                                        !_stricmp(a, "TBV1") ? &p->props.diode.tbv1 :
                                        !_stricmp(a, "TBV2") ? &p->props.diode.tbv2 :
                                        !_stricmp(a, "IKF") ? &p->props.diode.ikf :
                                        !_stricmp(a, "ISR") ? &p->props.diode.isr :
                                        !_stricmp(a, "NR") ? &p->props.diode.nr :
                                        !_stricmp(a, "EG") ? &p->props.diode.eg :
                                        !_stricmp(a, "XTI") ? &p->props.diode.xti :
                                        !_stricmp(a, "TNOM") ? &celsius :
                                        !_stricmp(a, "T_ABS") ? &held : NULL;
                        valid = param && k+1 < nt && nl_value(tok[k+1], param) && isfinite(*param) &&
                                (*param >= 0 || param == &celsius || param == &held || !_strnicmp(a, "TBV", 3)) &&
                                (_stricmp(a, "M") || *param < 1) &&
                                (*param > 0 || !_stricmp(a, "M") || !_stricmp(a, "TT") || !_stricmp(a, "CJO") ||
                                 !_stricmp(a, "IS") ||
                                 param == &celsius || param == &held || !_strnicmp(a, "TBV", 3));
                    }
                    /* Any of the settings only a model card has makes it one, taken at 27 C unless it says. */
                    bool card = !isnan(celsius) || !isnan(held) || p->props.diode.vbr > 0 || p->props.diode.ikf > 0 ||
                                p->props.diode.isr > 0 || p->props.diode.eg > 0 || p->props.diode.xti > 0;
                    if (card) {
                        p->props.diode.tnom = (isnan(celsius) ? 27 : celsius) + 273.15;
                        if (!(p->props.diode.eg > 0)) p->props.diode.eg = 1.11;
                        if (!(p->props.diode.xti > 0)) p->props.diode.xti = 3;
                        if (!(p->props.diode.vj > 0)) p->props.diode.vj = 1;
                        if (p->props.diode.vbr > 0 && !(p->props.diode.ibr > 0)) p->props.diode.ibr = 1e-10;
                        if (!isnan(held)) p->props.diode.t_abs = held + 273.15;
                        valid = valid && p->props.diode.tnom > 0 && (isnan(held) || held > -273);
                    }
                    if (!valid) {
                        circuit_delete_component(circuit, p->id);
                        skipped++;
                        if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                        continue;
                    }
                }
                break;
            case 'Q': case 'M': {
                if (ty == COMP_MOS_BSIM3 || pair >= 0) break;
                bool known = !model || gummel || component_apply_part(p, model);
                if (kind == 'Q' && !known) {    /* the generic transistor stands in, and the message says so */
                    if (!netlist_own_transistor(model)) {
                        unknown_models++;
                        if (!first_unknown[0]) snprintf(first_unknown, sizeof first_unknown, "%.30s %.40s", tok[0], model);
                    }
                }
                /* Optional course Ebers-Moll models specify IS, BF and BR. */
                if (kind == 'Q' && model && (!_stricmp(model, "EM_NPN") || !_stricmp(model, "EM_PNP") ||
                    !_stricmp(model, "EM_2N3904") || !_stricmp(model, "EM_2N3906"))) {
                    bool npn3904 = !_stricmp(model, "EM_2N3904"), pnp3906 = !_stricmp(model, "EM_2N3906");
                    p->props.bjt.is = npn3904 ? 6.734e-15 : pnp3906 ? 1.41e-15 : 1e-14;
                    p->props.bjt.bf = npn3904 ? 416.4 : pnp3906 ? 180.7 : 100;
                    p->props.bjt.br = npn3904 ? .7371 : pnp3906 ? 4.977 : 1;
                    /* EE Review's solve-op.js uses this fixed junction slope.
                       A few tenths of a millivolt matter in stacked bias networks. */
                    p->props.bjt.fixed_vt = .025852;
                    p->props.bjt.ideal = true;
                }
                if (kind == 'Q' && model && !_stricmp(model, "Q2N2222")) {
                    /* Simplified Ebers-Moll parameters used in EE Review. */
                    p->props.bjt.is = 1.4e-14;
                    p->props.bjt.bf = 200;
                    p->props.bjt.br = 3;
                    p->props.bjt.ideal = true;
                }
                if (kind == 'Q') {
                    if (early > 0) {
                        p->props.bjt.vaf = early;
                        p->props.bjt.ideal = false;
                    }
                    if (ikf > 0) p->props.bjt.ikf = ikf;
                    if (ikr > 0) p->props.bjt.ikr = ikr;
                    /* An electrical model alone need not specify a package or heatsink. */
                    if (pmax > 0) p->props.bjt.power_rating = pmax;
                    else if (!p->part[0] && (!model || (_stricmp(model, "EM_2N3904") &&
                             _stricmp(model, "EM_2N3906") && _stricmp(model, "Q2N2222"))))
                        p->props.bjt.power_rating = -1;
                    break;
                }
                /* W= and L= after the model, in either order, as every netlist writes them.
                 *
                 * The stamp works from the ratio, and the default geometry is W/L = 10. A course
                 * that specifies W/L = 90 and is silently given 10 gets nine times too little
                 * drain current out of an answer that looks entirely reasonable - so a W= or L=
                 * that cannot be read, or that is not positive, DROPS the device rather than
                 * falling back. Absent is different from unreadable: no W= at all means the
                 * caller did not ask, and the model's own geometry stands.
                 */
                /* nl_split turns '=' into a space, so "W=90u" arrives as the two tokens "W" and
                   "90u" - the keyword and its value are never one string here. That also makes
                   "W = 90u" and "W 90u" read the same, which is free and harmless. */
                bool bad_geom = false;
                bool saw_cgs = false, saw_cgd = false, saw_cds = false, geometric_caps = false;
                bool saw_cgd0 = false, saw_vgd = false, saw_cds0 = false, saw_vds = false;
                ThermalPole poles[THERMAL_POLES] = {0};
                for (int t = 1 + nnodes; t < nt; t++) {
                    const char *a = tok[t];
                    if (!a || !a[0]) continue;
                    if (!_strnicmp(a, "RTH", 3) || !_strnicmp(a, "CTH", 3)) {
                        int j = a[3] ? a[3] - '1' : 0;
                        if (j < 0 || j >= THERMAL_POLES || (a[3] && a[4])) {
                            bad_geom = true;
                            break;
                        }
                        double *field = (a[0] == 'R' || a[0] == 'r') ? &poles[j].r : &poles[j].c;
                        if (*field || ++t >= nt || !nl_value(tok[t], field) ||
                            !isfinite(*field) || *field <= 0) { bad_geom = true; break; }
                        continue;
                    }
                    if (!_stricmp(a, "GATECAPS")) {
                        if (++t >= nt || _stricmp(tok[t], "EXTERNAL")) { bad_geom = true; break; }
                        p->props.mosfet.external_gate_caps = true;
                        p->props.mosfet.ideal = false;
                        continue;
                    }
                    bool is_w   = (a[0] == 'W' || a[0] == 'w') && !a[1];   /* single letter, so */
                    bool is_l   = (a[0] == 'L' || a[0] == 'l') && !a[1];   /* L is not LAMBDA */
                    bool is_lam = !_stricmp(a, "LAMBDA");
                    bool is_kp = !_stricmp(a, "KP");
                    if (!_stricmp(a, "VTH") || !_stricmp(a, "TNOM") ||     /* with its sign, from a model card */
                        !_stricmp(a, "KSUBTHRES") || !_stricmp(a, "MTRIODE") || !_stricmp(a, "ACGD") ||
                        !_stricmp(a, "VTOTC") || !_stricmp(a, "THETA") || !_stricmp(a, "T_ABS") ||
                        !_stricmp(a, "VSATL") || !_stricmp(a, "FBODY") || !_stricmp(a, "SIGMA") ||
                        !_stricmp(a, "GAMMA") || !_stricmp(a, "PHI")) {
                        double value;
                        if (++t >= nt || !nl_value(tok[t], &value) || !isfinite(value)) { bad_geom = true; break; }
                        if (!_stricmp(a, "VTH")) p->props.mosfet.vth = value;
                        else if (!_stricmp(a, "KSUBTHRES")) p->props.mosfet.soft = fmax(0, value);
                        else if (!_stricmp(a, "MTRIODE")) p->props.mosfet.mtriode = fmax(0, value);
                        else if (!_stricmp(a, "ACGD")) p->props.mosfet.cgd_a = fmax(0, value);
                        else if (!_stricmp(a, "VTOTC")) p->props.mosfet.vth_tc = value + .002;
                        else if (!_stricmp(a, "THETA")) p->props.mosfet.theta = fmax(0, value);
                        else if (!_stricmp(a, "T_ABS")) p->props.mosfet.t_abs = fmax(1, value + 273.15);
                        else if (!_stricmp(a, "VSATL")) p->props.mosfet.v_sat = fmax(0, value);
                        else if (!_stricmp(a, "FBODY")) p->props.mosfet.body_factor = fmax(0, value);
                        else if (!_stricmp(a, "GAMMA")) p->props.mosfet.gamma = fmax(0, value), p->props.mosfet.depletes = true;
                        else if (!_stricmp(a, "PHI")) p->props.mosfet.phi = fmax(.01, value);
                        else if (!_stricmp(a, "SIGMA")) p->props.mosfet.feedback = fmax(0, value);
                        else p->props.mosfet.tnom = value + 273.15;
                        p->props.mosfet.ideal = false;
                        continue;
                    }
                    bool is_vto = !_stricmp(a, "VTO");
                    bool is_tox = !_stricmp(a, "TOX");
                    bool is_cgso = !_stricmp(a, "CGSO");
                    bool is_cgdo = !_stricmp(a, "CGDO");
                    bool is_cgs = !_stricmp(a, "CGS");
                    bool is_cgd = !_stricmp(a, "CGD");
                    bool is_cds = !_stricmp(a, "CDS");
                    if (!_stricmp(a, "CGD0") || !_stricmp(a, "VGD") ||
                        !_stricmp(a, "CDS0") || !_stricmp(a, "VDS")) {
                        double value;
                        if (++t >= nt || !nl_value(tok[t], &value) || !isfinite(value) || value <= 0) {
                            bad_geom = true;
                            break;
                        }
                        if (!_stricmp(a, "CGD0")) { p->props.mosfet.cgd0 = value; saw_cgd0 = true; }
                        else if (!_stricmp(a, "VGD")) { p->props.mosfet.vgd = value; saw_vgd = true; }
                        else if (!_stricmp(a, "CDS0")) { p->props.mosfet.cds0 = value; saw_cds0 = true; }
                        else { p->props.mosfet.vds = value; saw_vds = true; }
                        p->props.mosfet.ideal = false;
                        continue;
                    }
                    bool capacitance = is_cgs || is_cgd || is_cds || is_cgso || is_cgdo;
                    if (!is_w && !is_l && !is_lam && !is_kp && !is_vto && !is_tox && !capacitance) continue;
                    double g = 0;
                    if (t + 1 >= nt || !nl_value(tok[t + 1], &g) || !isfinite(g) ||
                        (!is_vto && (capacitance || is_lam ? g < 0 : g <= 0))) { bad_geom = true; break; }
                    if (is_cgs || is_cgd || is_cds) {
                        if (is_cgs) { p->props.mosfet.cgs = g; saw_cgs = true; }
                        if (is_cgd) { p->props.mosfet.cgd = g; saw_cgd = true; }
                        if (is_cds) { p->props.mosfet.cds = g; saw_cds = true; }
                        p->props.mosfet.ideal = false;
                        t++;
                        continue;
                    }
                    /* TOX sets intrinsic capacitance independently of the
                       specified KP. Overlap is per metre of channel width. */
                    if (is_tox || is_cgso || is_cgdo) {
                        geometric_caps = true;
                        if (is_tox) p->props.mosfet.tox = g;
                        if (is_cgso) p->props.mosfet.cgso = g;
                        if (is_cgdo) p->props.mosfet.cgdo = g;
                        p->props.mosfet.ideal = false;
                    }
                    else if (is_w) p->props.mosfet.w = g;
                    else if (is_l) p->props.mosfet.l = g;
                    else if (is_kp) p->props.mosfet.kp = g;
                    else if (is_vto) p->props.mosfet.vth = ty == COMP_PMOS ? -fabs(g) : g;
                    else {
                        /* Channel-length modulation, and it has to take the device out of ideal
                           mode to mean anything: the stamp reads lambda only when !ideal, and
                           `ideal` is the default. Setting LAMBDA and leaving the flag alone would
                           put a number in the part that the solver never looks at - an editable
                           parameter that does not stamp, which this codebase has shipped before
                           and now checks for. Asking for channel-length modulation is asking for
                           the model that has it. */
                        p->props.mosfet.lambda = g;
                        p->props.mosfet.ideal = false;
                    }
                    t++;                                        /* the value is consumed */
                }
                /* A lumped gate needs both branches. Never add the oxide
                   model on top of measured terminal capacitances. */
                if (saw_cgs != saw_cgd || (saw_cgs && geometric_caps)) bad_geom = true;
                /* An explicit network replaces the entire preset. Do not
                   silently retain a slow package pole or skip a gap. */
                for (int j = 0; j < THERMAL_POLES; ++j) {
                    if (!poles[j].r && !poles[j].c) continue;
                    double tau = poles[j].r * poles[j].c;
                    if (!(tau > 0) || !isfinite(tau) || (j && !poles[j-1].r)) bad_geom = true;
                }
                if (poles[0].r > 0) {
                    memcpy(p->props.mosfet.poles, poles, sizeof poles);
                    p->props.mosfet.ideal = false;
                }
                if (saw_cgs || geometric_caps) p->props.mosfet.fixed_gate_caps = saw_cgs;
                /* A user-specified constant replaces the entire fitted
                   branch, including when the constant is zero. */
                if ((saw_cgd || geometric_caps) && !saw_cgd0)
                    p->props.mosfet.cgd0 = p->props.mosfet.vgd = 0;
                if (saw_cds && !saw_cds0)
                    p->props.mosfet.cds0 = p->props.mosfet.vds = 0;
                if (saw_cgd0 != (saw_vgd || p->props.mosfet.cgd_a > 0) || (saw_cgd0 && (!p->props.mosfet.fixed_gate_caps ||
                    p->props.mosfet.cgd0 < p->props.mosfet.cgd))) bad_geom = true;
                if (saw_cds0 != saw_vds || (saw_cds0 && p->props.mosfet.cds0 < p->props.mosfet.cds))
                    bad_geom = true;
                if (bad_geom) {
                    circuit_delete_component(circuit, p->id);
                    skipped++;
                    if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                    continue;
                }
                break;
            }
            case 'V': {
                const char *w = model ? model : "0";
                if (ty == COMP_AC_VOLTAGE) {
                    p->props.ac_voltage.offset = offset;
                    p->props.ac_voltage.amplitude = amplitude;
                    if (!_stricmp(tok[wave], "SIN")) p->props.ac_voltage.frequency = frequency;
                    p->props.ac_voltage.has_ac_magnitude = has_ac;
                    p->props.ac_voltage.ac_magnitude = ac_magnitude;
                } else if (ty == COMP_TRIANGLE_WAVE) {
                    p->props.triangle_wave.offset = offset;
                    p->props.triangle_wave.amplitude = amplitude;
                    p->props.triangle_wave.frequency = frequency;
                } else if (!_stricmp(w, "PULSE") && nt >= 6) {
                    circuit_delete_component(circuit, p->id);
                    p = component_create(COMP_PULSE_SOURCE, px, py);
                    if (!p || circuit_add_component(circuit, p) < 0) { if (p) component_free(p); skipped++; continue; }
                    snprintf(p->label, sizeof p->label, "%s", tok[0]);
                    nl_set_net(circuit, p, 0, tok[1]); nl_set_net(circuit, p, 1, tok[2]);
                    double a[7] = { 0, 5, 0, 1e-9, 1e-9, 1e-3, 2e-3 };
                    for (int k = 0; k < 7 && 4 + k < nt; k++) nl_value(tok[4 + k], &a[k]);
                    p->props.pulse_source.v_low = a[0];
                    p->props.pulse_source.v_high = a[1];
                    p->props.pulse_source.delay = a[2];
                    p->props.pulse_source.rise_time = a[3];
                    p->props.pulse_source.fall_time = a[4];
                    p->props.pulse_source.pulse_width = a[5];
                    p->props.pulse_source.period = a[6];
                    p->props.pulse_source.spice_timing = true;
                    p->props.pulse_source.ac_magnitude = pulse_ac;
                } else if (!_stricmp(w, "PWL") && nt >= 6) {
                    /* PWL(t0 v0 t1 v1 ...) - the form a course reaches for when it wants one
                       named edge at a named instant rather than a repeating waveform, which is
                       why repeat is off here: SPICE holds the last value forever, and the part
                       defaults the other way. A trailing time with no value is dropped rather
                       than paired with a zero, since the pair is the unit. */
                    circuit_delete_component(circuit, p->id);
                    p = component_create(COMP_PWL_SOURCE, px, py);
                    if (!p || circuit_add_component(circuit, p) < 0) { if (p) component_free(p); skipped++; continue; }
                    snprintf(p->label, sizeof p->label, "%s", tok[0]);
                    nl_set_net(circuit, p, 0, tok[1]); nl_set_net(circuit, p, 1, tok[2]);
                    int np = 0, end = nt;
                    double from = 0;            /* PWL t0 v0 ... REPEAT t: what comes after t goes round */
                    bool again = nt >= 8 && !_stricmp(tok[nt - 2], "REPEAT") && nl_value(tok[nt - 1], &from);
                    if (again) end = nt - 2;
                    for (int k = 4; k + 1 < end && end <= 4 + 2 * 32 + 1; k += 2) {
                        double tt = 0, vv = 0;
                        if (!nl_value(tok[k], &tt) || !nl_value(tok[k + 1], &vv)) break;
                        p->props.pwl_source.times[np] = tt;
                        p->props.pwl_source.values[np] = vv;
                        np++;
                    }
                    if (np < 1) {   /* nothing readable: a source with the part's demo waveform
                                       in it would answer with an edge the caller never wrote */
                        circuit_delete_component(circuit, p->id);
                        skipped++;
                        if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
                        continue;
                    }
                    p->props.pwl_source.num_points = np;
                    p->props.pwl_source.repeat = again;
                    p->props.pwl_source.repeat_period = 0;
                    p->props.pwl_source.repeat_from = from;
                } else {
                    const char *val = !_stricmp(w, "DC") ? (nt > 4 ? tok[4] : NULL) : w;
                    /* Nor may the part's own voltage stand for a value or a waveform that could not be read. */
                    if (!nl_value(val, &v)) {
                        circuit_delete_component(circuit, p->id);
                        skipped++;
                        if (!first_bad[0])
                            snprintf(first_bad, sizeof first_bad, "%.40s, %.40s is no value or waveform that is read here", tok[0],
                                     val ? val : "DC alone");
                        continue;
                    }
                    p->props.dc_voltage.voltage = v;
                }
                break;
            }
            default: break;
        }
        placed++;
    }

    /* One ground symbol for the reference net. Every terminal named 0 joins it by name, so the
       circuit has a reference without a single wire being drawn. Without this a pasted table
       solves to nothing: every node floats and the matrix is singular. */
    if (needs_ground) {
        bool have = false;
        for (int i = 0; i < circuit->num_components; i++)
            if (circuit->components[i]->type == COMP_GROUND) {
                Node *n = circuit_get_node(circuit, circuit->components[i]->node_ids[0]);
                if (n && !_stricmp(n->name, "0")) have = true;
            }
        if (!have) {
            Component *g = component_create(COMP_GROUND, 40.0f, base_y + 160.0f);
            if (g && circuit_add_component(circuit, g) >= 0) {
                Node *n = circuit_get_node(circuit, g->node_ids[0]);
                if (n) snprintf(n->name, NET_NAME_MAX, "0");
                placed++;
            } else if (g) component_free(g);
        }
    }

    // Generic part wattages do not describe surge-rated equipment. This
    // explicit directive affects only the parts imported in this operation.
    if (electrical_only)
        for (int i = circuit->num_components - placed; i < circuit->num_components; i++)
            circuit->components[i]->thermal.max_temperature = 0;
    if (trapezoidal || (zero_inductors && nl_free_lc(circuit, circuit->num_components - placed)))
        for (int i = circuit->num_components - placed; i < circuit->num_components; i++) {
            Component *p = circuit->components[i];
            if (p->type == COMP_INDUCTOR) p->props.inductor.trapezoidal = true;
            if (p->type == COMP_CAPACITOR) p->props.capacitor.trapezoidal = true;
        }
    if (zero_inductors)
        for (int i = circuit->num_components - placed; i < circuit->num_components; i++) {
            Component *p = circuit->components[i];
            if (p->type == COMP_INDUCTOR) p->props.inductor.zero_start = true;
        }
    if (external_bjt_caps)
        for (int i = circuit->num_components - placed; i < circuit->num_components; i++) {
            Component *p = circuit->components[i];
            if (!component_is_bipolar(p->type)) continue;
            p->props.bjt.tf = p->props.bjt.tr = p->props.bjt.cje = p->props.bjt.cjc = 0;
        }
    if (placed && placed == circuit->num_components) {
        bool edges = false, analog = false, stored = false, preset = false;
        circuit->zero_junctions = zero_junctions || cold_start;
        for (int i = 0; i < placed; ++i) {
            Component *p = circuit->components[i];
            if (p->type == COMP_CAPACITOR && (p->props.capacitor.voltage != 0 || p->props.capacitor.force_zero))
                preset = true;
            if (component_is_bipolar(p->type) &&
                (p->props.bjt.tf > 0 || p->props.bjt.tr > 0 || p->props.bjt.cje > 0 || p->props.bjt.cjc > 0))
                stored = true;
            if ((p->type == COMP_NMOS || p->type == COMP_PMOS) && p->props.mosfet.body_tt > 0)
                stored = true;
            if ((p->type == COMP_DIODE || p->type == COMP_VARACTOR) && !p->props.diode.ideal &&
                (p->props.diode.cjo > 0 || p->props.diode.tt > 0)) stored = true;
            switch (p->type) {
                case COMP_PULSE_SOURCE: case COMP_PULSE_CURRENT: case COMP_PWL_SOURCE:
                    edges = true; break;
                case COMP_CAPACITOR: case COMP_INDUCTOR: case COMP_NPN_BJT: case COMP_PNP_BJT:
                case COMP_NMOS: case COMP_PMOS: case COMP_DIODE: case COMP_VARACTOR: case COMP_MOS_BSIM3: case COMP_VA:
                case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_SCR: case COMP_TRIAC:
                case COMP_DIAC:
                    analog = true; break;
                default: break;
            }
        }
        circuit->resolve_startup = stored && (circuit->zero_junctions || preset);
        circuit->adaptive_capture = adaptive != 0;
        circuit->adaptive_asked = adaptive > 0;
        circuit->fixed_steps = adaptive == 0;
        /* The other programs allow a step 0.001 by default, and our own scale answers to that. */
        circuit->step_tolerance = reltol > 0 ? CLAMP(reltol, 1e-7, 1e-2) / 1e-3 : 0;
    }
    if (cold_start || neutral_plates) {
        for (int i = circuit->num_components - placed; i < circuit->num_components; i++) {
            Component *p = circuit->components[i];
            if (p->type == COMP_DELAY_LINE) p->props.delay_line.cold = cold_start;
            if (p->type != COMP_CAPACITOR) continue;
            p->props.capacitor.neutral_plates = neutral_plates;
            if (cold_start && p->props.capacitor.voltage == 0)
                p->props.capacitor.voltage = nl_start(circuit, p, 0) - nl_start(circuit, p, 1);
            if (cold_start && p->props.capacitor.voltage == 0) p->props.capacitor.force_zero = true;
        }
    }
    circuit->topology_dirty = true;
    if (err && err_size) {
        int w = 0;
        w = snprintf(err, err_size, "placed %d part%s", placed, placed == 1 ? "" : "s");
        if (skipped && w > 0 && (size_t)w < err_size)
            w += snprintf(err + w, err_size - (size_t)w, ", skipped %d line%s (first: %s)",
                          skipped, skipped == 1 ? "" : "s", first_bad);
        /* Flattened is not skipped and it is not placed-as-written either, so it gets said out
           loud. A source whose waveform was thrown away still solves, and the operating point
           it gives is right - which is exactly why nobody would go looking for it. */
        if (approx && w > 0 && (size_t)w < err_size)
            w += snprintf(err + w, err_size - (size_t)w, ", flattened %d source%s to DC (first: %s)",
                     approx, approx == 1 ? "" : "s", first_approx);
        /* A name that stands for no model here leaves the generic part of its kind: another transistor or diode
           than the one that was written is solved, with an answer that looks as good. */
        if (unknown_models && w > 0 && (size_t)w < err_size)
            w += snprintf(err + w, err_size - (size_t)w, ", %d model name%s not known and the generic part used (first: %s)",
                          unknown_models, unknown_models == 1 ? "" : "s", first_unknown);
        if (whole && placed && w > 0 && (size_t)w < err_size)
            nl_check_connections(circuit, circuit->num_components - placed, err + w, err_size - (size_t)w);
    }
    return placed ? placed : -1;
}

/* Adds a remark to the message, as much of it as fits. */
static void nl_remark(char *err, size_t size, const char *form, const char *what) {
    size_t n = err ? strlen(err) : 0;
    if (err && n + 1 < size) snprintf(err + n, size - n, form, what);
}

static int nl_plain(Circuit *circuit, const char *text, char *err, size_t err_size, bool ac_preview, bool whole) {
    NetText b = {0};
    int expanded = 0, n = -1;
    if (nl_expand_models(circuit, text, &b, &expanded)) {
        n = nl_place(circuit, expanded ? b.data : text, err, err_size, ac_preview, whole);
        if (expanded && err && strlen(err) < err_size) {
            size_t len = strlen(err);
            snprintf(err + len, err_size - len, ", %d functional model(s)", expanded);
        }
    } else if (err && err_size) snprintf(err, err_size, "model expansion failed or winding reused");
    free(b.data);
    return n;
}

/* `folder` holds the files that the text includes. It is NULL for text from the clipboard, which may not
   reach for any. */
static int nl_build(Circuit *circuit, const char *text, char *err, size_t err_size, bool ac_preview,
                    const char *folder, SpiceDeck *deck) {
    if (!circuit || !text) return -1;
    char *plain = spice_deck_read(text, folder, deck);
    int n = nl_plain(circuit, plain ? plain : text, err, err_size, ac_preview, true);
    if (plain && n > 0 && fabs(g_environment.temperature - deck->celsius) > .05) {
        char warm[24];
        snprintf(warm, sizeof warm, "%.4g", deck->celsius);
        nl_remark(err, err_size, ", written for %s C", warm);
    }
    if (plain && n > 0 && deck->lefts && err) {
        nl_remark(err, err_size, "%s", ". Left out: ");
        size_t used = strlen(err);
        spice_deck_left(deck, err + used, err_size - used);
    }
    spice_deck_done(deck);
    free(plain);
    return n;
}

int netlist_build_inside(Circuit *circuit, const char *plain, char *err, size_t err_size) {
    return nl_plain(circuit, plain, err, err_size, false, false);
}

int netlist_build(Circuit *circuit, const char *text, char *err, size_t err_size) {
    SpiceDeck deck;
    return nl_build(circuit, text, err, err_size, true, NULL, &deck);
}

int netlist_build_file(Circuit *circuit, const char *path, char *err, size_t err_size) {
    return netlist_build_preview(circuit, path, err, err_size, NULL, true);
}

/* Use the existing Thevenin stamp. Keep supplies, pulses and controlled
   sources untouched, and keep the ideal-source behavior unless requested. */
bool netlist_ac_series(Circuit *c, const char *ohms, char *message, size_t size) {
    char *end = NULL;
    double r = ohms ? strtod(ohms, &end) : 0;
    if (!isfinite(r) || r <= 0 || !end || *end) {
        snprintf(message, size, "--ac-rser expects a positive resistance in ohms");
        return false;
    }
    int count = 0;
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (p->type != COMP_AC_VOLTAGE) continue;
        p->props.ac_voltage.r_series = r;
        p->props.ac_voltage.ideal = false;
        count++;
    }
    if (!count) {
        snprintf(message, size, "--ac-rser found no AC voltage sources");
        return false;
    }
    snprintf(message, size, "%.8g ohm series resistance on %d AC voltage source(s)", r, count);
    return true;
}

/* Smallest nonzero transition in an imported pulse train. */
static double nl_pulse_edge(const Circuit *c) {
    double edge = INFINITY;
    for (int i = 0; i < c->num_components; ++i) {
        const Component *p = c->components[i];
        if (p->type != COMP_PULSE_SOURCE && p->type != COMP_PULSE_CURRENT) continue;
        if (p->props.pulse_source.v_low == p->props.pulse_source.v_high) continue;
        double rise = p->props.pulse_source.rise_time;
        double fall = p->props.pulse_source.fall_time;
        if (rise > 0 && rise < edge) edge = rise;
        if (fall > 0 && fall < edge) edge = fall;
    }
    return edge;
}

static double nl_preview(Circuit *c, char *text, int *steps) {
    for (char *line = text; line && *line; ) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        char *tok[NL_MAX_TOK];
        int nt = nl_split(line, tok);
        line = next;
        if (nt < 3 || _stricmp(tok[0], ".scope")) continue;
        double span;
        int first = 2;
        if (nt >= 5 && !_stricmp(tok[2], "steps")) {
            char *end;
            long count = strtol(tok[3], &end, 10);
            if (*end || count < 400 || count > 100000) return 0;
            *steps = (int)count;
            first = 4;
        }
        if (!nl_value(tok[1], &span) || !(span > 0) || !isfinite(span) ||
            nt - first > MAX_PROBES - c->num_probes) return 0;
        Node *nodes[MAX_PROBES] = {0};
        for (int i = first; i < nt; i++) {
            for (int j = 0; j < c->num_nodes; j++)
                if (!_stricmp(c->nodes[j].name, tok[i])) {
                    nodes[i-first] = &c->nodes[j];
                    break;
                }
            if (!nodes[i-first]) return 0;
        }
        for (int i = first; i < nt; i++) {
            Node *node = nodes[i-first];
            int id = circuit_add_probe(c, node->id, node->x, node->y);
            if (id < 1) return 0;
            Probe *p = &c->probes[id-1];
            snprintf(p->label, sizeof p->label, "%s", node->name);
        }
        if (first == 2) {
            /* Leave explicit steps= alone. Target ten intervals per edge
               within the preview budget. Prefer whole intervals when the
               span is an integer multiple of the transition time, so
               repeated switching edges land at the same sample phase. */
            double edge = nl_pulse_edge(c);
            if (isfinite(edge) && edge < 10 * span / *steps) {
                double edges = span / edge;
                int target = (int)fmin(100000.0, ceil(10 * edges));
                if (edges <= 100000 && fabs(edges - round(edges)) < 1e-7) {
                    int units = (int)round(edges);
                    int aligned = MIN(10, 100000 / units) * units;
                    if (aligned >= *steps && aligned >= 0.9 * target) target = aligned;
                }
                *steps = target;
            }
        }
        return span;
    }
    return 0;
}

/* A pulse can look rectangular while a whole switching peak falls between
   samples. Four intervals is a warning threshold, not an accuracy guarantee. */
bool netlist_edge_warning(const Circuit *c, double dt, char *message, size_t size) {
    double edge = nl_pulse_edge(c);
    if (edge >= 4 * dt) return false;
    snprintf(message, size, "Pulse edge %.3g s at dt %.3g s. Peaks may be missed. Try a smaller step.", edge, dt);
    return true;
}

bool netlist_external_mos_caps(Circuit *c) {
    bool found = false;
    for (int i = 0; i < c->num_components; ++i) {
        Component *p = c->components[i];
        if ((p->type == COMP_NMOS || p->type == COMP_PMOS) && !p->props.mosfet.ideal) {
            p->props.mosfet.external_gate_caps = true;
            found = true;
        }
    }
    return found;
}

bool netlist_scope(Circuit *c, const char *spec, NetlistPreview *preview) {
    char line[1024];
    if (!spec || strpbrk(spec, "\r\n") || strlen(spec) >= sizeof line - 7) return false;
    snprintf(line, sizeof line, ".scope %s", spec);
    preview->steps = 16000;
    preview->span = nl_preview(c, line, &preview->steps);
    return preview->span > 0;
}

int netlist_build_preview(Circuit *circuit, const char *path, char *err, size_t err_size,
                          NetlistPreview *preview, bool ac_preview) {
    if (preview) { preview->span = 0; preview->steps = 16000; }
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f) { if (err && err_size) snprintf(err, err_size, "cannot open %s", path ? path : "(null)"); return -1; }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0 || len > 1024 * 1024) {
        fclose(f);
        if (err && err_size) snprintf(err, err_size, "%s is empty or too large", path);
        return -1;
    }
    char *buf = (char *)malloc((size_t)len + 1);
    if (!buf) { fclose(f); if (err && err_size) snprintf(err, err_size, "out of memory"); return -1; }
    size_t got = fread(buf, 1, (size_t)len, f);
    fclose(f);
    buf[got] = 0;
    char folder[1024] = ".";
    const char *cut = path;
    for (const char *s = path; *s; s++) if (*s == '/' || *s == '\\') cut = s;
    if (cut > path && (size_t)(cut - path) < sizeof folder) snprintf(folder, sizeof folder, "%.*s", (int)(cut - path), path);
    SpiceDeck deck;
    bool empty = circuit->num_components == 0;
    char *plain = spice_deck_read(buf, folder, &deck);
    if (plain && empty) g_environment.temperature = deck.celsius;       /* a whole circuit brings its temperature */
    free(plain);
    spice_deck_done(&deck);
    int n = nl_build(circuit, buf, err, err_size, ac_preview, folder, &deck);
    if (preview && n > 0) {
        preview->span = nl_preview(circuit, buf, &preview->steps);
        if (!(preview->span > 0) && deck.span > 0) {
            /* A .tran and what the file prints say the same as a .scope line. */
            char scope[sizeof deck.look_at + 40], *name = strtok(deck.look_at, " ");
            size_t used = (size_t)snprintf(scope, sizeof scope, ".scope %.17g", deck.span);
            for (; name; name = strtok(NULL, " "))
                for (int k = 0; k < circuit->num_nodes; k++) if (!_stricmp(circuit->nodes[k].name, name)) {
                    used += (size_t)snprintf(scope + used, sizeof scope - used, " %s", name);
                    break;
                }
            preview->span = nl_preview(circuit, scope, &preview->steps);
            if (!(preview->span > 0)) preview->span = deck.span;
        }
    }
    free(buf);
    return n;
}
