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
#include "study.h"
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
    /* Optional alphabetic unit suffix (V, A, Ohm, Hz, F, H, s), never arithmetic like 1k+1k. */
    while (isalpha((unsigned char)*end)) end++;
    while (*end == ' ') end++;
    if (*end != '\0') return false;
    if (!isfinite(v)) return false;     /* strtod reads inf and nan, and no part has such a value */
    *out = v;
    return true;
}

static bool nl_is_ground(const char *net) {
    return net && (!strcmp(net, "0") || !_stricmp(net, "gnd") || !_stricmp(net, "gnd!") || !_stricmp(net, "ground"));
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

typedef struct {
    char **full;
    char (*short_name)[NET_NAME_MAX];
    int count, cap, next_id;
} NlNetTable;

static void nl_net_free(NlNetTable *t) {
    if (!t) return;
    for (int i = 0; i < t->count; i++) free(t->full[i]);
    free(t->full);
    free(t->short_name);
    t->full = NULL;
    t->short_name = NULL;
    t->count = t->cap = 0;
}

static bool nl_circuit_has_net(const Circuit *c, const char *name) {
    for (int i = 0; c && i < c->num_nodes; i++)
        if (c->nodes[i].name[0] && !_stricmp(c->nodes[i].name, name)) return true;
    return false;
}

static const char *nl_net_fit(Circuit *c, NlNetTable *t, const char *net) {
    if (nl_is_ground(net)) return "0";
    if (!t || strlen(net) < NET_NAME_MAX) return net;
    for (int i = 0; i < t->count; i++)
        if (!_stricmp(t->full[i], net)) return t->short_name[i];
    if (t->count >= t->cap) {
        int ncap = t->cap ? t->cap * 2 : 16;
        char **nf = realloc(t->full, (size_t)ncap * sizeof *nf);
        if (!nf) return net;
        t->full = nf;
        char (*ns)[NET_NAME_MAX] = realloc(t->short_name, (size_t)ncap * sizeof *ns);
        if (!ns) return net;
        t->short_name = ns;
        t->cap = ncap;
    }
    size_t len = strlen(net) + 1;
    char *copy = malloc(len);
    if (!copy) return net;
    memcpy(copy, net, len);
    char cand[NET_NAME_MAX];
    do {
        snprintf(cand, sizeof cand, "~%d", ++t->next_id);
    } while (nl_circuit_has_net(c, cand));
    t->full[t->count] = copy;
    snprintf(t->short_name[t->count], NET_NAME_MAX, "%s", cand);
    return t->short_name[t->count++];
}

/* Give one of a part's terminals a net name, and remember whether the net is the reference. */
static void nl_set_net(Circuit *c, Component *p, int term, NlNetTable *nets, const char *net) {
    if (!c || !p || term < 0 || term >= p->num_terminals) return;
    Node *n = circuit_get_node(c, p->node_ids[term]);
    if (!n) return;
    snprintf(n->name, NET_NAME_MAX, "%s", nl_net_fit(c, nets, net));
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
    for (int j = 0; j < c->num_components; j++)
        if (component_formula_reads(c->components[j], n->name)) return false;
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

/* What a setting can be: above zero, zero or above, anything, or a temperature in celsius */
typedef enum { NL_ABOVE, NL_ZERO, NL_SIGNED, NL_CELSIUS } NlRule;

static bool nl_within(const char *name, double v, double low, double high, char *why, size_t size) {
    if (v >= low && v <= high) return true;
    snprintf(why, size, "%s goes from %g to %g", name, low, high);
    return false;
}
/* The value after the setting `name`, which is word k. False, with the reason in `why`, if there is none, if the
   setting was there before, and if it cannot be that. */
static bool nl_read(char **tok, int nt, int k, const char *name, bool twice, NlRule rule, double *v, char *why, size_t size) {
    if (twice) snprintf(why, size, "%s is there twice", name);
    else if (k + 1 >= nt || !nl_value(tok[k + 1], v)) snprintf(why, size, "%s has no value", name);
    else if (rule == NL_ABOVE && !(*v > 0)) snprintf(why, size, "%s has to be above 0", name);
    else if (rule == NL_ZERO && *v < 0) snprintf(why, size, "%s cannot be negative", name);
    else return rule != NL_CELSIUS || nl_within(name, *v, -100, 500, why, size);
    return false;
}

/* The settings from word `first` on, a name and a value each. False, with the reason in `why`, for a line that has
   anything else. */
typedef struct { const char *name; double *value; NlRule rule; bool seen; } NlField;
static bool nl_fields(char **tok, int nt, int first, NlField *field, int fields, char *why, size_t size) {
    for (int k = first; k < nt; k += 2) {
        int j = 0;
        double v;
        while (j < fields && _stricmp(tok[k], field[j].name)) j++;
        if (j == fields) {
            size_t n = (size_t)snprintf(why, size, "it has no setting %.20s", tok[k]);
            for (j = 0; j < fields && n < size; j++)
                n += (size_t)snprintf(why + n, size - n, "%s%s", j ? ", " : ", only ", field[j].name);
            return false;
        }
        if (!nl_read(tok, nt, k, field[j].name, field[j].seen, field[j].rule, &v, why, size)) return false;
        *field[j].value = v;
        field[j].seen = true;
    }
    return true;
}

/* The parts whose settings are the rows of component_settings, written with every pin: X1 b2 e b1 UJT,
   X1 plus minus out bias OTA and X1 in fb out lock PLL. */
static const struct { const char *name; ComponentType type; } NL_SETTINGS[] = {
    {"UJT", COMP_UJT}, {"OTA", COMP_OTA}, {"PLL", COMP_PLL},
};
static ComponentType nl_settings_named(const char *name) {
    for (int k = 0; k < (int)(sizeof NL_SETTINGS / sizeof *NL_SETTINGS); k++)
        if (!_stricmp(name, NL_SETTINGS[k].name)) return NL_SETTINGS[k].type;
    return COMP_NONE;
}
/* False, with the reason in `why`, for a name the part does not have and a value it cannot have. The names begin at `from`. */
static bool nl_settings(Component *p, char **tok, int nt, int from, char *why, size_t size) {
    const PartSetting *s = NULL;
    double value[PART_SETTINGS] = {0};
    bool given[PART_SETTINGS] = {false}, moved = true;
    int count = component_settings(p->type, &s), left = 0;
    for (int k = from; k < nt; k += 2) {
        int j = 0;
        while (j < count && _stricmp(tok[k], s[j].word)) j++;
        if (j == count) { snprintf(why, size, "it has no setting %.20s", tok[k]); return false; }
        if (!nl_read(tok, nt, k, s[j].word, given[j], NL_SIGNED, &value[j], why, size) ||
            !nl_within(s[j].word, value[j], s[j].low, s[j].high, why, size)) return false;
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

/* X1 p1 p2 s1 s2 TRANSFORMER 0.1 is turns and nothing else. LP, the inductance of the primary, makes it a real one, with as
   much of LLK, RP, RS, RCORE and ISAT as is written and none of the rest. MU is 10 if ISAT has none beside it, as for a
   winding on its own. X1 p1 p2 s1 s2 ZD2024-AE is that part, and what is written after it is changed. */
static bool nl_transformer(Component *p, char **tok, int nt, char *why, size_t size) {
    if (component_apply_part(p, tok[p->num_terminals + 1])) return nl_settings(p, tok, nt, p->num_terminals + 2, why, size);
    const int from = p->num_terminals + 3;
    p->props.transformer.ideal = nt <= from;
    if (p->props.transformer.ideal) return true;
    p->props.transformer.l_primary = p->props.transformer.l_leak = p->props.transformer.r_primary = 0;
    p->props.transformer.r_secondary = p->props.transformer.r_core = p->props.transformer.i_sat = 0;
    p->props.transformer.core_mu = 10;
    if (!nl_settings(p, tok, nt, from, why, size)) return false;
    bool mu = false;
    for (int k = from; k < nt; k += 2) mu |= !_stricmp(tok[k], "MU");
    if (!(p->props.transformer.l_primary > 0)) snprintf(why, size, "it needs LP, the inductance of its primary");
    else if (mu && !(p->props.transformer.i_sat > 0)) snprintf(why, size, "MU does nothing without ISAT");
    else return true;
    return false;
}

/* X1 a b ctl ANALOG_SWITCH, then any of VON, VOFF, RON, ROFF and ATZERO. Without VOFF it opens at the level
   it closed at. ATZERO=1 has it wait for its current to reach zero before it opens. */
static bool nl_switch(Component *p, char **tok, int nt, char *why, size_t size) {
    double at_zero = 0;
    NlField field[] = {
        {"VON", &p->props.analog_switch.v_on}, {"VOFF", &p->props.analog_switch.v_off},
        {"RON", &p->props.analog_switch.r_on}, {"ROFF", &p->props.analog_switch.r_off},
        {"ATZERO", &at_zero, NL_ZERO},
    };
    if (!nl_fields(tok, nt, 5, field, 5, why, size)) return false;
    p->props.analog_switch.at_zero = at_zero != 0;
    if (!field[1].seen) p->props.analog_switch.v_off = p->props.analog_switch.v_on;
    if (p->props.analog_switch.v_off <= p->props.analog_switch.v_on) return true;
    snprintf(why, size, "VOFF cannot be above VON");
    return false;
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

/* X1 in out NOT_GATE, SCHMITT_INVERTER or SCHMITT_BUF, then TPD. Without it the gate answers at once. */
static bool nl_gate(Component *p, char **tok, int nt, char *why, size_t size) {
    NlField field[] = {{"TPD", &p->props.logic_gate.prop_delay}};
    if (!nl_fields(tok, nt, 4, field, 1, why, size)) return false;
    p->props.logic_gate.ideal = !field[0].seen;
    return true;
}

/* Optional named settings for palette X-line parts besides logic, op-amps, switches and thyristors. */
static bool nl_extra_x(Component *p, char **tok, int nt, char *why, size_t size) {
    int first = p->num_terminals + 2;
    switch (p->type) {
        case COMP_POTENTIOMETER: {
            NlField field[] = {{"R", &p->props.potentiometer.resistance},
                               {"POS", &p->props.potentiometer.wiper_pos, NL_ZERO}};
            return nl_fields(tok, nt, first, field, 2, why, size) &&
                   nl_within("POS", p->props.potentiometer.wiper_pos, 0, 1, why, size);
        }
        case COMP_THERMISTOR: {
            double ptc = 0;
            NlField field[] = {{"R25", &p->props.thermistor.r_25}, {"BETA", &p->props.thermistor.beta},
                               {"PTC", &ptc, NL_ZERO}};
            if (!nl_fields(tok, nt, first, field, 3, why, size)) return false;
            if (ptc != 0 && ptc != 1) { snprintf(why, size, "PTC has to be 0 or 1"); return false; }
            p->props.thermistor.type = ptc != 0 ? 1 : 0;
            return true;
        }
        case COMP_PHOTORESISTOR: {
            NlField field[] = {{"RDARK", &p->props.photoresistor.r_dark},
                               {"RLIGHT", &p->props.photoresistor.r_light},
                               {"GAMMA", &p->props.photoresistor.gamma}};
            return nl_fields(tok, nt, first, field, 3, why, size);
        }
        case COMP_LAMP: {
            double rcold = 0, ideal = 0;
            NlField field[] = {{"W", &p->props.lamp.power_rating}, {"V", &p->props.lamp.voltage_rating},
                               {"RCOLD", &rcold}, {"IDEAL", &ideal, NL_ZERO}};
            if (!nl_fields(tok, nt, first, field, 4, why, size)) return false;
            if (ideal != 0 && ideal != 1) { snprintf(why, size, "IDEAL has to be 0 or 1"); return false; }
            if (ideal != 0 && field[2].seen) { snprintf(why, size, "RCOLD cannot follow IDEAL=1"); return false; }
            p->props.lamp.ideal = ideal != 0;
            if (field[2].seen && !component_lamp_cold(p, rcold)) {
                snprintf(why, size, "RCOLD is outside a tungsten filament's range");
                return false;
            }
            return true;
        }
        case COMP_FUSE: {
            NlField field[] = {{"RATING", &p->props.fuse.rating}, {"R", &p->props.fuse.resistance},
                               {"I2T", &p->props.fuse.i2t}};
            if (!nl_fields(tok, nt, first, field, 3, why, size)) return false;
            p->props.fuse.ideal = !field[2].seen;
            return true;
        }
        case COMP_RELAY: {
            NlField field[] = {{"RCOIL", &p->props.relay.r_coil}, {"LCOIL", &p->props.relay.l_coil, NL_ZERO},
                               {"IPICKUP", &p->props.relay.i_pickup}, {"IDROPOUT", &p->props.relay.i_dropout, NL_ZERO},
                               {"RON", &p->props.relay.r_contact_on}, {"ROFF", &p->props.relay.r_contact_off}};
            if (!nl_fields(tok, nt, first, field, 6, why, size)) return false;
            if (p->props.relay.i_dropout > p->props.relay.i_pickup) {
                snprintf(why, size, "IDROPOUT cannot be above IPICKUP");
                return false;
            }
            if (field[1].seen && p->props.relay.l_coil == 0) p->props.relay.ideal = true;
            return true;
        }
        case COMP_NOISE_SOURCE: {
            NlField field[] = {{"AMP", &p->props.noise_source.amplitude, NL_ZERO},
                               {"BW", &p->props.noise_source.bandwidth},
                               {"SEED", &p->props.noise_source.seed, NL_SIGNED}};
            return nl_fields(tok, nt, first, field, 3, why, size);
        }
        case COMP_BATTERY: {
            double v = 0, r = p->props.battery.internal_r, slow = p->props.battery.sag_share, tau = p->props.battery.sag_time;
            NlField field[] = {{"V", &v}, {"R", &r, NL_ZERO}, {"SLOW", &slow, NL_ZERO}, {"TAU", &tau}};
            if (!nl_fields(tok, nt, first, field, 4, why, size) || !nl_within("SLOW", slow, 0, 1, why, size)) return false;
            p->props.battery.sag_share = slow;
            p->props.battery.sag_time = tau > 0 ? tau : 30;
            if (field[0].seen) {
                double old_nom = p->props.battery.nominal_voltage;
                component_battery_set_open_circuit(p, v);
                if (old_nom > 0) p->props.battery.v_cutoff *= p->props.battery.nominal_voltage / old_nom;
            }
            if (field[1].seen) {
                p->props.battery.internal_r = r;
                p->props.battery.ideal = r == 0;
            }
            return true;
        }
        default: return true;
    }
}

/* The digital parts that are written with every pin in order, as X1 d clk q qn D_FLIPFLOP. VDD sets
   their high output, and their threshold to half of it. */
static const struct { const char *name; ComponentType type; } NL_LOGIC[] = {
    {"D_FLIPFLOP", COMP_D_FLIPFLOP}, {"JK_FLIPFLOP", COMP_JK_FLIPFLOP}, {"T_FLIPFLOP", COMP_T_FLIPFLOP},
    {"COUNTER", COMP_COUNTER}, {"MUX", COMP_MUX_2TO1}, {"DEMUX", COMP_DEMUX_1TO2},
    {"HALF_ADDER", COMP_HALF_ADDER}, {"FULL_ADDER", COMP_FULL_ADDER}, {"BCD_DECODER", COMP_BCD_DECODER},
    {"TRISTATE", COMP_TRISTATE_BUF}, {"ADC", COMP_ADC}, {"DAC", COMP_DAC}, {"ONE_SHOT", COMP_MONOSTABLE},
};
static ComponentType nl_logic_named(const char *name) {
    for (int k = 0; k < (int)(sizeof NL_LOGIC / sizeof *NL_LOGIC); k++)
        if (!_stricmp(name, NL_LOGIC[k].name)) return NL_LOGIC[k].type;
    return COMP_NONE;
}
static bool nl_logic(Component *p, char **tok, int nt, char *why, size_t size) {
    double vdd = 5, own = 0, hex = 0;
    bool counter = p->type == COMP_COUNTER, shot = p->type == COMP_MONOSTABLE, segments = p->type == COMP_BCD_DECODER;
    NlField field[] = {{"VDD", &vdd}, {shot ? "WIDTH" : segments ? "HIGH" : "MOD", &own, segments ? NL_ZERO : NL_ABOVE}, {"HEX", &hex, NL_ZERO}};
    if (!nl_fields(tok, nt, p->num_terminals + 2, field, segments ? 3 : counter || shot ? 2 : 1, why, size)) return false;
    if (segments) {
        if ((own != 0 && own != 1) || (hex != 0 && hex != 1)) { snprintf(why, size, "HIGH and HEX have to be 0 or 1"); return false; }
        p->props.bcd_decoder.active_low = own == 0;
        p->props.bcd_decoder.bcd = hex == 0;
    }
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
        else { snprintf(why, size, "it has no setting VDD"); return false; }
    }
    if (field[1].seen && shot) p->props.timer_555.c *= own / logic_pulse_width(p);
    if (field[1].seen && counter) {
        if (own != floor(own)) { snprintf(why, size, "MOD has to be a whole number"); return false; }
        if (!nl_within("MOD", own, 1, 16, why, size)) return false;
        p->props.counter.modulus = (int)own;
    }
    return true;
}

/* X1 a g k SCR or X1 mt2 g mt1 TRIAC, then any of VGT, IGT, IH and VF. X1 a b DIAC takes VBO
   and VF. The part is ideal once it conducts unless VF gives it a drop. */
static bool nl_thyristor(Component *p, char **tok, int nt, char *why, size_t size) {
    bool scr = p->type == COMP_SCR, diac = p->type == COMP_DIAC;
    NlField field[] = {
        {"VF", diac ? &p->props.diac.vf : scr ? &p->props.scr.vf : &p->props.triac.vf},
        {diac ? "VBO" : "VGT", diac ? &p->props.diac.vbo : scr ? &p->props.scr.vgt : &p->props.triac.vgt},
        {"IGT", scr ? &p->props.scr.igt : &p->props.triac.igt},
        {"IH", scr ? &p->props.scr.ih : &p->props.triac.ih},
    };
    if (!nl_fields(tok, nt, p->num_terminals + 2, field, diac ? 2 : 4, why, size)) return false;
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
    {"BVEBO", BJT(bv_ebo)}, {"BVCBO", BJT(bv_cbo)}, {"IBCBO", BJT(ib_cbo)}, {"AVN", BJT(av_n)},
    {"KF", BJT(kf)}, {"AF", BJT(af)},
    {"PMAX", BJT(power_rating), NL_DOUBLE},
};
#undef BJT
enum { NL_GUMMELS = sizeof NL_GUMMEL / sizeof *NL_GUMMEL };
static int nl_gummel_named(const char *name, bool pair) {
    int k = 0;
    while (k < NL_GUMMELS && (_stricmp(name, NL_GUMMEL[k].name) || NL_GUMMEL[k].kind == (pair ? NL_SINGLE : NL_DOUBLE))) k++;
    return k;
}

/* A transistor whose settings stand in the line, as in Q1 c b e GP_NPN IS 1f BF 200 ..., or a pair, which keeps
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
        bool warmth = !strcmp(name, "TNOM"), any = !strcmp(name, "XTB") || !strcmp(name, "XTI");
        if (!nl_read(tok, nt, k, name, seen[j], warmth ? NL_CELSIUS : any ? NL_SIGNED : NL_ZERO, &v, why, size)) return false;
        /* In the part, 0 stands for one of these that nobody set. */
        if (v == 0 && (!strcmp(name, "XTI") || !strcmp(name, "EG") || !strcmp(name, "MJE") || !strcmp(name, "MJC"))) v = 1e-9;
        *(double *)((char *)&p->props + NL_GUMMEL[j].at) = warmth ? v + 273.15 : v;
        seen[j] = true;
    }
    if (p->props.bjt.is > 0 && p->props.bjt.bf > 0 && p->props.bjt.nf > 0 && p->props.bjt.br > 0 && p->props.bjt.nr > 0 &&
        p->props.bjt.mje < 1 && p->props.bjt.mjc < 1 && p->props.bjt.tnom > 0 && (pair < 0 || p->props.bjt.power_rating != 0))
        return true;
    snprintf(why, size, "no transistor has such values");
    return false;
}

/* J1 d g s NJF, or PJF, then IDSS, VP and LAMBDA. */
static bool nl_jfet(Component *p, char **tok, int nt, char *why, size_t size) {
    double bare = 0;
    NlField field[] = {
        {"IDSS", &p->props.jfet.idss, NL_ABOVE}, {"VP", &p->props.jfet.vp, NL_SIGNED}, {"LAMBDA", &p->props.jfet.lambda, NL_ZERO},
        {"BETA", &p->props.jfet.gain, NL_ZERO}, {"VTO", &p->props.jfet.turn_on, NL_SIGNED}, {"BARE", &bare, NL_ZERO},
        {"KF", &p->props.jfet.kf, NL_ZERO}, {"AF", &p->props.jfet.af, NL_ZERO}};
    if (!nl_fields(tok, nt, 5, field, sizeof field / sizeof *field, why, size)) return false;
    p->props.jfet.bare = bare > 0;
    if (p->type == COMP_PJFET) p->props.jfet.vp = fabs(p->props.jfet.vp);
    if (p->props.jfet.gain > 0 && p->props.jfet.turn_on < 0) {      /* on at rest, the ordinary kind */
        double vto = p->props.jfet.turn_on;
        p->props.jfet.idss = p->props.jfet.gain * vto * vto;
        p->props.jfet.vp = p->type == COMP_PJFET ? -vto : vto;
        p->props.jfet.gain = p->props.jfet.turn_on = 0;
    }
    if (p->props.jfet.idss > 0 && p->props.jfet.vp != 0) return true;
    snprintf(why, size, "no JFET has such values");
    return false;
}

/* What can follow a diode, by the names of a model card */
#define DIODE(of) offsetof(ComponentProps, diode.of)
static const struct { const char *name; size_t at; NlRule rule; } NL_DIODE[] = {
    {"IS", DIODE(is), NL_ZERO}, {"N", DIODE(n)}, {"CJO", DIODE(cjo), NL_ZERO}, {"VJ", DIODE(vj)}, {"M", DIODE(grading), NL_ZERO},
    {"TT", DIODE(tt), NL_ZERO}, {"BV", DIODE(vbr)}, {"IBV", DIODE(ibr)}, {"NBV", DIODE(nbr)}, {"IBVL", DIODE(ibl)},
    {"NBVL", DIODE(nbl)}, {"TBV1", DIODE(tbv1), NL_SIGNED}, {"TBV2", DIODE(tbv2), NL_SIGNED}, {"IKF", DIODE(ikf)},
    {"ISR", DIODE(isr)}, {"NR", DIODE(nr)}, {"EG", DIODE(eg), NL_ZERO}, {"XTI", DIODE(xti), NL_SIGNED},
    {"TNOM", DIODE(tnom), NL_CELSIUS}, {"T_ABS", DIODE(t_abs), NL_CELSIUS}, {"KF", DIODE(kf), NL_ZERO}, {"AF", DIODE(af), NL_ZERO},
};
#undef DIODE
enum { NL_DIODES = sizeof NL_DIODE / sizeof *NL_DIODE };

static bool nl_diode(Component *p, char **tok, int nt, char *why, size_t size) {
    bool seen[NL_DIODES] = {false}, shape = false, heat = false, eg = false, xti = false;
    double celsius = NAN, held = NAN;
    if (nt < 5) return true;
    for (int k = 4; k < nt; k += 2) {
        int j = 0;
        double v;
        while (j < NL_DIODES && _stricmp(tok[k], NL_DIODE[j].name)) j++;
        if (j == NL_DIODES) { snprintf(why, size, "it has no setting %.20s", tok[k]); return false; }
        const char *name = NL_DIODE[j].name;
        if (!nl_read(tok, nt, k, name, seen[j], NL_DIODE[j].rule, &v, why, size)) return false;
        if (!strcmp(name, "M") && v >= 1) { snprintf(why, size, "M has to be below 1"); return false; }
        if (!shape && p->props.diode.vj == 0 && (!strcmp(name, "CJO") || !strcmp(name, "VJ") || !strcmp(name, "M"))) {
            p->props.diode.vj = 1;
            p->props.diode.grading = .5;
            shape = true;
        }
        if (!strcmp(name, "TNOM")) celsius = v;
        else if (!strcmp(name, "T_ABS")) held = v;
        else *(double *)((char *)&p->props + NL_DIODE[j].at) = v;
        eg = eg || !strcmp(name, "EG");
        xti = xti || !strcmp(name, "XTI");
        heat = heat || !strcmp(name, "TNOM") || !strcmp(name, "T_ABS");
        seen[j] = true;
    }
    /* Any of the settings only a model card has makes it one, taken at 27 C unless it says. */
    if (heat || eg || xti || p->props.diode.vbr > 0 || p->props.diode.ikf > 0 || p->props.diode.isr > 0 ||
        p->props.diode.eg > 0 || p->props.diode.xti > 0) {
        p->props.diode.tnom = (isnan(celsius) ? 27 : celsius) + 273.15;
        if (!eg && !(p->props.diode.eg > 0)) p->props.diode.eg = 1.11;
        if (!xti && !(p->props.diode.xti > 0)) p->props.diode.xti = 3;
        if (!(p->props.diode.vj > 0)) p->props.diode.vj = 1;
        if (p->props.diode.vbr > 0 && !(p->props.diode.ibr > 0)) p->props.diode.ibr = 1e-10;
        if (!isnan(held)) p->props.diode.t_abs = held + 273.15;
    }
    return true;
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

/* ---- the names that need no card and no subcircuit ------------------------------------------ */

/* The parts of D, Q, J and M lines besides the pairs above and the named ones in the library of parts */
static const struct { char kind; const char *name; ComponentType type; } NL_OWN[] = {
    {'D', "DIODE", COMP_DIODE}, {'D', "D1N4148", COMP_DIODE}, {'D', "ZENER", COMP_ZENER}, {'D', "SCHOTTKY", COMP_SCHOTTKY},
    {'D', "MBR1060", COMP_SCHOTTKY}, {'D', "VARACTOR", COMP_VARACTOR}, {'D', "LED", COMP_LED},
    {'D', "PHOTODIODE", COMP_PHOTODIODE}, {'D', "TUNNEL_DIODE", COMP_TUNNEL_DIODE},
    {'Q', "NPN", COMP_NPN_BJT}, {'Q', "PNP", COMP_PNP_BJT}, {'Q', "EM_NPN", COMP_NPN_BJT}, {'Q', "EM_PNP", COMP_PNP_BJT},
    {'Q', "EM_2N3904", COMP_NPN_BJT}, {'Q', "EM_2N3906", COMP_PNP_BJT}, {'Q', "Q2N2222", COMP_NPN_BJT},
    {'Q', "GP_NPN", COMP_NPN_BJT}, {'Q', "GP_PNP", COMP_PNP_BJT},
    {'J', "NJF", COMP_NJFET}, {'J', "PJF", COMP_PJFET},
    {'M', "NMOS", COMP_NMOS}, {'M', "PMOS", COMP_PMOS}, {'M', "BSIM3N", COMP_MOS_BSIM3}, {'M', "BSIM3P", COMP_MOS_BSIM3},
    {'M', "GATEN", COMP_MOS_BSIM3}, {'M', "GATEP", COMP_MOS_BSIM3},
    {'M', "NMOS_10M", COMP_NMOS}, {'M', "PMOS_20M", COMP_PMOS}, {'M', "POWER_NMOS", COMP_NMOS}, {'M', "POWER_PMOS", COMP_PMOS},
};
static ComponentType nl_named(char kind, const char *name) {
    int pair = kind == 'Q' ? nl_pair_named(name) : -1;
    if (pair >= 0) return NL_PAIR[pair].type;
    for (size_t k = 0; k < sizeof NL_OWN / sizeof *NL_OWN; k++)
        if (NL_OWN[k].kind == kind && !_stricmp(name, NL_OWN[k].name)) return NL_OWN[k].type;
    for (int k = 0; k < component_part_count(); k++) {
        const PartModel *m = component_part_at(k);
        ComponentType t = m->type;
        bool fits = kind == 'D' ? t == COMP_DIODE || t == COMP_ZENER || t == COMP_SCHOTTKY || t == COMP_VARACTOR :
                    kind == 'Q' ? t == COMP_NPN_BJT || t == COMP_PNP_BJT :
                    kind == 'M' ? t == COMP_NMOS || t == COMP_PMOS : kind == 'X' && (t == COMP_OPAMP || component_is_transformer(t));
        if (fits && !_stricmp(m->part, name)) return t;
    }
    return COMP_NONE;
}

/* The parts of an X line besides the digital ones, those of NL_SETTINGS and the named op-amps: the nets before the
   name and the bare numbers after it. A subcircuit call is only worth as much as the model standing behind the name,
   so the name has to be known and the number of nets has to match.

   An op-amp has three nets, (+in, -in, out), which is the order the course writes them in. Its rails come from the
   part, +/-15 V, because the netlist does not say. A bare VCVS of gain 100k in its place has no rails, so a stage
   whose feedback is broken reports -165 kV instead of sitting on a rail. */
/* After the name: nothing, settings by name, no number at all, too, or the numbers and then settings by name */
enum { NL_NOTHING, NL_NAMES, NL_OR_NONE, NL_THEN_NAMES };
static const struct { const char *name; ComponentType type; int nets, bare, takes; } NL_BLOCK[] = {
    {"OPAMP", COMP_OPAMP, 3}, {"OPAMP_5V", COMP_OPAMP, 3}, {"REAL_OPAMP", COMP_OPAMP, 3, 0, NL_NAMES},
    {"SCR", COMP_SCR, 3, 0, NL_NAMES}, {"TRIAC", COMP_TRIAC, 3, 0, NL_NAMES}, {"DIAC", COMP_DIAC, 2, 0, NL_NAMES},
    {"NOT_GATE", COMP_NOT_GATE, 2, 0, NL_NAMES}, {"SCHMITT_INVERTER", COMP_SCHMITT_INV, 2, 0, NL_NAMES},
    {"SCHMITT_BUF", COMP_SCHMITT_BUF, 2, 0, NL_NAMES},
    {"XOR_GATE", COMP_XOR_GATE, 3, 1, NL_OR_NONE}, {"SR_LATCH", COMP_SR_LATCH, 3},
    {"SHIFT_REGISTER", COMP_SHIFT8, 6}, {"SHIFT2", COMP_SHIFT_REG, 4, 1},
    {"TRANSFORMER", COMP_TRANSFORMER, 4, 1, NL_THEN_NAMES}, {"TRANSFORMER_CT", COMP_TRANSFORMER_CT, 5, 1, NL_THEN_NAMES},
    {"VCO", COMP_VCO, 3, 2},
    /* Optional series Rs, Ls, Cs and parallel holder Cp. The two-pin shorthand is the crystal of the parts panel. */
    {"CRYSTAL", COMP_CRYSTAL, 2, 4, NL_OR_NONE},
    {"TIMER_555", COMP_555_TIMER, 5}, {"LDO_REGULATOR", COMP_7805, 3},
    {"LM7805", COMP_7805, 3}, {"7805", COMP_7805, 3}, {"LM317", COMP_LM317, 3}, {"TL431", COMP_TL431, 3},
    {"OPTOCOUPLER", COMP_OPTOCOUPLER, 4},
    {"POTENTIOMETER", COMP_POTENTIOMETER, 3, 0, NL_NAMES}, {"THERMISTOR", COMP_THERMISTOR, 2, 0, NL_NAMES},
    {"PHOTORESISTOR", COMP_PHOTORESISTOR, 2, 0, NL_NAMES}, {"LAMP", COMP_LAMP, 2, 0, NL_NAMES},
    {"FUSE", COMP_FUSE, 2, 0, NL_NAMES}, {"RELAY", COMP_RELAY, 4, 0, NL_NAMES},
    {"NOISE_SOURCE", COMP_NOISE_SOURCE, 2, 0, NL_NAMES}, {"BATTERY", COMP_BATTERY, 2, 0, NL_NAMES},
    {"ANALOG_SWITCH", COMP_ANALOG_SWITCH, 3, 0, NL_NAMES}, {"NPN_SWITCH", COMP_ANALOG_SWITCH, 3},
    {"LOGIC_POWER_SWITCH", COMP_ANALOG_SWITCH, 3}, {"PUMP_SWITCH", COMP_ANALOG_SWITCH, 3},
    /* An active-high open drain sinks to ground, its third net. A power switch is written (a, b, ctl+, ctl-). Our
       control is single-ended, so its fourth net has to be ground, too. */
    {"OPEN_DRAIN_DRIVER", COMP_ANALOG_SWITCH, 3}, {"IDEAL_SWITCH", COMP_ANALOG_SWITCH, 4},
    {"PWM_DRIVEN_SWITCH", COMP_ANALOG_SWITCH, 4},
    /* The driven changeover. Written (A, B, common, control), where A is the contact a high control selects: the
       course's DAC bit switches put vref there and ground on B. Stored (C, NC, NO, CTL), so the order is remapped. */
    {"SPDT_SWITCH", COMP_SPDT_DRIVEN, 4},
};
static int nl_block_named(const char *name) {
    for (int k = 0; k < (int)(sizeof NL_BLOCK / sizeof *NL_BLOCK); k++) if (!_stricmp(name, NL_BLOCK[k].name)) return k;
    return -1;
}
/* The nets before the name of a part on an X line, 0 if none of this program is called that */
static int nl_nets_of(const char *name) {
    int k = nl_block_named(name);
    if (k >= 0) return NL_BLOCK[k].nets;
    ComponentType type = nl_logic_named(name);
    if (type == COMP_NONE) type = nl_settings_named(name);
    if (type != COMP_NONE) return component_get_info(type)->num_terminals;
    for (size_t j = 0; j < sizeof net_models / sizeof *net_models; j++) if (!_stricmp(name, net_models[j].model)) return net_models[j].pins;
    type = nl_named('X', name);
    return type == COMP_NONE ? 0 : type == COMP_OPAMP ? 3 : component_get_info(type)->num_terminals;
}

bool netlist_own_name(char kind, const char *name) {
    return kind == 'X' ? nl_nets_of(name) > 0 : nl_named(kind, name) != COMP_NONE;
}

int netlist_part_at(const char *const *w, int n) {
    char kind = n > 0 ? (char)toupper((unsigned char)w[0][0]) : 0;
    int end = 1;
    while (end < n && strcmp(w[end], "=")) end++;
    if (end < n) end--;                                 /* what stands before an = is a setting */
    if (kind == 'X') {
        /* From the right, since a net can have the name of a part */
        for (int k = end - 1; k > 1; k--) {
            const SubCircuitDef *own = block_called(w[k]);
            if ((own && own->num_pins == k - 1) || nl_nets_of(w[k]) == k - 1) return k;
        }
        return 0;
    }
    if (kind == 'M' && end > 5 && nl_mos4(w[5])) return 5;
    /* A transistor can have the net of its substrate or body before its name. */
    int first = kind == 'D' ? 3 : 4, last = kind == 'Q' || kind == 'M' ? 5 : first;
    for (int k = first; k <= last && k < end && strchr("DQJM", kind); k++) if (netlist_own_name(kind, w[k])) return k;
    return 0;
}

/* ---- op-amps ---- */

/* What an op-amp takes by name, and how far each can go on REAL_OPAMP and on the LM741. {0, 0} is one it does not
   have. These are bounds of the model and not production tolerances. Every op-amp has the recovery times. */
enum { AMP_GAIN, AMP_GBW, AMP_SR, AMP_ISLEW, AMP_CCOMP, AMP_VOS, AMP_TCVOS, AMP_IBIAS, AMP_CMRR, AMP_RIN, AMP_ROUT, AMP_ISOURCE,
       AMP_ISINK, AMP_TCISC, AMP_IQ, AMP_VCC, AMP_VEE, AMP_VS, AMP_TNOM, AMP_RTH, AMP_CTH, AMP_TREC, AMP_TRECHI, AMP_TRECLO,
       AMP_FIELDS };
static const struct { const char *name; double real[2], lm741[2]; } NL_AMP[AMP_FIELDS] = {
    [AMP_GAIN] = {"GAIN", {1, 1e12}}, [AMP_GBW] = {"GBW", {1e-3, 1e12}}, [AMP_SR] = {"SR", {1e-9, 1e6}, {1e-9, 1e6}},
    [AMP_ISLEW] = {"ISLEW", {1e-15, 1e3}}, [AMP_CCOMP] = {"CCOMP", {1e-18, 1}},
    [AMP_VOS] = {"VOS", {-1, 1}, {-.02, .02}}, [AMP_TCVOS] = {"TCVOS", {0}, {-200e-6, 200e-6}},
    [AMP_IBIAS] = {"IBIAS", {-1e-3, 1e-3}, {0, 5e-6}}, [AMP_CMRR] = {"CMRR", {1, 300}}, [AMP_RIN] = {"RIN", {1, 1e15}},
    [AMP_ROUT] = {"ROUT", {0, 1e9}}, [AMP_ISOURCE] = {"ISOURCE", {1e-12, 1e6}, {.001, .1}},
    [AMP_ISINK] = {"ISINK", {1e-12, 1e6}, {.001, .1}}, [AMP_TCISC] = {"TCISC", {0}, {-.01, .01}},
    [AMP_IQ] = {"IQ", {0}, {1e-6, .02}}, [AMP_VCC] = {"VCC", {-1000, 1000}}, [AMP_VEE] = {"VEE", {-1000, 1000}},
    [AMP_VS] = {"VS", {0}, {10, 22}}, [AMP_TNOM] = {"TNOM", {0}, {20, 30}}, [AMP_RTH] = {"RTH", {0}, {.01, 1e4}},
    [AMP_CTH] = {"CTH", {0}, {1e-9, 1e3}}, [AMP_TREC] = {"TREC", {0, 1e6}, {0, 1e6}},
    [AMP_TRECHI] = {"TRECHI", {0, 1e6}, {0, 1e6}}, [AMP_TRECLO] = {"TRECLO", {0, 1e6}, {0, 1e6}},
};
static int nl_amp_named(const char *name) {
    int j = 0;
    while (j < AMP_FIELDS && _stricmp(name, NL_AMP[j].name)) j++;
    return j;
}

int netlist_bare(const char *part, const char *next) {
    int k = nl_block_named(part);
    if (k < 0) return 0;
    if (!_stricmp(part, "REAL_OPAMP")) return nl_amp_named(next) < AMP_FIELDS ? 0 : 2;
    return NL_BLOCK[k].bare;
}

/* X1 p m o LM741, or REAL_OPAMP with its bandwidth and slew rate as two bare numbers if they come first, and then
   settings by name into v, NAN for one that is not there. False, with the reason in `why`, if they cannot be. */
static bool nl_amp(char **tok, int nt, double *v, char *why, size_t size) {
    const char *part = tok[4];
    const bool real = !_stricmp(part, "REAL_OPAMP"), lm741 = !_stricmp(part, "LM741");
    const double *supply = lm741 ? NL_AMP[AMP_VS].lm741 : !_stricmp(part, "MCP6001") ? (const double[]){1.8, 5.5} :
                           !_stricmp(part, "LM358") ? (const double[]){3, 30} : NULL;
    int from = 5;
    for (int j = 0; j < AMP_FIELDS; j++) v[j] = NAN;
    if (real && nt > 5 && nl_value(tok[5], &v[AMP_GBW])) {
        if (nt < 7 || !nl_value(tok[6], &v[AMP_SR])) { snprintf(why, size, "a slew rate has to follow its bandwidth"); return false; }
        for (int j = AMP_GBW; j <= AMP_SR; j++)
            if (!nl_within(NL_AMP[j].name, v[j], NL_AMP[j].real[0], NL_AMP[j].real[1], why, size)) return false;
        from = 7;
    }
    for (int k = from; k < nt; k += 2) {
        int j = nl_amp_named(tok[k]);
        double at;
        const double *range = j == AMP_FIELDS ? NULL : j == AMP_VS ? supply : j >= AMP_TREC || real ? NL_AMP[j].real :
                              lm741 ? NL_AMP[j].lm741 : NULL;
        if (!range || range[0] == range[1]) { snprintf(why, size, "it has no setting %.20s", tok[k]); return false; }
        if (!nl_read(tok, nt, k, NL_AMP[j].name, !isnan(v[j]), NL_SIGNED, &at, why, size) ||
            !nl_within(NL_AMP[j].name, at, range[0], range[1], why, size)) return false;
        v[j] = at;
    }
#define HAS(j) (!isnan(v[j]))
    const ComponentProps *as_placed = &component_get_info(COMP_OPAMP)->default_props;
    if (HAS(AMP_ISLEW) != HAS(AMP_CCOMP)) snprintf(why, size, "ISLEW and CCOMP go together");
    else if (HAS(AMP_ISLEW) && HAS(AMP_SR)) snprintf(why, size, "ISLEW and CCOMP set the slew rate, so SR cannot");
    else if (HAS(AMP_TRECHI) != HAS(AMP_TRECLO)) snprintf(why, size, "TRECHI and TRECLO go together");
    else if (HAS(AMP_TRECHI) && HAS(AMP_TREC)) snprintf(why, size, "TREC is for both rails, so TRECHI and TRECLO cannot follow");
    else if (v[AMP_ROUT] == 0 && (HAS(AMP_ISOURCE) || HAS(AMP_ISINK))) snprintf(why, size, "ISOURCE and ISINK need ROUT above 0");
    else if (real && !((HAS(AMP_VCC) ? v[AMP_VCC] : as_placed->opamp.vmax) > (HAS(AMP_VEE) ? v[AMP_VEE] : as_placed->opamp.vmin)))
        snprintf(why, size, "VCC has to be above VEE");
    if (HAS(AMP_ISLEW)) v[AMP_SR] = v[AMP_ISLEW] / v[AMP_CCOMP] * 1e-6;     /* the current that charges a capacitance, V/us */
    return !why[0];
}
/* Puts them into the part, a named one of the library if `part` is not below 0 */
static void nl_amp_set(Component *p, int part, const double *v) {
    if (part < 0) p->props.opamp.ideal = false;
    else component_apply_part_idx(p, part);
    if (HAS(AMP_VS)) {
        p->props.opamp.vmax = v[AMP_VS];
        if (!_stricmp(p->part, "LM741")) p->props.opamp.vmin = -v[AMP_VS];
    }
    if (HAS(AMP_TNOM)) component_lm741_set_nominal(p, v[AMP_TNOM]);
    if (HAS(AMP_TCISC)) component_lm741_set_limit_tc(p, v[AMP_TCISC]);
    const struct { int from; double *to; } plain[] = {
        {AMP_GAIN, &p->props.opamp.gain}, {AMP_GBW, &p->props.opamp.gbw}, {AMP_SR, &p->props.opamp.slew_rate},
        {AMP_VOS, &p->props.opamp.voffset}, {AMP_TCVOS, &p->props.opamp.offset_tc}, {AMP_IBIAS, &p->props.opamp.i_bias},
        {AMP_CMRR, &p->props.opamp.cmrr}, {AMP_RIN, &p->props.opamp.r_in}, {AMP_ROUT, &p->props.opamp.r_out},
        {AMP_IQ, &p->props.opamp.iq}, {AMP_VCC, &p->props.opamp.vmax}, {AMP_VEE, &p->props.opamp.vmin},
        {AMP_RTH, &p->props.opamp.package.r}, {AMP_CTH, &p->props.opamp.package.c},
        {AMP_ISOURCE, &p->props.opamp.i_source}, {AMP_ISINK, &p->props.opamp.i_sink},
    };
    for (size_t k = 0; k < sizeof plain / sizeof *plain; k++) if (HAS(plain[k].from)) *plain[k].to = v[plain[k].from];
    if (HAS(AMP_TREC) || HAS(AMP_TRECHI)) {
        p->props.opamp.recovery_cm = false;
        p->props.opamp.recovery_supply = false;
        p->props.opamp.recovery_slew = 0;
        p->props.opamp.recovery_span = p->props.opamp.recovery_knee = 0;
        p->props.opamp.separate_low = HAS(AMP_TRECLO);
        p->props.opamp.recovery = HAS(AMP_TRECHI) ? v[AMP_TRECHI] : v[AMP_TREC];
        p->props.opamp.recovery_low = HAS(AMP_TRECLO) ? v[AMP_TRECLO] : 0;
    }
#undef HAS
}

/* Why an X line places nothing: a part or a block it names has other nets, or it names none. */
static void nl_no_part(char **tok, int nt, char *why, size_t size) {
    for (int k = nt - 1; k > 0; k--) {
        const SubCircuitDef *own = block_called(tok[k]);
        int nets = own ? own->num_pins : nl_nets_of(tok[k]);
        if (nets) { snprintf(why, size, "%.30s has %d nets", tok[k], nets); return; }
    }
    snprintf(why, size, "it names no part and no block");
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
    double reltol = 0, longest = 0;
    char first_bad[180] = "";           /* a part's name, and where there is one the reason */
    char first_approx[64] = "";
    char first_body[48] = "";           /* a MOSFET whose body has a net of its own, which its part has no pin for */
    int bodies = 0;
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
    NlNetTable nets = {0};
    /* Eight to a row, and more when there would be more rows than a window has room for beside them. */
    int lines = 0, in_row = 8;
    for (const char *at = text; at && *at; at = strchr(at, '\n'), at += at != NULL) lines += isalpha((unsigned char)*at) != 0;
    while (in_row * in_row * 220 < lines * 200 * 3 / 2) in_row++;

    const char *cur = text;
    if ((unsigned char)cur[0] == 0xEF && (unsigned char)cur[1] == 0xBB && (unsigned char)cur[2] == 0xBF) cur += 3;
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
            char net[128], extra;
            double at;
            if (!_strnicmp(start, ".ic ", 4) && len < sizeof line) {
                memcpy(line, start, len);
                line[len] = 0;
                Component *p = sscanf(line + 4, "%127s %lf %c", net, &at, &extra) == 2 && isfinite(at) && !nl_is_ground(net)
                             ? component_create(COMP_LABEL, 160.0f + 220.0f * (float)(placed % in_row),
                                                base_y + 160.0f + 200.0f * (float)(placed / in_row)) : NULL;
                if (p && circuit_add_component(circuit, p) >= 0) {
                    const char *fitted = nl_net_fit(circuit, &nets, net);
                    snprintf(p->props.text.text, sizeof p->props.text.text, "%s", fitted);
                    p->props.text.starts = true;
                    p->props.text.start = at;
                    nl_set_net(circuit, p, 0, &nets, net);
                    placed++;
                } else {
                    if (p) component_free(p);
                    skipped++;
                    if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, ".ic");
                }
                continue;
            }
            if (len > 7 && !_strnicmp(start, ".option", 7) && isspace((unsigned char)start[7])) {
                const char *op = start + 7, *oend = start + len;
                while (op < oend) {
                    while (op < oend && isspace((unsigned char)*op)) op++;
                    if (op >= oend) break;
                    const char *ofrom = op;
                    while (op < oend && !isspace((unsigned char)*op)) op++;
                    size_t olen = (size_t)(op - ofrom);
                    if (olen == 11 && !_strnicmp(ofrom, "trapezoidal", 11)) trapezoidal = true;
                    else if (olen == 14 && !_strnicmp(ofrom, "zero_inductors", 14)) zero_inductors = true;
                    else if (olen == 17 && !_strnicmp(ofrom, "external_bjt_caps", 17)) external_bjt_caps = true;
                    else if (olen == 15 && !_strnicmp(ofrom, "electrical_only", 15)) electrical_only = true;
                    else if (olen == 8 && !_strnicmp(ofrom, "adaptive", 8)) adaptive = 1;
                    else if (olen == 10 && !_strnicmp(ofrom, "fixed_step", 10)) adaptive = 0;
                    else if (olen == 10 && !_strnicmp(ofrom, "cold_start", 10)) cold_start = true;
                    else if (olen == 14 && !_strnicmp(ofrom, "zero_junctions", 14)) zero_junctions = true;
                    else if (olen == 14 && !_strnicmp(ofrom, "neutral_plates", 14)) neutral_plates = true;
                    else if (olen > 7 && olen < 47 && !_strnicmp(ofrom, "reltol=", 7)) {
                        char number[40];
                        size_t size = olen - 7;
                        double v;
                        memcpy(number, ofrom + 7, size);
                        number[size] = 0;
                        if (nl_value(number, &v) && v > 0) reltol = v;
                    } else if (olen > 8 && olen < 48 && !_strnicmp(ofrom, "maxstep=", 8)) {
                        char number[40];
                        size_t size = olen - 8;
                        double v;
                        memcpy(number, ofrom + 8, size);
                        number[size] = 0;
                        if (nl_value(number, &v) && v > 0) longest = longest > 0 ? fmin(longest, v) : v;
                    }
                }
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

        /* one cell per part */
        float px = 160.0f + 220.0f * (float)(placed % in_row);
        float py = base_y + 160.0f + 200.0f * (float)(placed / in_row);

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
                nl_set_net(circuit, p, t, &nets, word[1 + t]);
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
        bool open_drain = false, power_switch = false, amp = false, body = false;
        ComponentType logic = COMP_NONE, settings = COMP_NONE;
        const SubCircuitDef *block = NULL;
        const VaModule *module = NULL;
        VaId module_in = 0;
        int module_at = 0, cell_at = 0;
        int amp_part = -1;
        double number[4] = {0}, of_amp[AMP_FIELDS];
        char why[128] = "";                /* what is wrong with the line, where that is known */
        if ((kind == 'Q' || kind == 'M') && netlist_part_at((const char *const *)tok, nt) == 5 && !(kind == 'M' && nl_mos4(tok[5]))) {
            /* The net before the name is the substrate or the body. These parts have it on the emitter's side or the source. */
            body = kind == 'M' && _stricmp(tok[4], tok[3]) && !(nl_is_ground(tok[4]) && nl_is_ground(tok[3]));
            memmove(&tok[4], &tok[5], (size_t)(nt - 5) * sizeof *tok);
            nt--;
        }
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
            case 'X': {
                const int at = netlist_part_at((const char *const *)tok, nt), after = nt - at - 1, row = at ? nl_block_named(tok[at]) : -1;
                const char *name = at ? tok[at] : "";
                nnodes = at - 1;
                block = at ? block_called(name) : NULL;
                if (block && block->num_pins != nnodes) block = NULL;
                if (block) {
                    /* One from My Circuits, which comes before a part of this program with its name. NAME VALUE
                       pairs after it, or after PARAMS:, set parameters of its SPICE file. */
                    int from = at + 1 + (after && !_stricmp(tok[at + 1], "PARAMS:"));
                    if (after) {
                        char sets[sizeof block->settings] = "";
                        size_t w = 0;
                        bool pairs = !((nt - from) & 1), fits = true;
                        for (int k = from; k < nt && pairs && fits; k++) {
                            const char *gap = (k - from) & 1 ? "=" : w ? " " : "";
                            fits = w + strlen(gap) + strlen(tok[k]) < sizeof sets;
                            if (fits) w += (size_t)snprintf(sets + w, sizeof sets - w, "%s%s", gap, tok[k]);
                        }
                        int id = pairs && fits ? spice_block_with(block, sets, why, sizeof why) : 0;
                        if (!pairs || !fits) snprintf(why, sizeof why, !pairs ? "a parameter has no value" : "its parameters are too long");
                        block = id ? subcircuit_find_def(id) : NULL;
                    }
                    nt = at + 1;
                    if (block) { ty = COMP_SUBCIRCUIT; break; }
                } else if (row >= 0) {
                    const int bare = NL_BLOCK[row].bare, takes = NL_BLOCK[row].takes;
                    ty = NL_BLOCK[row].type;
                    amp = !_stricmp(name, "REAL_OPAMP");
                    open_drain = !_stricmp(name, "OPEN_DRAIN_DRIVER");
                    power_switch = nnodes == 4 && ty == COMP_ANALOG_SWITCH;
                    if (!bare && takes == NL_NOTHING && after) snprintf(why, sizeof why, "nothing can follow %s", NL_BLOCK[row].name);
                    if (bare && after != bare && !(takes == NL_OR_NONE && !after) && !(takes == NL_THEN_NAMES && after > bare) &&
                        !(ty == COMP_TRANSFORMER_CT && !after))
                        snprintf(why, sizeof why, "%s needs %d number%s after it", NL_BLOCK[row].name, bare, bare == 1 ? "" : "s");
                    for (int k = 0; k < bare && k < after && !why[0]; k++) {
                        const char *word = tok[at + 1 + k];
                        bool any = ty == COMP_VCO && k == 1, zero = ty == COMP_CRYSTAL && k % 3 == 0;
                        if (!nl_value(word, &number[k]) || (!any && (zero ? number[k] < 0 : number[k] <= 0)))
                            snprintf(why, sizeof why, "%.20s is no value for it", word);
                    }
                    if ((open_drain || power_switch) && !nl_is_ground(tok[nnodes]))
                        snprintf(why, sizeof why, "net %d of %s has to be the ground", nnodes, NL_BLOCK[row].name);
                    if (power_switch) nnodes = 3;
                } else if (at && (logic = nl_logic_named(name)) != COMP_NONE) ty = logic;
                else if (at && (settings = nl_settings_named(name)) != COMP_NONE) ty = settings;
                else if (at && nl_named('X', name) == COMP_OPAMP) {
                    ty = COMP_OPAMP;
                    amp = true;
                    for (int j = 0; j < component_part_count(); j++)
                        if (component_part_at(j)->type == COMP_OPAMP && !_stricmp(name, component_part_at(j)->part)) amp_part = j;
                } else if (at && component_is_transformer(nl_named('X', name))) ty = nl_named('X', name);
                else if (at) snprintf(why, sizeof why, "nothing can follow %.30s", name);     /* see netlist_models.h */
                else nl_no_part(tok, nt, why, sizeof why);
                if (ty != COMP_NONE && !why[0] && (!amp || nl_amp(tok, nt, of_amp, why, sizeof why))) break;
                skipped++;
                if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%.40s%s%s", tok[0], why[0] ? ", " : "", why);
                continue;
            }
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
        if (model && strchr("DQJM", kind) && ty != COMP_MOS_BSIM3) {
            ComponentType named = nl_named(kind, model);
            if (named != COMP_NONE) ty = named;
            /* The part that stands in for a name that is not known here */
            else if (kind == 'Q' && (strstr(model, "3906") || strstr(model, "PNP") || strstr(model, "pnp"))) ty = COMP_PNP_BJT;
            else if (kind == 'M' && (strstr(model, "PMOS") || strstr(model, "pmos") || strstr(model, "9540"))) ty = COMP_PMOS;
            if (kind == 'M' && ty == COMP_MOS_BSIM3) snprintf(why, sizeof why, "%.30s has 4 nets", model);
            if (kind == 'M' && nl_mos_made(model))
                snprintf(why, sizeof why, body ? "the body of %.30s is its source" : "nothing can follow %.30s", model);
        }

        /* Preserve the rest of the named model when a measurement
           supplies an Early voltage or a gain roll-off current. */
        double early = 0, ikf = 0, ikr = 0, pmax = 0;
        bool gummel = kind == 'Q' && model && !_strnicmp(model, "GP_", 3);
        double bv = 5.1, rz = 7.0;
        double cjo = 50e-12, vj = 0.75, grading = 0.5;
        if (kind == 'Q' && !gummel && pair < 0) {
            NlField field[] = {{"VAF", &early}, {"IKF", &ikf}, {"IKR", &ikr}, {"PMAX", &pmax}};
            nl_fields(tok, nt, 5, field, 4, why, sizeof why);
        }
        if (ty == COMP_VARACTOR) {
            NlField field[] = {{"CJO", &cjo}, {"VJ", &vj}, {"M", &grading, NL_ZERO}};
            if (nl_fields(tok, nt, 4, field, 3, why, sizeof why) && (cjo > 1e-3 || grading >= 1))
                snprintf(why, sizeof why, "no varactor has such values");
        }
        if (ty == COMP_ZENER || ty == COMP_SCHOTTKY) {
            NlField field[] = {{"BV", &bv}, {"RZ", &rz}};
            nl_fields(tok, nt, 4, field, _stricmp(model, "ZENER") ? 0 : 2, why, sizeof why);
        }
        double led_vf = 2.0, led_n = 2.0, pd_light = 70e-6;
        bool led_vf_seen = false, led_n_seen = false, pd_light_seen = false;
        if (ty == COMP_LED) {
            NlField field[] = {{"VF", &led_vf}, {"N", &led_n}};
            nl_fields(tok, nt, 4, field, 2, why, sizeof why);
            led_vf_seen = field[0].seen;
            led_n_seen = field[1].seen;
        }
        if (ty == COMP_PHOTODIODE) {
            NlField field[] = {{"LIGHT", &pd_light, NL_ZERO}};
            nl_fields(tok, nt, 4, field, 1, why, sizeof why);
            pd_light_seen = field[0].seen;
        }
        if (ty == COMP_TUNNEL_DIODE) {
            nl_fields(tok, nt, 4, NULL, 0, why, sizeof why);
        }
        if (why[0]) {
            skipped++;
            if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%.40s, %s", tok[0], why);
            continue;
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
        double pulse_ac = 0, every;
        if ((kind == 'V' || kind == 'I') && model && !_stricmp(model, "PULSE") && nt > 10 && nl_value(tok[10], &every) && every < 0) {
            skipped++;
            if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%.40s, its period cannot be negative", tok[0]);
            continue;
        }
        if (kind == 'V' && model && !_stricmp(model, "PULSE") && nt > 11 &&
            (nt != 13 || _stricmp(tok[11], "AC") || !nl_value(tok[12], &pulse_ac) ||
             !isfinite(pulse_ac) || pulse_ac < 0)) {
            skipped++;
            if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%s", tok[0]);
            continue;
        }
        double pulse[7];
        if (kind == 'I' && model && !_stricmp(model, "PULSE")) {
            bool valid = (nt == 10 || nt == 11);
            int narg = nt - 4;
            for (int k = 0; valid && k < narg; k++)
                valid = nl_value(tok[4 + k], &pulse[k]) && isfinite(pulse[k]) &&
                        (k < 2 || pulse[k] >= 0);
            if (valid && (narg == 6 || !pulse[6])) pulse[6] = 1e6 + pulse[5];
            if (!valid) {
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
            (settings && !nl_settings(p, tok, nt, p->num_terminals + 2, why, sizeof why)) ||
            (component_is_transformer(ty) && !nl_transformer(p, tok, nt, why, sizeof why)) || (kind == 'J' && !nl_jfet(p, tok, nt, why, sizeof why)) ||
            (ty == COMP_MOS_BSIM3 && !nl_bsim3(p, tok, nt)) ||
            (ty == COMP_VA && !nl_va(p, tok, nt, module_at, module_in, module)) ||
            (ty == COMP_LOGIC_CELL && !nl_cell(p, tok, nt, cell_at)) ||
            (ty == COMP_ANALOG_SWITCH && !nl_switch(p, tok, _stricmp(tok[4], "ANALOG_SWITCH") ? 5 : nt, why, sizeof why)) ||
            ((ty == COMP_NOT_GATE || ty == COMP_SCHMITT_INV || ty == COMP_SCHMITT_BUF) && !nl_gate(p, tok, nt, why, sizeof why)) ||
            !nl_extra_x(p, tok, nt, why, sizeof why) ||
            (logic && !nl_logic(p, tok, nt, why, sizeof why)) ||
            ((ty == COMP_SCR || ty == COMP_TRIAC || ty == COMP_DIAC) && !nl_thyristor(p, tok, nt, why, sizeof why))) {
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

        if (ty == COMP_7805 && !_stricmp(tok[4], "LDO_REGULATOR")) {
            p->props.dc_voltage.voltage = 3.3;
        } else if (ty == COMP_CRYSTAL && nt == 8) {
            p->props.crystal.rs = number[0];
            p->props.crystal.ls = number[1];
            p->props.crystal.cs = number[2];
            p->props.crystal.cp = number[3];
        } else if (amp) nl_amp_set(p, amp_part, of_amp);
        else if (ty == COMP_OPAMP && !_stricmp(tok[4], "OPAMP_5V")) {
            p->props.opamp.vmin = 0;
            p->props.opamp.vmax = 5;
        } else if (ty == COMP_ANALOG_SWITCH && !_stricmp(tok[4], "PUMP_SWITCH")) {
            p->props.analog_switch.r_on = 0.05;
        } else if (ty == COMP_ANALOG_SWITCH && !_stricmp(tok[4], "NPN_SWITCH")) {
            p->props.analog_switch.r_on = 10;
        } else if (ty == COMP_ANALOG_SWITCH && !_stricmp(tok[4], "LOGIC_POWER_SWITCH")) {
            p->props.analog_switch.v_on = 0.5;
            p->props.analog_switch.r_on = 0.001;
        } else if (ty == COMP_XOR_GATE && number[0] > 0) {
            p->props.logic_gate.v_high = number[0];
            p->props.logic_gate.v_threshold = number[0] / 2;
        } else if (component_is_transformer(ty)) {
            if (number[0] > 0) p->props.transformer.turns_ratio = number[0];
        } else if (ty == COMP_SHIFT_REG) {
            p->props.logic_gate.v_high = number[0];
            p->props.logic_gate.v_threshold = number[0] / 2;
        } else if (ty == COMP_VCO) {
            p->props.ac_voltage.frequency = number[0];
            p->props.ac_voltage.hz_per_volt = number[1];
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
            nl_set_net(circuit, p, slot, &nets, tok[1 + t]);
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
                double z0 = 0, td = 0, bias = 0;
                NlField field[] = {{"IC", &bias, NL_SIGNED}};
                if (nt < 5 || !nl_value(model, &z0) || !nl_value(tok[4], &td) || z0 <= 0 || td <= 0)
                    snprintf(why, sizeof why, "it needs an impedance and a delay above 0");
                if (why[0] || !nl_fields(tok, nt, 5, field, 1, why, sizeof why)) {
                    circuit_delete_component(circuit, p->id);
                    skipped++;
                    if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%.40s, %s", tok[0], why);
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
                if (nt <= 5 || !nl_value(tok[5], &v)) {
                    circuit_delete_component(circuit, p->id);
                    skipped++;
                    if (!first_bad[0])
                        snprintf(first_bad, sizeof first_bad, "%.40s, %.40s is no value", tok[0],
                                 nt > 5 ? tok[5] : "missing gain");
                    continue;
                }
                p->props.controlled_source.gain = v;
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
                    /* ON Semi MBR1060/D Rev 12 p.2: V_RRM = 60 V, max I_R = 100 uA at 60 V, 25 C (minimum rating). */
                    if (!_stricmp(model, "MBR1060")) {
                        p->props.schottky.bv = 60.0;
                        p->props.schottky.ibv = 100e-6;
                    }
                    p->props.schottky.ideal = false;
                } else if (!_stricmp(model, "ZENER")) {
                    p->props.zener.is = 1e-14;
                    p->props.zener.vz = bv;
                    p->props.zener.rz = rz;
                    p->props.zener.ideal = false;
                    p->props.zener.series_breakdown = true;
                } else if (ty == COMP_LED) {
                    if (led_vf_seen) p->props.led.vf = led_vf;
                    if (led_n_seen) p->props.led.n = led_n;
                    p->props.led.ideal = false;
                } else if (ty == COMP_PHOTODIODE) {
                    if (pd_light_seen) p->props.diode.light = pd_light;
                    p->props.diode.ideal = false;
                } else if (ty == COMP_TUNNEL_DIODE) {
                    /* defaults match the palette 1N3712 */
                } else if (!_stricmp(model, "DIODE")) {
                    p->props.diode.is = 1e-14;
                } else if (!component_apply_part(p, !_stricmp(model, "D1N4148") ? "1N4148" : model)) {
                    unknown_models++;
                    if (!first_unknown[0]) snprintf(first_unknown, sizeof first_unknown, "%.30s %.40s", tok[0], model);
                }
                if (ty == COMP_DIODE && !nl_diode(p, tok, nt, why, sizeof why)) {
                    circuit_delete_component(circuit, p->id);
                    skipped++;
                    if (!first_bad[0]) snprintf(first_bad, sizeof first_bad, "%.40s, %s", tok[0], why);
                    continue;
                }
                break;
            case 'J':
                if (model && !netlist_own_name(kind, model)) {
                    unknown_models++;
                    if (!first_unknown[0]) snprintf(first_unknown, sizeof first_unknown, "%.30s %.40s", tok[0], model);
                }
                break;
            case 'Q': case 'M': {
                if (ty == COMP_MOS_BSIM3 || pair >= 0) break;
                bool known = !model || gummel || component_apply_part(p, model);
                if (!known && !netlist_own_name(kind, model)) {     /* the generic one stands in, and the message says so */
                    unknown_models++;
                    if (!first_unknown[0]) snprintf(first_unknown, sizeof first_unknown, "%.30s %.40s", tok[0], model);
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
                for (int t = 2 + nnodes; t < nt; t++) {         /* a name and its value each time round */
                    const char *a = tok[t];
                    double any;
                    for (int k = 2 + nnodes; k < t; k += 2) if (!_stricmp(tok[k], a)) bad_geom = true;
                    if (bad_geom) { snprintf(why, sizeof why, "%.20s is there twice", a); break; }
                    if (t + 1 >= nt || (!nl_value(tok[t + 1], &any) && _stricmp(a, "GATECAPS")))
                        snprintf(why, sizeof why, "%.20s has no value", a);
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
                        !_stricmp(a, "GAMMA") || !_stricmp(a, "PHI") || !_stricmp(a, "KF") || !_stricmp(a, "AF")) {
                        double value;
                        if (++t >= nt || !nl_value(tok[t], &value)) { bad_geom = true; break; }
                        if ((!_stricmp(a, "TNOM") || !_stricmp(a, "T_ABS")) && !nl_within(a, value, -100, 500, why, sizeof why)) {
                            bad_geom = true;
                            break;
                        }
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
                        else if (!_stricmp(a, "KF")) p->props.mosfet.kf = fmax(0, value);
                        else if (!_stricmp(a, "AF")) p->props.mosfet.af = fmax(0, value);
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
                    if (!is_w && !is_l && !is_lam && !is_kp && !is_vto && !is_tox && !capacitance) {
                        snprintf(why, sizeof why, "it has no setting %.20s", a);
                        bad_geom = true;
                        break;
                    }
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
                    if (!first_bad[0])
                        snprintf(first_bad, sizeof first_bad, "%.40s, %s", tok[0], why[0] ? why : "no MOSFET has such values");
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
                    nl_set_net(circuit, p, 0, &nets, tok[1]); nl_set_net(circuit, p, 1, &nets, tok[2]);
                    double a[7] = { 0, 5, 0, 1e-9, 1e-9, 1e6, 2e6 };
                    int na = 0;
                    for (int k = 0; k < 7 && 4 + k < nt && nl_value(tok[4 + k], &a[k]); k++) na++;
                    if (na < 7 || !a[6]) a[6] = 1e6 + a[5];      /* no period, or one of 0: it comes once */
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
                    nl_set_net(circuit, p, 0, &nets, tok[1]); nl_set_net(circuit, p, 1, &nets, tok[2]);
                    int np = 0, end = nt;
                    double from = 0;            /* PWL t0 v0 ... REPEAT t: what comes after t goes round */
                    bool again = nt >= 8 && !_stricmp(tok[nt - 2], "REPEAT") && nl_value(tok[nt - 1], &from);
                    if (again) end = nt - 2;
                    for (int k = 4; k + 1 < end && end <= 4 + 2 * 32 + 1; k += 2) {
                        double tt = 0, vv = 0;
                        bool rel = tok[k][0] == '+' && np > 0;
                        if (!nl_value(tok[k], &tt) || !nl_value(tok[k + 1], &vv)) break;
                        if (rel) tt += p->props.pwl_source.times[np - 1];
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
        if (body && !bodies++) snprintf(first_body, sizeof first_body, "%.40s", tok[0]);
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
        circuit_set_tolerance(circuit, reltol > 0 ? reltol : TOLERANCE_USUAL);
        circuit_set_longest_step(circuit, longest);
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
        if (bodies && w > 0 && (size_t)w < err_size)
            w += snprintf(err + w, err_size - (size_t)w, ", %d bod%s put on the source and not on a net of %s own (first: %s)",
                          bodies, bodies == 1 ? "y" : "ies", bodies == 1 ? "its" : "their", first_body);
        if (whole && placed && w > 0 && (size_t)w < err_size)
            nl_check_connections(circuit, circuit->num_components - placed, err + w, err_size - (size_t)w);
    }
    nl_net_free(&nets);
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
/* A thing that is stepped and changes nothing most likely has a name that the file does not use. Returns its number, or -1. */
static int nl_idle(const Study *s, const SpiceDeck *deck) {
    for (int k = 0, stride = 1; k < deck->steps; stride *= deck->step[k++].count) {
        bool idle = deck->step[k].count > 1;
        for (int v = 1; idle && v < deck->step[k].count; v++) {
            const StudyRun *r = &s->run[v * stride];
            idle = !r->words && !r->asks && r->longest == s->run->longest && r->celsius == s->run->celsius;
        }
        if (idle) return k;
    }
    return -1;
}

/* What the netlist measures and steps goes with the circuit. The sheet shows the first run. Every other one is read and built as
   well, to see which values of which parts differ in it. */
static void nl_study(Circuit *circuit, const char *text, const char *folder, const SpiceDeck *deck, bool ac_preview, char *err, size_t err_size) {
    Study *s = study_new(deck->asks);
    char why[160] = "", said[200];
    bool ok = s != NULL;
    int runs = deck->steps ? 1 : 0;
    for (int k = 0; k < deck->steps; k++) runs *= deck->step[k].count;
    for (int k = 0; ok && k < deck->steps; k++) snprintf(s->axis[s->axes++], STUDY_NAME, "%s", deck->step[k].name);
    const double outside = g_environment.temperature;
    for (int r = 0; ok && r < runs; r++) {
        StudyRun run = {0};
        for (int k = 0, left = r; k < deck->steps; left /= deck->step[k++].count) {
            run.value[k] = deck->step[k].value[left % deck->step[k].count];
            if (!strcmp(deck->step[k].name, "temp")) { run.warm = true; run.celsius = run.value[k]; }
        }
        if (!r) {
            run.longest = circuit->longest_step;
            ok = study_add_run(s, circuit, circuit, &run, why, sizeof why);
            continue;
        }
        SpiceDeck other;
        char *plain = spice_deck_read_run(text, folder, run.value, &other);
        Circuit *c = plain ? circuit_create() : NULL;
        if (other.spice_temp && run.warm) g_environment.temperature = other.celsius;
        ok = c && nl_plain(c, plain, said, sizeof said, ac_preview, true) > 0;
        g_environment.temperature = outside;
        if (!ok) snprintf(why, sizeof why, "it cannot be read with other values");
        if (ok) {
            run.longest = c->longest_step;
            run.asks = other.asks && strcmp(other.asks, deck->asks) ? other.asks : NULL;
            ok = study_add_run(s, circuit, c, &run, why, sizeof why);
        }
        circuit_free(c);
        spice_deck_done(&other);
        free(plain);
    }
    if (!ok) {
        nl_remark(err, err_size, ". Not stepped: %s", *why ? why : "out of memory");
        study_free(s);
        s = study_new(deck->asks);
    } else if (runs) {
        snprintf(said, sizeof said, "%d run%s", runs, runs == 1 ? "" : "s");
        nl_remark(err, err_size, ", %s", said);
        const int idle = nl_idle(s, deck);
        if (idle >= 0) nl_remark(err, err_size, ", but nothing in the file uses %s", deck->step[idle].name);
    }
    circuit->study = s;
}

static int nl_build(Circuit *circuit, const char *text, char *err, size_t err_size, bool ac_preview,
                    const char *folder, SpiceDeck *deck) {
    if (!circuit || !text) return -1;
    if ((unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF) text += 3;
    char *plain = spice_deck_read(text, folder, deck);
    const bool empty = circuit->num_components == 0;
    if (!plain && deck->failed) {
        if (err && err_size) {
            if (deck->lefts) {
                snprintf(err, err_size, "could not read SPICE file: ");
                size_t used = strlen(err);
                spice_deck_left(deck, err + used, err_size - used);
            } else {
                snprintf(err, err_size, "could not read SPICE file");
            }
        }
        spice_deck_done(deck);
        return -1;
    }
    int n = nl_plain(circuit, plain ? plain : text, err, err_size, ac_preview, true);
    if (plain && n > 0 && deck->asks && empty) nl_study(circuit, text, folder, deck, ac_preview, err, err_size);
    else if (plain && n > 0 && deck->asks) nl_remark(err, err_size, ". %s", "Its .meas and .step lines only work on a sheet of their own");
    if (plain && n > 0 && deck->spice_temp && fabs(g_environment.temperature - deck->celsius) > .05) {
        char warm[24];
        snprintf(warm, sizeof warm, "%.4g", deck->celsius);
        nl_remark(err, err_size, ", written for %s C", warm);
    }
    if (plain && deck->lefts && err) {         /* and most of all if that left nothing */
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
    if (plain && empty && deck.spice_temp) g_environment.temperature = deck.celsius;       /* a whole circuit brings its temperature */
    free(plain);
    spice_deck_done(&deck);
    int n = nl_build(circuit, buf, err, err_size, ac_preview, folder, &deck);
    if (preview && n > 0) {
        preview->span = nl_preview(circuit, buf, &preview->steps);
        if (!(preview->span > 0) && (deck.span > 0 || circuit->study)) {
            /* A .tran and what the file prints say the same as a .scope line. What is only measured over frequency gets its
               probes too, and has no time to show them over. */
            char scope[sizeof deck.look_at + 40], *name = strtok(deck.look_at, " ");
            size_t used = (size_t)snprintf(scope, sizeof scope, ".scope %.17g", deck.span > 0 ? deck.span : 1);
            for (; name; name = strtok(NULL, " "))
                for (int k = 0; k < circuit->num_nodes; k++) if (!_stricmp(circuit->nodes[k].name, name)) {
                    used += (size_t)snprintf(scope + used, sizeof scope - used, " %s", name);
                    break;
                }
            preview->span = nl_preview(circuit, scope, &preview->steps);
            if (!(preview->span > 0) || !(deck.span > 0)) preview->span = deck.span;
        }
    }
    free(buf);
    return n;
}
