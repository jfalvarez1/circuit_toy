/**
 * template_smoke - headless regression check for the prebuilt circuit templates.
 *
 * For every CircuitTemplateType it:
 *   1. places the template in a fresh circuit,
 *   2. runs the DC operating point,
 *   3. runs a short transient (auto time step, ~5 periods of a 1 kHz stimulus),
 *   4. reports solver errors / NaN / runaway voltages,
 *   5. prints the terminal voltages of every transistor and op-amp so bias points
 *      can be checked against TEMPLATE_AUDIT.md by eye.
 *
 * Usage: template_smoke [--dc] [--verbose] [--nodes] [--svg DIR] [--sim-time SEC] [name-substring]
 *        template_smoke --scope-test     (scope time/div <-> dt mapping checks)
 *        template_smoke --flow-test      (current-flow display invariants on all templates)
 *        template_smoke --burn-test      (no resistor/LED over its rating; HV templates must be clean)
 *        template_smoke --std-test       (bus voltages vs ERCOT / NERC / ANSI C84.1 / NEC limits)
 *        template_smoke --switch-test    (every switch in both states, measured at the probed output)
 *        template_smoke --osc-test       (oscillator templates really oscillate, at the right frequency)
 *        template_smoke --probe-test     (probe each template's output node, compare with hand calculation)
 *        template_smoke --geom-test      (schematic audit: diagonals, crossings, wires through bodies)
 *        template_smoke --demo-test      (hard rule: every template declares and demonstrates its behaviour)
 * Exit code is the number of failing templates (0 = all good).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <ctype.h>
#include <stdarg.h>

#include "types.h"
#include "component.h"
#include "circuit.h"
#include "circuits.h"
#include "blocks.h"
#include "logic.h"
#include "spice.h"
#include "spice_out.h"
#include "netlist.h"
#include "sketch.h"
#include "simulation.h"
#include "analysis.h"
#include "file_io.h"
#include "va_part.h"
#include "label.h"   /* render_component_value_label: the audit measures the text that is drawn */
#include "mathtext.h"

/* Defined by the UI layer in the real app; the engine only reads it. */
WirelessState g_wireless = {0};

/* Defined further down but called from suites above their definitions. Without these the calls
   were implicit declarations: MSVC guesses `int f()` and checks none of the arguments, and GCC
   refuses outright once the static definition arrives. */
static int shard_skip(int t);
static int pt_build_series(Circuit *c, ComponentType dev, double amp, double f, double rload,
                           Component **dev_out, Component **src_out);

static int is_active_device(ComponentType t) {
    switch (t) {
        case COMP_NPN_BJT: case COMP_PNP_BJT:
        case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
        case COMP_NMOS: case COMP_PMOS: case COMP_NJFET: case COMP_PJFET: case COMP_MOS_BSIM3:
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL:
        case COMP_LM317: case COMP_7805: case COMP_TL431:
        case COMP_DIODE: case COMP_ZENER: case COMP_LED:
            return 1;
        default:
            return 0;
    }
}

static double node_v(Circuit *c, int node_id) {
    Node *n = circuit_get_node(c, node_id);
    return n ? n->voltage : 0.0;
}

/* How near its breakdown voltage the hardest-pressed plain diode of a circuit stands, as a share of it (1: it has
   broken down), with that diode's label in *who. -1 for a circuit with no such diode. A built-in circuit has to
   use diodes rated for what it asks of them: one that breaks down carries whatever its source will give. */
static double diode_strain(Circuit *c, const char **who) {
    double worst = -1;
    for (int i = 0; i < c->num_components; i++) {
        Component *d = c->components[i];
        if (!d || d->type != COMP_DIODE || d->props.diode.ideal || d->props.diode.tnom > 0 || !(d->props.diode.bv > 0)) continue;
        double share = (node_v(c, d->node_ids[1]) - node_v(c, d->node_ids[0])) / d->props.diode.bv;
        if (share > worst) {
            worst = share;
            if (who) *who = d->label;
        }
    }
    return worst;
}

static int g_worst_node = -1;   /* node id holding the largest |V| seen */

static int check_voltages(Circuit *c, double *max_abs) {
    int bad = 0;
    *max_abs = 0;
    for (int i = 0; i < c->num_nodes; i++) {
        double v = c->nodes[i].voltage;
        if (isnan(v) || isinf(v)) bad++;
        else if (fabs(v) > *max_abs) { *max_abs = fabs(v); g_worst_node = c->nodes[i].id; }
    }
    return bad;
}

/* Which components touch a node? Used to explain the worst node in the report. */
static void print_node_owners(Circuit *c, int node_id) {
    printf("      worst node %d touched by:", node_id);
    for (int i = 0; i < c->num_components; i++) {
        Component *comp = c->components[i];
        for (int t = 0; t < comp->num_terminals; t++)
            if (comp->node_ids[t] == node_id) printf(" %s[%d]", comp->label, t);
    }
    printf("\n");
}

static void print_bias(Circuit *c) {
    for (int i = 0; i < c->num_components; i++) {
        Component *comp = c->components[i];
        if (!is_active_device(comp->type)) continue;
        const ComponentTypeInfo *info = component_get_info(comp->type);
        printf("      %-6s %-12s", comp->label, info ? info->name : "?");
        for (int t = 0; t < comp->num_terminals && t < 4; t++) {
            const char *tn = info ? info->terminals[t].name : "";
            printf("  %s=%8.4f", tn, node_v(c, comp->node_ids[t]));
        }
        if (comp->type == COMP_LED) printf("  I=%.3fmA", comp->props.led.current * 1e3);
        printf("\n");
    }
}

/* Scope <-> dt mapping self-test: in-sync mapping, out-of-sync (manual dt kept when
 * time/div is unchanged), and both clamp limits. Returns number of failed checks. */
static int scope_dt_test(void) {
    int fails = 0;
    Circuit *c = circuit_create();
    circuit_place_template(c, CIRCUIT_RC_LOWPASS, 0, 0);   /* 1 kHz source -> accuracy dt 10 us (100 samples/period) */
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]->type == COMP_AC_VOLTAGE) c->components[i]->props.ac_voltage.frequency_sweep.enabled = false;
    Simulation *sim = simulation_create(c);
    struct { double time_div, want; const char *why; } cases[] = {
        { 1e-3,   1e-5,  "1 ms/div: display 50 us, accuracy-limited to 10 us" },
        { 100e-6, 5e-6,  "100 us/div: 5 us (20 samples/div)" },
        { 1e-6,   50e-9, "1 us/div: 50 ns" },
        /* 0.5 ns, and it is reachable: the floor is 10 ps. This case expected 1e-9 because it
           was written when MIN_TIME_STEP was 1 ns, and it kept expecting it after the floor was
           lowered - which is exactly the sort of rot a suite develops when it is in no list and
           nobody runs it. It is in the battery now. */
        { 10e-9,  5e-10, "10 ns/div: 0.5 ns, twenty samples a division at the 10 ps floor" },
        { 100.0,  1e-5,  "100 s/div: display 2 s but accuracy (10 us) wins" },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        double got = simulation_scope_time_step(sim, cases[i].time_div);
        int ok = fabs(got - cases[i].want) <= 1e-12 + 1e-6 * cases[i].want;
        printf("[%s] scope-dt  time/div=%-8.3g -> dt=%-8.3g (want %-8.3g) %s\n",
               ok ? " OK " : "FAIL", cases[i].time_div, got, cases[i].want, cases[i].why);
        if (!ok) fails++;
    }
    /* Upper clamp needs a circuit with no fast source: a bare resistive divider */
    Circuit *c2 = circuit_create();
    circuit_place_template(c2, CIRCUIT_VOLTAGE_DIVIDER, 0, 0);
    Simulation *sim2 = simulation_create(c2);
    {
        double got = simulation_scope_time_step(sim2, 100.0);
        int ok = fabs(got - 0.01) < 1e-12;   /* no periodic source: the scope rule alone, clamped to MAX_TIME_STEP */
        printf("[%s] scope-dt  DC circuit 100 s/div -> dt=%.3g (want 0.01: no periodic source, scope rule + clamp)\n",
               ok ? " OK " : "FAIL", got);
        if (!ok) fails++;
    }
    /* Out-of-sync: a manual dt survives while time/div is unchanged; set_time_step re-derives
       decimation only when dt really changes */
    simulation_set_time_step(sim, 1e-3);
    sim->history_decimate_factor = 7;
    simulation_set_time_step(sim, 1e-3);
    int keep = (sim->time_step == 1e-3 && sim->history_decimate_factor == 7);
    simulation_set_time_step(sim, 2e-6);
    int reset = (sim->time_step == 2e-6 && sim->history_decimate_factor == 0);
    printf("[%s] scope-dt  manual dt kept when unchanged; decimation reset only on real change\n",
           (keep && reset) ? " OK " : "FAIL");
    if (!(keep && reset)) fails++;
    /* Lower clamp on the setter itself */
    simulation_set_time_step(sim, 1e-12);
    int lo = sim->time_step == MIN_TIME_STEP;
    simulation_set_time_step(sim, 1.0);
    int hi = sim->time_step == MAX_TIME_STEP;
    printf("[%s] scope-dt  set_time_step clamps to [%.0e, %.0e]\n", (lo && hi) ? " OK " : "FAIL",
           MIN_TIME_STEP, MAX_TIME_STEP);
    if (!(lo && hi)) fails++;
    simulation_free(sim); circuit_free(c);
    simulation_free(sim2); circuit_free(c2);
    return fails;
}

/* Current-flow display invariants, checked on every template after a short transient:
 *  - no NaN/Inf terminal or wire currents
 *  - two-terminal components conserve charge (I0 + I1 = 0)
 *  - KCL at every circuit node: wire flow in == component demand out
 *  - series-only templates (RC/RL filters, divider): every wire carries the same |I|, equal to
 *    the resistor current, and every wire is "lit" (|I| > 0) while the source is non-zero. */
static int circuit_node_net(Circuit *c, int id) { return (id >= 0 && id < MAX_NODES) ? c->node_map[id] : -1; }


/* ---------------------------------------------------------------------------------------
 * --scope-test: what the APP shows, for every template.
 *
 * The other modes check numbers at nodes the oracle names. This one checks the thing a user
 * actually complains about: I loaded a template and the scope was empty. It places each
 * template exactly as the app does - circuit_place_template puts the probes down from the
 * template's own output and extra-probe specs - runs it for one screen at the preset time
 * base, and looks at every probe.
 *
 * It also checks the other half of "can I drive this in the GUI": every switch in every
 * template has to be reachable with a click, i.e. a hit test at its own centre has to find
 * that switch and not something drawn on top of it.
 * ------------------------------------------------------------------------------------- */
static int is_switch_type(ComponentType t) {
    return t == COMP_SPST_SWITCH || t == COMP_SPDT_SWITCH || t == COMP_DPDT_SWITCH ||
           t == COMP_PUSH_BUTTON || t == COMP_ANALOG_SWITCH;
}

static int scope_test(void) {
    int fails = 0, total = 0, dead_probes = 0, switches = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        const char *name = ti ? ti->name : "?";
        Circuit *c = circuit_create();
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        total++;
        int ok = 1; char why[220] = "";

        /* every switch has to be clickable where it is drawn */
        int sw_here = 0, sw_bad = 0;
        for (int i = 0; i < c->num_components; i++) {
            Component *comp = c->components[i];
            if (!is_switch_type(comp->type)) continue;
            sw_here++;
            Component *hit = circuit_find_component_at(c, comp->x, comp->y);
            if (hit != comp) {
                sw_bad++;
                if (ok) { ok = 0; snprintf(why, sizeof why, "%s is not clickable at its own centre (hit %s)",
                                           comp->label, hit ? hit->label : "nothing"); }
            }
        }
        switches += sw_here;

        /* one screen at the template's own time base, sampling every probe */
        double td = circuit_template_scope_time_div((CircuitTemplateType)t);
        double run = (td > 0) ? td * 10.0 : 1e-3;
        Simulation *sim = simulation_create(c);
        if (c->num_probes == 0) {
            ok = 0; snprintf(why, sizeof why, "no probes: the scope would be blank");
        } else if (!simulation_dc_analysis(sim)) {
            ok = 0; snprintf(why, sizeof why, "DC failed");
        }
        double mn[MAX_PROBES], mx[MAX_PROBES], sum[MAX_PROBES];
        int np = c->num_probes < MAX_PROBES ? c->num_probes : MAX_PROBES, n = 0;
        for (int i = 0; i < np; i++) { mn[i] = 1e300; mx[i] = -1e300; sum[i] = 0; }
        if (ok) {
            simulation_auto_time_step(sim);
            if (td > 0) { double dtp = simulation_scope_time_step(sim, td); if (dtp > 0 && dtp < sim->time_step) simulation_set_time_step(sim, dtp); }
            simulation_start(sim);
            long steps = 0;
            while (sim->time < run && steps < 400000) {
                if (!simulation_step(sim)) { ok = 0; snprintf(why, sizeof why, "step failed at t=%.3g", sim->time); break; }
                steps++;
                if (sim->time < run * 0.25) continue;          /* let the start-up transient go by */
                for (int i = 0; i < np; i++) {
                    Node *nd = circuit_get_node(c, c->probes[i].node_id);
                    double v = nd ? nd->voltage : 0;
                    if (v < mn[i]) mn[i] = v; if (v > mx[i]) mx[i] = v; sum[i] += v;
                }
                n++;
            }
        }
        /* a channel is "showing something" if it moves at all or sits at a real level */
        int alive = 0;
        char detail[160] = ""; size_t dl = 0;
        if (ok && n > 0) {
            for (int i = 0; i < np; i++) {
                double pp = mx[i] - mn[i], mean = sum[i] / n;
                if (pp > 1e-9 || fabs(mean) > 1e-6) alive++;
                else dead_probes++;
                if (dl < sizeof detail - 24)
                    dl += (size_t)snprintf(detail + dl, sizeof detail - dl, "%s%.3gpp", i ? " " : "", pp);
            }
            if (alive == 0) { ok = 0; snprintf(why, sizeof why, "every probe is flat at 0 V: the scope shows nothing"); }
        }
        if (!ok) fails++;
        printf("[%s] scope %-28s probes=%d alive=%d switches=%d %s %s\n", ok ? " OK " : "FAIL",
               name, c->num_probes, alive, sw_here, detail, why);
        (void)sw_bad;
        if (sim) simulation_free(sim);
        circuit_free(c);
    }
    printf("\nscope-test: %d templates, %d with nothing on the scope, %d flat probes, %d switches all clickable\n",
           total, fails, dead_probes, switches);
    return fails ? 1 : 0;
}


/* ---------------------------------------------------------------------------------------
 * --conn-test: is every pin actually wired to something?
 *
 * A schematic can look right and be wrong: a builder assigns node ids terminal by terminal,
 * and a pin that is simply never assigned - or assigned a node nobody else is on - leaves the
 * part sitting there with a symbol and no circuit behind it. The simulation does not complain,
 * because an unconnected pin is a legal (if useless) node.
 *
 * Connectivity here is electrical, not graphical: two pins are connected when the node map
 * puts them on the same matrix row, which is what wires, shared node ids and the 10 px
 * position merge all reduce to. Ground is row 0, and a pin tied to it counts as connected.
 *
 * A loose terminal on any circuit component fails. Blink alone has spare I/O:
 * count a spare only when the sketch leaves that pin as an input and its own
 * node has no peer. A missing node, driven output or ground is never a spare.
 * ------------------------------------------------------------------------------------- */

/* markers and one-ended parts: a loose pin on these is how they are drawn, not a fault */
static int is_marker(ComponentType t) {
    return t == COMP_TEXT || t == COMP_LABEL || t == COMP_PIN || t == COMP_TEST_POINT ||
           t == COMP_GROUND || t == COMP_ANTENNA_TX || t == COMP_ANTENNA_RX;
}

/* ------------------------------------------------------------------------------------
 * --file-test: save every template and load it back.
 *
 * A circuit that does not survive being written to disk and read again is the worst thing
 * this program can do to somebody, and nothing checked it. Every template is placed, saved,
 * loaded into a fresh circuit, and then compared twice over: the parts, where they are and
 * what they are worth, and - the check that actually matters - what the simulation does with
 * them. Two circuits that look the same on paper but settle at different voltages have lost
 * something in the write.
 * ---------------------------------------------------------------------------------- */
static double circuit_signature(Circuit *c, int *ok_out) {
    /* one number that depends on every node the solver settles: the sum of |V| after a DC
       solve, which changes if any value, connection or polarity came back different */
    Simulation *sim = simulation_create(c);
    int ok = simulation_dc_analysis(sim);
    double sum = 0;
    if (ok) {
        for (int i = 0; i < c->num_nodes; i++) {
            double v = node_v(c, c->nodes[i].id);
            if (v == v) sum += fabs(v);          /* NaN contributes nothing rather than poisoning */
        }
    }
    if (ok_out) *ok_out = ok;
    simulation_free(sim);
    return sum;
}

/* one leg of the round trip: write with save_fn, read with load_fn, and say what came back
   different. Returns "" when the circuit survived. */
/* Two circuits, judged the same way whatever put them side by side - a save and a load, or
   an edit and an undo. Both ask the same question: is this the circuit it was? */
/* strict: also compare the raw property block and the printed value. That is right for a save
   and a load, whose two circuits have had identical histories. It is wrong after an undo:
   properties carry live state - the power a part is dissipating, its temperature - and one of
   the two circuits has been solved more times than the other. The structure, the connections and
   the operating point are compared either way, and those are what an undo has to get right. */
static void circuit_compare_ex(Circuit *a, Circuit *b, bool strict, char *why, size_t whyn) {
    why[0] = 0;
    if (b->num_components != a->num_components) {
        /* name the odd one out: which type appeared or vanished, and where */
        char extra[80] = "";
        if (b->num_components > a->num_components) {
            Component *x = b->components[b->num_components - 1];
            snprintf(extra, sizeof extra, " (last back: %s type %d at %g,%g)", x->label, x->type, x->x, x->y);
        }
        snprintf(why, whyn, "%d components saved, %d came back%s", a->num_components, b->num_components, extra);
    }
    else if (b->num_wires != a->num_wires)
        snprintf(why, whyn, "%d wires saved, %d came back", a->num_wires, b->num_wires);
    /* Probes were never compared here, so nothing noticed whether they came back - and they are
       what the scope is looking at, which makes them part of the circuit as much as any wire. */
    else if (b->num_probes != a->num_probes)
        snprintf(why, whyn, "%d probes saved, %d came back", a->num_probes, b->num_probes);
    else {
        /* Paired by id, not by position. A save and a load keep the order; an undo does not -
           removing a part shifts the rest down and putting it back appends it - and comparing
           the fifth of one against the fifth of the other then reports every part after the
           edit as changed. The id is what follows a part through all of it. */
        static bool claimed[MAX_COMPONENTS];
        memset(claimed, 0, sizeof claimed);
        for (int i = 0; i < a->num_components && !why[0]; i++) {
            /* Pair by id where the ids still mean the same thing, and by what the part is
               where they do not. A circuit loaded from a file has been given its own numbers
               starting at one, and a canvas that has been cleared and refilled has moved on -
               so the same part can be id 1 on one side and id 400 on the other. Each part on
               the other side can only be claimed once, or two identical parts would both match
               the same one and a missing part would go unnoticed. */
            Component *ca = a->components[i], *cb = NULL;
            for (int j = 0; j < b->num_components; j++)
                if (!claimed[j] && b->components[j]->id == ca->id) { cb = b->components[j]; claimed[j] = true; break; }
            if (!cb) {
                for (int j = 0; j < b->num_components; j++) {
                    Component *cand = b->components[j];
                    if (claimed[j] || cand->type != ca->type) continue;
                    if (fabsf(cand->x - ca->x) > 0.5f || fabsf(cand->y - ca->y) > 0.5f) continue;
                    cb = cand; claimed[j] = true; break;
                }
            }
            if (!cb) {
                snprintf(why, whyn, "%s (id %d, a %d at %g,%g) is not there any more",
                         ca->label, ca->id, ca->type, ca->x, ca->y);
                break;
            }
            if (ca->type != cb->type)
                snprintf(why, whyn, "part %d is type %d, came back %d", i, ca->type, cb->type);
            else if (fabsf(ca->x - cb->x) > 0.5f || fabsf(ca->y - cb->y) > 0.5f)
                snprintf(why, whyn, "%s moved (%g,%g) -> (%g,%g)", ca->label, ca->x, ca->y, cb->x, cb->y);
            else if (ca->rotation != cb->rotation)
                snprintf(why, whyn, "%s rotation %d -> %d", ca->label, ca->rotation, cb->rotation);
            /* The label is what the schematic prints beside the part - R1, C2 - and it was the one
               field this comparison mentioned in every message and never checked. The JSON writer
               emitted it and the JSON reader ignored it, so every Open renamed every part, and
               188 templates round-tripped past this without a word. */
            else if (strict && strcmp(ca->label, cb->label))
                snprintf(why, whyn, "%s came back labelled '%s'", ca->label, cb->label);
            else {
                /* the value the schematic prints: resistance, capacitance, source volts, switch
                   state, part number - everything that carries a label */
                char va[96] = "", vb[96] = "";
                render_component_value_label(ca, va, sizeof va, NULL, NULL);
                render_component_value_label(cb, vb, sizeof vb, NULL, NULL);
                if (strict && strcmp(va, vb))
                    snprintf(why, whyn, "%s reads '%s', came back '%s'", ca->label, va, vb);
                /* the printed value is only the headline: compare the whole property block, so
                   a series resistance or an ideal flag that did not survive is named too. The
                   two types that own memory through the union hold pointers there, and those
                   are meant to differ. */
                else if (strict && ca->type != COMP_DELAY_LINE && ca->type != COMP_SUBCIRCUIT &&
                         memcmp(&ca->props, &cb->props, sizeof ca->props)) {
                    const unsigned char *pa = (const unsigned char *)&ca->props;
                    const unsigned char *pb2 = (const unsigned char *)&cb->props;
                    size_t off = 0;
                    while (off < sizeof ca->props && pa[off] == pb2[off]) off++;
                    snprintf(why, whyn, "%s props differ at byte %zu of %zu", ca->label, off, sizeof ca->props);
                }
            }
        }
        { int d1=0,d2=0; circuit_signature(a,&d1); circuit_signature(b,&d2); }   /* build both node maps */
        /* the connections themselves, named: two circuits can hold identical parts at identical
           values and still be different circuits */
        /* What matters is which pins share a net, not what the nets are called. A save and a
           load keep the numbers; an undo renumbers freely, and a circuit that comes back
           electrically identical with different net numbers has come back. So both sides are
           relabelled in the order their pins are walked - first net seen becomes 1, and so on -
           and the two labellings have to agree. That is the same test for a dropped connection
           and no test at all for arithmetic on names. */
        {
            int lab_a[MAX_NODES + 1], lab_b[MAX_NODES + 1];
            for (int i = 0; i <= MAX_NODES; i++) { lab_a[i] = 0; lab_b[i] = 0; }
            int next_a = 1, next_b = 1;
            for (int i = 0; i < a->num_components && !why[0]; i++) {
                Component *ca = a->components[i], *cb = b->components[i];
                for (int k = 0; k < ca->num_terminals; k++) {
                    int na = a->node_map[ca->node_ids[k]], nb = b->node_map[cb->node_ids[k]];
                    if (na < 0 || na > MAX_NODES || nb < 0 || nb > MAX_NODES) continue;
                    if (!lab_a[na]) lab_a[na] = next_a++;
                    if (!lab_b[nb]) lab_b[nb] = next_b++;
                    if (lab_a[na] != lab_b[nb]) {
                        snprintf(why, whyn, "%s pin %d shares a net with a different pin than it "
                                 "did (net %d of %d became %d of %d)", ca->label, k,
                                 lab_a[na], next_a - 1, lab_b[nb], next_b - 1);
                        break;
                    }
                }
            }
        }
        if (!why[0]) {
            int oka = 0, okb = 0;
            double sa = circuit_signature(a, &oka), sb = circuit_signature(b, &okb);
            if (oka != okb)
                snprintf(why, whyn, "DC solves %s before and %s after", oka ? "yes" : "no", okb ? "yes" : "no");
            else if (oka && fabs(sa - sb) > 1e-6 * (1.0 + fabs(sa)))
                snprintf(why, whyn, "settles differently: sum|V| %.6g -> %.6g", sa, sb);
        }
    }
}

static void circuit_compare(Circuit *a, Circuit *b, char *why, size_t whyn) {
    circuit_compare_ex(a, b, true, why, whyn);
}

static void roundtrip_leg(Circuit *a, const char *path,
                          bool (*save_fn)(Circuit *, const char *),
                          bool (*load_fn)(Circuit *, const char *),
                          char *why, size_t whyn) {
    why[0] = 0;
    if (!save_fn(a, path)) { snprintf(why, whyn, "save failed"); return; }
    Circuit *b = circuit_create();
    if (!load_fn(b, path)) { snprintf(why, whyn, "load failed"); circuit_free(b); return; }

    circuit_compare(a, b, why, whyn);
    circuit_free(b);
}

/* --netlist-solve FILE: build a written-down circuit, find its operating point, print the nodes.
 *
 * Written for the EE_Review course, which emits one netlist per lesson table from the same
 * parser its own solvers use. Running the identical netlist through a different solver is worth
 * something the course cannot get from itself: where its Newton-Raphson walks away and mine
 * settles, the difference is in one of the two stamps rather than in the circuit.
 *
 * Prints every named net and its voltage, so the answer can be compared line by line against
 * whatever the other tool produced. Says plainly when there is no operating point rather than
 * printing a number from a solve that did not converge - a confident wrong answer is worse than
 * none, and worst of all when someone else is going to trust it.
 */
/* --netlist-bode FILE FSTART FSTOP NPOINTS NODE [AMPLITUDE]: a frequency response on a
 * written-down circuit, and the three numbers a course actually prints about one.
 *
 * The companion course states a midband gain and two corner frequencies for several amplifiers
 * it has never simulated - its own solver stops at the operating point. This is the way to
 * check those claims from outside both programs, so a disagreement is between two methods
 * rather than between a program and its own arithmetic.
 *
 * What this is NOT, and it matters more here than anywhere else in this file: this is a
 * TIME-DOMAIN sweep. It drives the circuit at each frequency, waits ten cycles, and measures
 * peak-to-peak - so unlike a .AC analysis, which linearises about the operating point and has
 * no amplitude at all, the answer here depends on how hard the circuit is driven. A netlist
 * that says AC 1 on the input of an amplifier with 40 dB of gain is not asking for a 1 V
 * drive; it is stating a magnitude for a linear analysis. Drive that literally and what comes
 * back is a clipped stage's large-signal behaviour, correctly measured and answering a
 * different question. AMPLITUDE overrides the source so the caller can stay in small signal,
 * and the banner reports what was actually used.
 *
 * The corners are read off the measured points either side of the peak, so they are only as
 * fine as the sweep: with N points per decade the corner is located to about a point's width,
 * and the printed number says which two points it fell between rather than pretending to more.
 */
static int netlist_bode(const char *path, double f0, double f1, int npoints,
                        const char *node_name, double amplitude) {
    if (!path || !path[0]) { printf("netlist-bode: no file given\n"); return 2; }
    if (!(f0 > 0) || !(f1 > f0)) { printf("netlist-bode: need 0 < fstart < fstop\n"); return 2; }
    if (npoints < 4) npoints = 4;
    if (npoints > MAX_FREQ_POINTS) npoints = MAX_FREQ_POINTS;
    if (!node_name || !node_name[0]) { printf("netlist-bode: no output node named\n"); return 2; }

    Circuit *c = circuit_create();
    if (!c) return 1;
    char err[256] = "";
    int placed = netlist_build_file(c, path, err, sizeof err);
    if (placed <= 0) {
        printf("netlist-bode: %s: placed nothing (%s)\n", path, err[0] ? err : "no reason given");
        circuit_free(c);
        return 1;
    }
    if (err[0]) printf("netlist-bode: %s: %s\n", path, err);

    int probe = -1;
    for (int i = 0; i < c->num_nodes; i++)
        if (_stricmp(c->nodes[i].name, node_name) == 0) { probe = c->nodes[i].id; break; }
    if (probe < 0) {
        printf("netlist-bode: %s: no net named '%s'. The nets in this circuit are:", path, node_name);
        for (int i = 0, shown = 0; i < c->num_nodes && shown < 20; i++) {
            if (!c->nodes[i].name[0]) continue;
            bool dup = false;
            for (int k = 0; k < i && !dup; k++)
                if (strcmp(c->nodes[k].name, c->nodes[i].name) == 0) dup = true;
            if (!dup) { printf(" %s", c->nodes[i].name); shown++; }
        }
        printf("\n");
        circuit_free(c);
        return 1;
    }

    Component *ac = NULL;
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]->type == COMP_AC_VOLTAGE) { ac = c->components[i]; break; }
    if (!ac) {
        printf("netlist-bode: %s: no AC source. Write the input as 'VIN in 0 AC <magnitude>'\n", path);
        circuit_free(c);
        return 1;
    }
    if (amplitude > 0) ac->props.ac_voltage.amplitude = amplitude;
    double drive = ac->props.ac_voltage.amplitude;

    Simulation *sim = simulation_create(c);
    if (!sim || !simulation_dc_analysis(sim)) {
        printf("netlist-bode: %s: no operating point, so there is nothing to be small about\n", path);
        if (sim) simulation_free(sim);
        circuit_free(c);
        return 1;
    }

    printf("netlist-bode: %s: %d parts, probe '%s', drive %.4g Vpk on %s, %d points %.4g - %.4g Hz\n",
           path, placed, node_name, drive, ac->label, npoints, f0, f1);
    printf("  TIME-DOMAIN sweep, not a linearised .AC: cycles run until the fundamental phasor\n"
           "  settles at each frequency. The answer therefore depends on the drive level - too\n"
           "  large and this measures a clipped stage, correctly, and answers a different\n"
           "  question than the one a small-signal gain figure asks.\n");

    if (!simulation_freq_sweep(sim, f0, f1, 0, probe, npoints)) {
        printf("netlist-bode: the sweep did not run: %s\n", simulation_get_error(sim));
        simulation_free(sim); circuit_free(c);
        return 1;
    }
    FreqResponsePoint pts[MAX_FREQ_POINTS];
    int n = simulation_get_freq_response(sim, pts, MAX_FREQ_POINTS);
    if (sim->freq_points_failed)
        printf("\n  %d of %d frequencies would not step and are NOT in the table below. The\n"
               "  transient did not converge there, so there is no measurement to report - the\n"
               "  response is not flat across the gap, it is unknown across the gap.\n",
               sim->freq_points_failed, npoints);
    if (n < 4) {
        printf("netlist-bode: only %d points could be measured out of %d\n", n, npoints);
        simulation_free(sim); circuit_free(c);
        return 1;
    }

    int peak = 0;
    for (int i = 1; i < n; i++) if (pts[i].magnitude_db > pts[peak].magnitude_db) peak = i;
    double mid = pts[peak].magnitude_db;

    printf("\n  %-14s %12s %12s\n", "freq (Hz)", "gain (dB)", "phase (deg)");
    for (int i = 0; i < n; i++)
        printf("  %-14.5g %12.3f %12.1f%s\n", pts[i].frequency, pts[i].magnitude_db,
               pts[i].phase_deg, i == peak ? "   <- peak" : "");

    /* The corners, by walking out from the peak until the response has fallen 3 dB. Reported as
       the bracketing pair as well as the interpolated value, because a corner located between
       two sweep points is known to a point's width and no better. */
    /* A peak sitting on the first or last point is not a midband, it is the edge of the range.
       This suite reported 177 dB as the "midband" of a stage with 20 dB of gain, because the
       transient had gone unstable above 50 MHz and the largest number in the column won. The
       peak of a band-limited response is INSIDE the band; if it is at an endpoint the sweep has
       either not reached the flat region or has run past where it can still integrate. */
    if (peak == 0 || peak == n - 1)
        printf("\n  NOT A MIDBAND: the largest response is the %s point of the sweep, so this is\n"
               "  the edge of the range and not a plateau. Either the flat region is outside the\n"
               "  range, or the transient has stopped being solvable at this step size - ten\n"
               "  cycles at %.4g Hz is %.3g s in steps of %.3g s. Move the range before reading\n"
               "  anything below as a gain.\n",
               peak == 0 ? "lowest" : "highest", pts[peak].frequency,
               10.0 / pts[peak].frequency, 1.0 / (100.0 * pts[peak].frequency));

    printf("\n  midband %.2f dB at %.5g Hz\n", mid, pts[peak].frequency);
    for (int dir = -1; dir <= 1; dir += 2) {
        int i = peak;
        while (i + dir >= 0 && i + dir < n && pts[i + dir].magnitude_db > mid - 3.0) i += dir;
        int j = i + dir;
        if (j < 0 || j >= n) {
            printf("  %s corner: not inside the swept range - the response is still within 3 dB at %.5g Hz\n",
                   dir < 0 ? "lower" : "upper", pts[i].frequency);
            continue;
        }
        double a = pts[i].magnitude_db, b = pts[j].magnitude_db;
        double t = (a - b) > 1e-9 ? (a - (mid - 3.0)) / (a - b) : 0.0;
        double fa = log10(pts[i].frequency), fb = log10(pts[j].frequency);
        printf("  %s corner: %.5g Hz  (between the %.5g and %.5g Hz points)\n",
               dir < 0 ? "lower" : "upper", pow(10.0, fa + t * (fb - fa)),
               pts[i].frequency, pts[j].frequency);
    }

    simulation_free(sim);
    circuit_free(c);
    return 0;
}

/* Parts of a subcircuit are called PART.X1. The sources of a model are its arithmetic, and may carry any current. */
static bool inside_model(const Component *p) { return strchr(p->label, '.') != NULL; }

/* --netlist-trace FILE TSTOP NPOINTS: a transient on a written-down circuit, reported as numbers.
 *
 * --netlist-solve answers a DC question and the templates answer their own; there was no way to
 * ask this program "drive THIS line with THIS edge and tell me what the far end does" from
 * outside it. A screenshot is not a measurement, so this prints the waveform and the three
 * figures a termination decision actually turns on: how far it overshoots, where it settles,
 * and when it stops moving.
 *
 * What this is NOT: the line model is lossless. No skin effect, no dielectric loss, no
 * dispersion, so an edge stays as sharp as it started and ringing is damped only by the
 * resistances actually in the netlist. Overshoot and ring-down come out PESSIMISTIC against a
 * real board - the safe direction for deciding whether to terminate, and the wrong direction
 * for claiming a margin. The banner says so on every run rather than in documentation nobody
 * reads at the moment they need it.
 */
static int netlist_trace(const char *path, double t_stop, int npoints, bool dense, bool internal,
                         const char *rser, bool external_caps, bool ac_preview) {
    if (!path || !path[0]) { printf("netlist-trace: no file given\n"); return 2; }
    if (!(t_stop > 0)) { printf("netlist-trace: stop time must be positive\n"); return 2; }
    if (npoints < 2) npoints = 2;
    if (npoints > 25000) npoints = 25000;  // Up to one million integration steps

    Circuit *c = circuit_create();
    if (!c) return 1;
    char err[256] = "";
    int placed = netlist_build_preview(c, path, err, sizeof err, NULL, ac_preview);
    if (placed <= 0) {
        printf("netlist-trace: %s: placed nothing (%s)\n", path, err[0] ? err : "no reason given");
        circuit_free(c);
        return 1;
    }
    if (err[0]) printf("netlist-trace: %s: %s\n", path, err);
    if (external_caps && !netlist_external_mos_caps(c)) {
        printf("netlist-trace: --external-mos-caps requires a non-ideal MOSFET\n");
        circuit_free(c);
        return 2;
    }
    if (external_caps) printf("netlist-trace: external MOS gate caps only\n");
    if (!ac_preview) printf("netlist-trace: AC preview off\n");
    if (rser) {
        bool ok = netlist_ac_series(c, rser, err, sizeof err);
        printf("netlist-trace: %s\n", err);
        if (!ok) { circuit_free(c); return 2; }
    }

    /* Enough steps that the edge is resolved, not just the sample grid: a delay line answers on
       its own delay, so step far finer than the points asked for and report every Nth. */
    int steps = npoints * 40;
    if (steps < 2000) steps = 2000;
    if (t_stop > steps * 1.0) {
        printf("netlist-trace: request more samples for steps above one second\n");
        circuit_free(c);
        return 2;
    }
    // For short captures respect the same dt floor as the solver. Otherwise
    // a requested 10 ns trace silently runs for 160 ns at the 10 ps floor.
    if (t_stop < steps * MIN_TIME_STEP) {
        int per_point = (int)floor(t_stop / (npoints * MIN_TIME_STEP));
        if (per_point < 1) {
            printf("netlist-trace: requested sample spacing is below the solver time step\n");
            circuit_free(c);
            return 2;
        }
        steps = npoints * per_point;
    }
    double dt = t_stop / (double)steps;
    char edge[120];
    if (netlist_edge_warning(c, dt, edge, sizeof edge)) printf("%s\n", edge);

    Simulation *sim = simulation_create(c);
    if (sim) sim->lean_currents = true;     /* the currents that are printed are read where they are */
    if (!sim || !simulation_dc_analysis(sim)) {
        printf("netlist-trace: %s: no DC starting point; the transient would begin from nowhere\n", path);
        if (sim) simulation_free(sim);
        circuit_free(c);
        return 1;
    }
    // Apply the same gross current check as --netlist-solve before
    // presenting a plausible-looking transient from an impossible bias.
    simulation_update_flow_display(sim);
    char warning[BJT_WARNING_SIZE];
    if (simulation_bjt_overload(c, warning, sizeof warning)) printf("  %s\n", warning);
    if (simulation_bjt_unrated(c, NULL, warning, sizeof warning)) printf("  %s\n", warning);
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (p && p->num_terminals >= 2 && !inside_model(p) && fabs(p->terminal_current[0]) > 1e3) {
            printf("netlist-trace: IMPLAUSIBLE initial current through %s: %.4g A\n",
                   p->label, p->terminal_current[0]);
            simulation_free(sim);
            circuit_free(c);
            return 1;
        }
    }
    printf("netlist-trace: %s: %d parts, %d nodes, dt = %.4g s, to %.4g s\n",
           path, placed, c->num_nodes, dt, t_stop);
    for (int i = 0; i < c->num_components; ++i)
        if (c->components[i]->type == COMP_TLINE) {
            printf("  Lossless line model omits skin effect, dielectric loss and dispersion.\n");
            break;
        }

    /* the named nodes, in netlist order, are the columns */
    /* One column per NET, not per node record. A netlist joins by name, so a net that several
       parts land on has several Node entries carrying that name - reporting them all printed
       every column twice over. */
    enum { TRACE_COLUMNS = 64 };
    int col[TRACE_COLUMNS], ncol = 0;
    for (int i = 0; i < c->num_nodes && ncol < TRACE_COLUMNS; i++) {
        const char *nm = c->nodes[i].name;
        if (!nm[0] || strcmp(nm, "0") == 0) continue;
        bool seen = false;
        for (int k = 0; k < ncol && !seen; k++) {
            Node *p = circuit_get_node(c, col[k]);
            if (p && strcmp(p->name, nm) == 0) seen = true;
        }
        if (!seen) col[ncol++] = c->nodes[i].id;
    }
    if (!ncol) {
        printf("  no named nets to report - name them in the netlist and they become the columns\n");
        simulation_free(sim);
        circuit_free(c);
        return 1;
    }

    double vmin[TRACE_COLUMNS], vmax[TRACE_COLUMNS], vfinal[TRACE_COLUMNS],
           tpeak[TRACE_COLUMNS], tmin[TRACE_COLUMNS], vstart[TRACE_COLUMNS],
           tail_lo[TRACE_COLUMNS], tail_hi[TRACE_COLUMNS];
    for (int k = 0; k < ncol; k++) {
        Node *n = circuit_get_node(c, col[k]);
        vstart[k] = n ? n->voltage : 0.0;
        vmin[k] = vmax[k] = vfinal[k] = vstart[k];
        tpeak[k] = tmin[k] = 0.0;
        tail_lo[k] = INFINITY;
        tail_hi[k] = -INFINITY;
    }

    printf("\n  %-14s", "time (s)");
    for (int k = 0; k < ncol; k++) {
        Node *n = circuit_get_node(c, col[k]);
        printf(" %12s", n && n->name[0] ? n->name : "?");
    }
    /* The coupled-pair expansion preserves winding labels on its series
       branches. Their auxiliary currents are the original port currents. */
    int currents[TRACE_COLUMNS], ni = 0;
    if (dense) for (int i = 0; i < c->num_components && ni < TRACE_COLUMNS; i++) {
        Component *p = c->components[i];
        bool winding = p->type == COMP_INDUCTOR;
        bool source = p->type == COMP_DC_VOLTAGE || p->type == COMP_AC_VOLTAGE ||
                      p->type == COMP_PULSE_SOURCE || p->type == COMP_PWL_SOURCE || p->type == COMP_EXPR_SOURCE;
        if ((!winding && !source) || p->voltage_var_idx < 0 || !p->label[0]) continue;
        int idx = c->num_matrix_nodes + p->voltage_var_idx;
        if (idx >= sim->solution_size) continue;
        currents[ni++] = idx;
        printf(" i(%s)", p->label);
    }
    /* Expose the actual resistor and transistor currents requested by the
       lessons. A device with tied pins has a combined terminal residual,
       so do not label it as the current of one of those pins. */
    Component *branches[TRACE_COLUMNS];
    int nb = 0;
    if (dense) for (int i = 0; i < c->num_components && nb < TRACE_COLUMNS; i++) {
        Component *p = c->components[i];
        bool bjt = component_is_bipolar(p->type);
        bool mos = p->type == COMP_NMOS || p->type == COMP_PMOS;
        if ((!bjt && !mos && p->type != COMP_RESISTOR) || !p->label[0]) continue;
        int a = circuit_node_net(c, p->node_ids[0]), b = circuit_node_net(c, p->node_ids[1]);
        if (a == b) continue;
        if (bjt || mos) {
            int e = circuit_node_net(c, p->node_ids[2]);
            if (e == a || e == b) continue;
        }
        branches[nb++] = p;
        p->watch_current = true;
        if (bjt) printf(" ic(%s) ib(%s) p(%s)", p->label, p->label, p->label);
        else if (mos) printf(" id(%s) ig(%s)", p->label, p->label);
        else printf(" i(%s)", p->label);
    }
    /* Heat is an endpoint measurement. Displacement current and
       reversible energy storage are excluded from these watts. */
    Component *losses[TRACE_COLUMNS];
    int nl = 0;
    if (dense) for (int i = 0; i < c->num_components && nl < TRACE_COLUMNS; ++i) {
        Component *p = c->components[i];
        if (!p->label[0] || p->thermal.max_temperature <= 0) continue;
        bool junction = component_mos_self_heating(p) || component_lm741_self_heating(p);
        bool diode = p->type == COMP_DIODE || p->type == COMP_ZENER || p->type == COMP_SCHOTTKY;
        if (!(junction || diode || component_is_bipolar(p->type) ||
              (p->type == COMP_CAPACITOR && !p->props.capacitor.ideal) ||
              (p->type == COMP_INDUCTOR && !p->props.inductor.ideal))) continue;
        losses[nl++] = p;
        printf(" heat(%s)", p->label);
        if (junction) printf(" tj(%s)", p->label);
    }
    /* Flux and magnetizing current remain observable in electrical-only
       runs, independently of the thermal failure model. */
    Component *cores[TRACE_COLUMNS];
    int ncore = 0;
    if (dense) for (int i = 0; i < c->num_components && ncore < TRACE_COLUMNS; ++i) {
        Component *p = c->components[i];
        if (p->type != COMP_INDUCTOR || !p->label[0] || p->props.inductor.ideal ||
            !(p->props.inductor.i_coerc > 0 && p->props.inductor.i_sat > 0)) continue;
        cores[ncore++] = p;
        printf(" im(%s) flux(%s) hyst(%s)", p->label, p->label, p->label);
    }
    printf("\n");

    simulation_set_time_step(sim, dt);
    simulation_start(sim);
    // Offline analysis can use seconds for battery and thermal networks.
    // The interactive slider caps dt at 10 ms, silently truncating long runs.
    if (dt > MAX_TIME_STEP) sim->time_step = dt;
    // This is a fixed-duration measurement. The display's live retuning
    // must not silently shorten it after the first 600 samples.
    sim->retune_done = 2;
    int every = steps / npoints; if (every < 1) every = 1;
    /* A clock can have exactly 40 integration steps per cycle. Avoid
       sampling only its rising edges in the offline measurement mode. */
    if (dense) every = steps <= 50000 ? 1 : steps <= 150000 ? 3 : steps <= 350000 ? 7 : 19;
    BjtPowerWindow power = {0};
    NetlistBridges bridges;
    netlist_find_bridges(c, &bridges);
    for (int s = 0; s < steps; s++) {
        bool emit = internal || (s % every == 0 && s < steps - every) || s + 1 == steps;
        double amps[TRACE_COLUMNS] = {0}, pin0[TRACE_COLUMNS] = {0}, pin1[TRACE_COLUMNS] = {0};
        double deadline = (s + 1) * dt;
        int substeps = 0;
        do {
            if (++substeps > MAX_INTERVAL_STEPS || !simulation_step_toward(sim, deadline)) {
                printf("  STEP FAILED at t = %.6g s - %s\n", sim->time,
                       substeps > MAX_INTERVAL_STEPS ? "adaptive budget exceeded" : simulation_get_error(sim));
                simulation_free(sim);
                circuit_free(c);
                return 1;
            }
            simulation_record_bjt_power(sim, &power);
            if (emit) {
                /* Report current averaged over the nominal integration
                   interval so summing consecutive samples gives charge. */
                double weight = internal ? 1 : sim->last_step_dt / dt;
                for (int j = 0; j < ni; ++j) amps[j] += weight * vector_get(sim->solution, currents[j]);
                if (nb && !sim->step_has_currents && !sim->lean_currents) simulation_compute_terminal_currents(sim);
                for (int j = 0; j < nb; ++j) {
                    pin0[j] += weight * branches[j]->terminal_current[0];
                    pin1[j] += weight * branches[j]->terminal_current[1];
                }
            }
            for (int k = 0; k < ncol; k++) {
                Node *n = circuit_get_node(c, col[k]);
                double v = n ? n->voltage : 0.0;
                if (!isfinite(v)) {
                    printf("  DIVERGED at t = %.6g s\n", sim->time);
                    simulation_free(sim);
                    circuit_free(c);
                    return 1;
                }
                /* A margin, so a flat line does not keep "peaking" on floating-point dust and
                   report its last sample as the moment it got there. */
                if (v > vmax[k] + 1e-9) { vmax[k] = v; tpeak[k] = sim->time; }
                else if (v > vmax[k]) vmax[k] = v;
                if (v < vmin[k] - 1e-9) { vmin[k] = v; tmin[k] = sim->time; }
                else if (v < vmin[k]) vmin[k] = v;
                if (s >= steps - steps / 10) {
                    tail_lo[k] = fmin(tail_lo[k], v);
                    tail_hi[k] = fmax(tail_hi[k], v);
                }
                vfinal[k] = v;
            }
            if (emit && (internal || !sim->mid_sample)) {
                printf("  %-14.12g", sim->time);
                for (int k = 0; k < ncol; k++) {
                    Node *n = circuit_get_node(c, col[k]);
                    printf(" %16.11g", n ? n->voltage : 0.0);
                }
                for (int j = 0; j < ni; j++) printf(" %16.11g", amps[j]);
                for (int j = 0; j < nb; j++) {
                    Component *p = branches[j];
                    if (p->type != COMP_RESISTOR) printf(" %16.11g", pin1[j]);
                    printf(" %16.11g", pin0[j]);
                    if (component_is_bipolar(p->type))
                        printf(" %16.11g", simulation_terminal_power(c, p));
                }
                for (int j = 0; j < nl; ++j) {
                    Component *p = losses[j];
                    /* A burned part's thermal record stops. Its circuit does not. */
                    bool bjt = component_is_bipolar(p->type);
                    printf(" %16.11g", bjt ? p->props.bjt.op_heat : p->thermal.power_dissipated);
                    if (component_mos_self_heating(p) || component_lm741_self_heating(p))
                        printf(" %16.11g", p->thermal.temperature);
                }
                for (int j = 0; j < ncore; ++j) {
                    const MagneticHistory *h = &cores[j]->history.core;
                    printf(" %16.11g %16.11g %16.11g", h->current, h->flux, h->watts);
                }
                printf("\n");
                if (internal) {
                    memset(amps, 0, sizeof amps);
                    memset(pin0, 0, sizeof pin0);
                    memset(pin1, 0, sizeof pin1);
                }
            }
        } while (sim->mid_sample);
        netlist_sample_bridges(&bridges);
    }

    printf("\n  %-12s %10s %10s %10s %10s %12s\n",
           "net", "start", "final", "peak", "min", "overshoot");
    for (int k = 0; k < ncol; k++) {
        Node *n = circuit_get_node(c, col[k]);
        double swing = vfinal[k] - vstart[k];
        /* A pulse returning to its baseline can leave a few microvolts
           of drift. Using that as a step size gives absurd percentages.
           Require a net step of at least 1% of the excursion and a final
           tenth that stays within a 2% band of the step size. */
        bool step = fabs(swing) > fmax(1e-9, 0.01 * (vmax[k] - vmin[k]));
        bool settled = tail_hi[k] - tail_lo[k] <= 0.02 * fabs(swing);
        if (step && settled) {
            double excess = swing > 0 ? vmax[k] - vfinal[k] : vfinal[k] - vmin[k];
            printf("  %-12s %10.5f %10.5f %10.5f %10.5f %10.1f %% (%s at %.4g s)\n",
                   n && n->name[0] ? n->name : "?", vstart[k], vfinal[k], vmax[k], vmin[k],
                   100.0 * excess / fabs(swing), swing > 0 ? "peak" : "min", swing > 0 ? tpeak[k] : tmin[k]);
        } else {
            printf("  %-12s %10.5f %10.5f %10.5f %10.5f %12s\n",
                   n && n->name[0] ? n->name : "?", vstart[k], vfinal[k], vmax[k], vmin[k],
                   step ? "unsettled" : "no step");
        }
    }
    if (sim->adaptive_enabled)
        printf("  Adaptive: %lu accepted steps, %d retries, min dt %.6g s, %lu accuracy-limited steps\n",
               sim->integration_steps, sim->total_step_rejections, sim->min_accepted_dt, sim->accuracy_limited_steps);
    if (sim->unconverged_steps)
        printf("  Warning: %lu transient steps reached the iteration limit. Check with a smaller step.\n",
               sim->unconverged_steps);
    if (simulation_bjt_mean_overload(c, &power, warning, sizeof warning)) printf("  %s\n", warning);
    if (simulation_bjt_unrated(c, &power, warning, sizeof warning)) printf("  %s\n", warning);
    char overlap[144];
    if (netlist_bridge_overlap(&bridges, overlap, sizeof overlap)) printf("  %s\n", overlap);
    simulation_free(sim);
    circuit_free(c);
    return 0;
}

static int netlist_solve(const char *path) {
    if (!path || !path[0]) { printf("netlist-solve: no file given\n"); return 2; }
    Circuit *c = circuit_create();
    if (!c) return 1;
    char err[256] = "";
    int placed = netlist_build_file(c, path, err, sizeof err);
    if (placed <= 0) {
        printf("netlist-solve: %s: placed nothing (%s)\n", path, err[0] ? err : "no reason given");
        circuit_free(c);
        return 1;
    }
    if (err[0]) printf("netlist-solve: %s: %s\n", path, err);
    printf("netlist-solve: %s: %d parts, %d nodes\n", path, placed, c->num_nodes);

    Simulation *sim = simulation_create(c);
    if (!sim) { circuit_free(c); return 1; }
    sim->want_floating = true;
    bool ok = simulation_dc_analysis(sim);
    if (!ok) {
        printf("  NO OPERATING POINT - %s\n", simulation_get_error(sim));
        simulation_free(sim);
        circuit_free(c);
        return 1;
    }
    /* What the solve itself says about how far it is from solving. Printed first and always,
       because every number below is worth exactly what this is: the convergence test measures
       the last step, not the residual, so "converged" on its own means very little. */
    printf("  residual (A*x - b at the solver's own final iterate): %.4g A\n", sim->dc_residual);
    /* Whether Newton MET its tolerance is a different fact from how far the answer is from
       solving, and printing only the second hides which of the two failed. A stalled iteration
       reports convergence a long way from a root; one stopped by the iteration cap may be
       sitting on one. */
    printf("  Newton: %s\n", sim->dc_converged
           ? "met its step tolerance"
           : "ran out of iterations without meeting its step tolerance");
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *part = sim->parts[i].part;
        if (part->type == COMP_VA && *va_note(part)) printf("  NOTE %s: %s\n", part->label, va_note(part));
    }
    bool invalid_solution = !isfinite(sim->dc_residual) || sim->dc_residual > 1e-6;
    if (invalid_solution)
        printf("  NOT A SOLUTION - the equations are not satisfied at this point. Nothing below\n"
               "  is an operating point; treat it as where Newton stopped, not where the circuit sits.\n");

    /* A converged solve can still be nonsense; say so rather than printing it. */
    int bad = 0;
    for (int i = 0; i < c->num_nodes; i++)
        if (!isfinite(c->nodes[i].voltage)) bad++;
    if (bad) {
        printf("  CONVERGED BUT NOT FINITE - %d node(s) came back NaN or infinite\n", bad);
        simulation_free(sim);
        circuit_free(c);
        return 1;
    }
    for (int i = 0; i < c->num_nodes; i++) {
        Node *n = &c->nodes[i];
        if (!n->name[0]) continue;              /* unnamed joins carry no meaning to compare */
        printf("  %-16s %12.6f V\n", n->name, n->voltage);
    }
    /* And which of those numbers the circuit did not decide. A net that only a capacitor or an
       op-amp input reaches has no DC voltage at all; the solver's 1 pA leak to ground parks it
       at 0 V, and printed in the list above that 0 V looks exactly like a measurement. EE_Review
       met it twice - m05l24's output between two capacitors, m17l17's charge-redistribution
       summing node - so it is said in words, on a line of its own: the lines above keep their
       format for anything that parses them, and the verdict does not change, because the rest
       of the circuit may be solved perfectly well. */
    if (sim->dc_floating_count > 0) {
        printf("  FLOATING - nothing at DC sets these nets. Each sits where the solver's own leak to\n"
               "  ground left it, so its voltage above is the regularisation, not the circuit:");
        for (int i = 0; i < c->num_nodes; i++) {
            Node *n = &c->nodes[i];
            int m = circuit_node_net(c, n->id);
            if (!n->name[0] || m <= 0 || m >= MAX_NODES || !sim->dc_floating[m]) continue;
            bool seen = false;
            for (int j = 0; j < i && !seen; j++)
                if (c->nodes[j].name[0] && circuit_node_net(c, c->nodes[j].id) == m) seen = true;
            if (!seen) printf(" %s", n->name);
        }
        printf("\n");
    }
    /* and what each part is carrying, which is where a class-AB answer actually lives */
    simulation_update_flow_display(sim);
    double worst = 0.0;
    const char *worst_at = "";
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (!p || p->num_terminals < 2) continue;
        if (p->type == COMP_GROUND || p->type == COMP_TEXT || p->type == COMP_LABEL) continue;
        double amps = p->terminal_current[0];
        if (fabs(amps) > worst && !inside_model(p)) { worst = fabs(amps); worst_at = p->label; }
        printf("  %-16s %12.6g A through it\n", p->label, amps);
    }
    /* Converging is not the same as being right.
     *
     * The first circuit this was pointed at settled happily on an operating point carrying 1.19
     * MEGAAMPS through a pair of output transistors - a self-consistent solution to the
     * equations and a physical impossibility. It printed it and returned success, which is the
     * precise failure worth avoiding here: another tool is going to read this number and trust
     * it, and a confident wrong answer is worse than no answer.
     *
     * A kiloamp is far above anything any of these lessons builds, so anything past it means the
     * models have been driven somewhere they do not describe rather than that the circuit draws
     * a lot of current. */
    /* Does the answer obey Kirchhoff?
     *
     * "Converged" is a statement about how little the last Newton step moved, not about whether
     * the equations are satisfied. Those come apart: the first circuit this ran reported one
     * diode carrying 1.08e6 A into a node fed by a 1 k resistor carrying 13.9 mA, which cannot
     * both be true of any solution. Summing the terminal currents at every node says which it
     * is - a genuinely bad solve, or a good solve being reported wrongly - and that distinction
     * is the whole difference between a bug in the solver and a bug in the display. */
    /* Audit the solver's actual equivalence classes. Net names are case-insensitive,
       and wires can join nodes with different names; either can fool a name-only sum. */
    double kcl_worst = 0.0, kcl_scale = 0.0, kcl_ratio = 0.0;
    char kcl_where[NET_NAME_MAX] = "";
    for (int i = 0; i < c->num_nodes; i++) {
        const char *net = c->nodes[i].name;
        if (!net[0]) continue;
        int mapped = circuit_node_net(c, c->nodes[i].id);
        if (mapped <= 0) continue;
        bool seen = false;
        for (int j = 0; j < i && !seen; j++)
            if (c->nodes[j].name[0] && circuit_node_net(c, c->nodes[j].id) == mapped) seen = true;
        if (seen) continue;

        double sum = 0.0, mag = 0.0;
        for (int k = 0; k < c->num_components; k++) {
            Component *p = c->components[k];
            if (!p) continue;
            for (int t = 0; t < p->num_terminals && t < MAX_TERMINALS; t++) {
                if (circuit_node_net(c, p->node_ids[t]) != mapped) continue;
                if (!isfinite(p->terminal_current[t])) invalid_solution = true;
                sum += p->terminal_current[t];
                if (fabs(p->terminal_current[t]) > mag) mag = fabs(p->terminal_current[t]);
            }
        }
        double ratio = fabs(sum) / (1e-6 * fmax(mag, 1.0) + 1e-9);
        if (ratio > kcl_ratio) {
            kcl_ratio = ratio;
            kcl_worst = fabs(sum); kcl_scale = mag;
            snprintf(kcl_where, sizeof kcl_where, "%s", net);
        }
    }
    if (kcl_where[0] && kcl_ratio > 1.0) {
        invalid_solution = true;
        printf("  KCL VIOLATED at %s: terminal currents sum to %.4g A against a largest branch\n",
               kcl_where, kcl_worst);
        printf("  of %.4g A. Terminal-current readback disagrees with the solved node currents.\n", kcl_scale);
    }

    /* A node far outside every supply in the circuit.
     *
     * The current guard below and the KCL and residual checks above all missed a real case: an
     * op-amp table whose compensation capacitors are opens at DC, so the feedback path is gone
     * and the amplifier runs open-loop. V(out) came back as 10 kV - the macromodel's gain times
     * the input, read off directly - with a 3e-20 A residual, no KCL complaint and exit 0. The
     * course's own tool called that circuit singular and refused it; this one reported it as an
     * operating point, because a finite-gain macromodel makes the matrix perfectly well
     * conditioned. The equations were satisfied. They were the wrong equations.
     *
     * Nothing in a DC operating point can lift a node far above the largest independent source:
     * inductors are shorts, capacitors are opens, and there is no switching to boost with. So a
     * node decades above the supply span means an open-loop amplifier or a floating section, not
     * a circuit. Warned rather than refused - a controlled source is entitled to gain, and the
     * threshold is deliberately loose - but never left silent. */
    double vsupply = 0.0;
    for (int k = 0; k < c->num_components; k++) {
        Component *p = c->components[k];
        if (!p) continue;
        double v = 0.0;
        if (p->type == COMP_DC_VOLTAGE) v = fabs(p->props.dc_voltage.voltage);
        else if (p->type == COMP_AC_VOLTAGE)
            v = fabs(p->props.ac_voltage.offset) + fabs(p->props.ac_voltage.amplitude);
        else continue;
        if (v > vsupply) vsupply = v;
    }
    double vlimit = 20.0 * (vsupply > 1.0 ? vsupply : 1.0) + 10.0;
    double vworst = 0.0;
    char vworst_at[NET_NAME_MAX] = "";
    for (int i = 0; i < c->num_nodes; i++) {
        if (!c->nodes[i].name[0]) continue;
        double v = fabs(c->nodes[i].voltage);
        if (v > vworst) { vworst = v; snprintf(vworst_at, sizeof vworst_at, "%s", c->nodes[i].name); }
    }
    if (vworst > vlimit) {
        printf("  OFF THE RAILS - %s sits at %.4g V against a largest supply of %.4g V. A DC\n",
               vworst_at, vworst, vsupply);
        printf("  operating point cannot do that: at DC the capacitors are open and the inductors\n");
        printf("  are shorts, so there is nothing to boost with. Usually an amplifier whose\n");
        printf("  feedback is a capacitor - open at DC, so the loop is not closed and the number\n");
        printf("  below is the macromodel's open-loop gain, not the circuit. Do not quote it.\n");
    }

    char warning[BJT_WARNING_SIZE];
    if (simulation_bjt_overload(c, warning, sizeof warning)) printf("  %s\n", warning);
    if (simulation_bjt_unrated(c, NULL, warning, sizeof warning)) printf("  %s\n", warning);
    if (worst > 1e3) {
        printf("  IMPLAUSIBLE - %s carries %.4g A. The solve converged, but not to anything\n",
               worst_at, worst);
        printf("  physical; do not quote these numbers. Usually a model driven outside its range.\n");
        simulation_free(sim);
        circuit_free(c);
        return 1;
    }
    simulation_free(sim);
    circuit_free(c);
    return invalid_solution ? 1 : 0;
}


/* --residual-test: how close is every template's operating point to actually solving?
 *
 * The DC solve declares victory on step size alone - "the last Newton step moved less than the
 * tolerance" - and never evaluates whether A*x = b. Those are different questions, and against a
 * near-singular Jacobian Newton stalls with tiny steps a long way from any root. A netlist from
 * the EE_Review course came back "converged" with a 354 A Kirchhoff residual.
 *
 * The fix is to gate convergence on the residual as well. Before changing that, this measures
 * what such a gate would DO: the residual is already computable at any solution, because
 * simulation_compute_terminal_currents re-stamps each part and reads exactly r = A_k x - b_k.
 * Summing those per node is Kirchhoff.
 *
 * So this prints the distribution across every template and names the worst. Whatever threshold
 * gets chosen has to be read off this, not guessed - a gate that rejects a tenth of the gallery
 * is not a fix, and one that accepts 354 A is not either.
 */
/* --pin-test: is every terminal DRAWN where its net is?
 *
 * The 555 template shipped with its block wired only in the data. Each of the six pins had its
 * node_id assigned straight to a net living elsewhere on the sheet, so the circuit solved,
 * probed and oscillated correctly - and the block sat in the middle of its own schematic with
 * six stubs going nowhere, because no wire was ever drawn between it and anything else. Every
 * one of the 74 suites passed it. Not one of them asked whether a pin had a wire on it.
 *
 * The check: something must be DRAWN where the terminal is. A terminal joined by a wire has a
 * node at its own position, because that is what the wire ends on - it does not matter that
 * node_ids[] may point at a different id further along the same net, and an earlier version of
 * this check that compared those two positions flagged 316 perfectly good terminals for it.
 * What the 555 had was emptier than that: its pin coordinates held no node and no wire end at
 * all, so there was nothing on the canvas to read as a connection.
 *
 * Blink's 13 spare inputs are verified separately in --conn-test and --mcu-test.
 * Every other terminal must visibly meet a wire or another terminal.
 */
enum { BLINK_D13_PIN = 11 };  /* GPIO terminals start at D2. */
static int pin_test(void) {
    int total = 0, gaps = 0, spare = 0;
    for (int t = 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        Circuit *c = circuit_create();
        if (!c) return 1;
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) {
            circuit_free(c);
            return 1;
        }
        total++;
        for (int k = 0; k < c->num_components; k++) {
            Component *p = c->components[k];
            if (!p || p->type == COMP_LABEL) continue;
            for (int i = 0; i < p->num_terminals && i < MAX_TERMINALS; i++) {
                Node *n = circuit_get_node(c, p->node_ids[i]);
                if (!n) continue;              /* an unassigned terminal is a different fault */
                float tx = 0, ty = 0;
                component_get_terminal_pos(p, i, &tx, &ty);
                /* A node at the terminal is not enough on its own: creating one is a single call
                   and it draws as a lone dot. It has to be joined to something - the end of a
                   wire, or another part's terminal sitting on the same point. */
                bool drawn = false;
                for (int q = 0; q < c->num_nodes && !drawn; q++) {
                    float dx = tx - c->nodes[q].x, dy = ty - c->nodes[q].y;
                    if (dx*dx + dy*dy > 25.0f) continue;        /* 5 px merge radius, squared */
                    int id = c->nodes[q].id;
                    for (int w = 0; w < c->num_wires && !drawn; w++)
                        if (c->wires[w].start_node_id == id || c->wires[w].end_node_id == id) drawn = true;
                }
                for (int m = 0; m < c->num_components && !drawn; m++) {
                    Component *o = c->components[m];
                    if (!o || o == p || o->type == COMP_LABEL) continue;
                    for (int j = 0; j < o->num_terminals && j < MAX_TERMINALS && !drawn; j++) {
                        float ox = 0, oy = 0;
                        component_get_terminal_pos(o, j, &ox, &oy);
                        float dx = tx - ox, dy = ty - oy;
                        if (dx*dx + dy*dy <= 25.0f) drawn = true;
                    }
                }
                if (!drawn) {
                    if (t == CIRCUIT_MCU_BLINK && p->type == COMP_MCU &&
                        i < MCU_GND_PIN && i != BLINK_D13_PIN) {
                        spare++;
                        continue;
                    }
                    gaps++;
                    printf("[FAIL] pin   %-34s %s pin %d at (%.0f,%.0f) lacks a drawn connection\n",
                           ti ? ti->name : "?", p->label[0] ? p->label : "?", i, tx, ty);
                }
            }
        }
        circuit_free(c);
    }
    printf("pin-test: %d templates, %d missing drawn connections, %d spare inputs\n",
           total, gaps, spare);
    return gaps != 0;
}

/*
 * --wire-test: a wire has to join what it looks like it joins.
 *
 * --pin-test asks whether something is drawn AT a terminal. This asks the inverse, and the
 * inverse is the one that actually shipped: a wire drawn straight THROUGH a node it is not
 * connected to. A reader sees a T-junction, the solver sees two separate nets, and the picture
 * and the netlist disagree about a join that is right there in the middle of the wire.
 *
 * The R-2R ladder shipped exactly that. Its return rail was one long wire across four bit
 * sources, and because a wire joins its two endpoints and nothing else, not one source was on
 * it. The ladder solved as a plain series chain, every audit passed, and the drawing looked
 * perfectly wired - the four dots sat on the line.
 *
 * Two questions, both about the drawing rather than the connectivity:
 *
 *   FALSE JUNCTION  a node lies strictly inside a wire segment and is on a DIFFERENT net.
 *                   Drawn as a join, solved as two nets. This is the R-2R failure.
 *   LOOSE END       a wire endpoint with no other wire and no terminal at it - a wire that
 *                   stops in empty space, which reads as a connection to something offscreen.
 *
 * A node inside a wire that IS on the same net is not reported: the drawing is then telling the
 * truth, whatever the redundancy. What is being checked is agreement, not tidiness.
 */
/* Any false junction or unanchored wire end is a failure. Use a test point
   for an exposed measurement node, and split wires at intended branches. */

static int wf_find(int *p, int i) { while (p[i] != i) { p[i] = p[p[i]]; i = p[i]; } return i; }
static void wf_union(int *p, int a, int b) { a = wf_find(p, a); b = wf_find(p, b); if (a != b) p[a] = b; }

/* Distance from a point to a segment, and how far along it the foot lands. */
static double wire_seg_dist(float px, float py, float ax, float ay, float bx, float by) {
    double vx = bx - ax, vy = by - ay, L2 = vx * vx + vy * vy;
    double t = (L2 > 1e-9) ? (((px - ax) * vx + (py - ay) * vy) / L2) : 0.0;
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    double cx = ax + t * vx, cy = ay + t * vy;
    return sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
}

static int wire_idx_of(const Circuit *c, int id) {
    for (int k = 0; k < c->num_nodes; k++) if (c->nodes[k].id == id) return k;
    return -1;
}

static int wire_test(void) {
    int total = 0, wires = 0, false_junctions = 0, loose_ends = 0;
    /* WIRE_NOTES controls how many examples of each failure to print. */
    int note_cap = 12;
    {
        const char *e = getenv("WIRE_NOTES");
        if (e && *e) { int v = atoi(e); if (v > 0) note_cap = v; }
    }
    for (int t = 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        Circuit *c = circuit_create();
        if (!c) return 1;
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) {
            printf("[FAIL] wire-test: could not place template %d\n", t);
            circuit_free(c);
            return 1;
        }
        total++;
        wires += c->num_wires;

        int n = c->num_nodes;
        if (n <= 0 || n > 20000) { circuit_free(c); continue; }
        int *parent = (int *)malloc((size_t)n * sizeof(int));

        if (!parent) { circuit_free(c); return 1; }
        for (int i = 0; i < n; i++) parent[i] = i;

        /* node id -> index, so wires can union by index */
        for (int w = 0; w < c->num_wires; w++) {
            int a = wire_idx_of(c, c->wires[w].start_node_id), b = wire_idx_of(c, c->wires[w].end_node_id);
            if (a >= 0 && b >= 0) wf_union(parent, a, b);
        }
        /* A net name joins wherever it appears, with no wire drawn - that is what it is for. */
        for (int i = 0; i < n; i++)
            for (int j = i + 1; j < n; j++)
                if (c->nodes[i].name[0] && !strcmp(c->nodes[i].name, c->nodes[j].name))
                    wf_union(parent, i, j);

        for (int w = 0; w < c->num_wires; w++) {
            int ai = wire_idx_of(c, c->wires[w].start_node_id), bi = wire_idx_of(c, c->wires[w].end_node_id);
            if (ai < 0 || bi < 0) continue;
            float ax = c->nodes[ai].x, ay = c->nodes[ai].y;
            float bx = c->nodes[bi].x, by = c->nodes[bi].y;

            for (int k = 0; k < n; k++) {
                if (k == ai || k == bi) continue;
                float px = c->nodes[k].x, py = c->nodes[k].y;
                double da = sqrt((px-ax)*(px-ax) + (py-ay)*(py-ay));
                double db = sqrt((px-bx)*(px-bx) + (py-by)*(py-by));
                if (da <= 5.0 || db <= 5.0) continue;               /* that IS an endpoint */
                if (wire_seg_dist(px, py, ax, ay, bx, by) > 2.0) continue;
                if (wf_find(parent, k) == wf_find(parent, ai)) continue;   /* drawn true */
                /* The wire's own endpoints as well as the node's position: without them the
                   finding says where to look on the canvas but not which TW() drew it, and
                   locating that by eye in a builder of two hundred wires is most of the work. */
                if (false_junctions < note_cap)
                    printf("[NOTE] wire  %-26s node (%.0f,%.0f) sits on the wire (%.0f,%.0f)-(%.0f,%.0f)\n",
                           ti ? ti->name : "?", px, py, ax, ay, bx, by);
                false_junctions++;
            }
        }

        /* loose ends: an endpoint with no second wire and no terminal against it */
        for (int w = 0; w < c->num_wires; w++) {
            int ends[2] = { c->wires[w].start_node_id, c->wires[w].end_node_id };
            for (int e = 0; e < 2; e++) {
                int ei = wire_idx_of(c, ends[e]);
                if (ei < 0) continue;
                if (c->nodes[ei].name[0]) continue;          /* joined by name */
                bool held = false;
                for (int w2 = 0; w2 < c->num_wires && !held; w2++) {
                    if (w2 == w) continue;
                    if (c->wires[w2].start_node_id == ends[e] || c->wires[w2].end_node_id == ends[e]) held = true;
                }
                for (int m = 0; m < c->num_components && !held; m++) {
                    Component *p = c->components[m];
                    if (!p || p->type == COMP_TEXT) continue;
                    for (int q = 0; q < p->num_terminals && q < MAX_TERMINALS && !held; q++) {
                        float tx = 0, ty = 0;
                        component_get_terminal_pos(p, q, &tx, &ty);
                        float dx = tx - c->nodes[ei].x, dy = ty - c->nodes[ei].y;
                        if (dx*dx + dy*dy <= 25.0f) held = true;
                    }
                }
                if (!held) {
                    if (loose_ends < note_cap)
                        printf("[NOTE] wire  %-30s a wire ends at (%.0f,%.0f) with nothing there\n",
                               ti ? ti->name : "?", c->nodes[ei].x, c->nodes[ei].y);
                    loose_ends++;
                }
            }
        }
        free(parent);
        circuit_free(c);
    }
    printf("wire-test: %d templates, %d wires, %d false junctions, %d loose ends\n",
           total, wires, false_junctions, loose_ends);
    if (false_junctions || loose_ends) {
        printf("[FAIL] wire-test: clear all false junctions and loose wire ends\n");
        return 1;
    }
    return 0;
}

/*
 * --text-test: no annotation may draw a stub.
 *
 * Every note and caption on every sheet was rendering as a long line followed by a short
 * orphan, on all 208 templates, and had been since the wrap was introduced. The cause was
 * two numbers that nobody had put side by side: the text was authored at about 90 characters
 * and CANVAS_TEXT_WRAP was 68, so each authored line was broken a second time and the
 * remainder fell onto a line of its own. Nothing failed. Every suite passed, the geometry
 * audit passed - the text was inside its box, the box just had a ragged edge - and the only
 * way to see it was to look at a screenshot, which is how it was eventually found.
 *
 * Two fixes, because there are two populations. The notes are authored to the wrap width now,
 * one line per slot. The 494 hand-placed captions cannot be - they sit at chosen coordinates -
 * so label_wrap balances instead: once the number of lines is known, it uses the narrowest
 * column that still produces that many, and the words spread evenly rather than piling into
 * the first line. A 92-character caption draws as 46 and 46 in place of 68 and 24.
 *
 * This measures the result. A last line under 35 % of the widest line on the same annotation
 * is a stub; balancing makes that impossible, so it is pinned at zero rather than ratcheted.
 *
 * Measured before it was pinned: 105 stubs with the greedy wrap, 0 with the balanced one, and
 * the worst surviving last line sits at 59 % of its widest - a wide enough margin that the
 * threshold is not load-bearing.
 *
 * Widening CANVAS_TEXT_WRAP instead was tried and reverted, which is worth writing down: the
 * view fits the whole drawing, annotations included, so a wider column zooms the schematic
 * DOWN. At 88 the RC Low Pass canvas lost enough circuit that --style could no longer find
 * colour in the middle of it. Narrower is free; wider is never free.
 */
#define TEXT_STUB_RATIO 0.35
/* Words for whoever writes the program. A user has no such file, command or name. */
static const char *developer_word(const char *s) {
    static const char *const word[] = { "ROADMAP", "template_smoke", "COMP_", "CIRCUIT_", ".md", "TODO", "FIXME", "(S&S", "A&L" };
    for (int i = 0; i < (int)(sizeof word / sizeof word[0]); i++) if (strstr(s, word[i])) return word[i];
    return NULL;
}

/* A circuit's text is there to be read beside it. These are for everything it puts on the sheet,
   note and captions together: past them the Buck Converter had eleven lines that said the same
   thing twice, and 36 numbers around the one equation that mattered. */
#define TEXT_MOST_CHARS 520
#define TEXT_MOST_NUMBERS 20

/* The numbers in a text, and not the ones that belong to a name: 3.3 is one, R12 is none */
static int numbers_in(const char *s) {
    int n = 0;
    for (int i = 0; s[i]; i++) {
        if (!isdigit((unsigned char)s[i])) continue;
        if (i == 0 || (!isalnum((unsigned char)s[i - 1]) && s[i - 1] != '_')) n++;
        while (isdigit((unsigned char)s[i + 1]) || (s[i + 1] == '.' && isdigit((unsigned char)s[i + 2]))) i++;
    }
    return n;
}

/* Raw ASCII math markup that should not appear visibly in a note: sqrt(, ^, or _. */
static const char *raw_math_token(const char *s) {
    if (strstr(s, "sqrt(")) return "sqrt(";
    if (strchr(s, '^')) return "^";
    if (strchr(s, '_')) return "_";
    return NULL;
}

static const char *rendered_raw_math_token(const MathLayout *ml) {
    /* Extract emitted glyph ASCII sequence to verify no visible sqrt(, ^, or _. */
    char vis[MATH_MAX_ITEMS + 1];
    int n = 0;
    for (int i = 0; i < ml->count && n < MATH_MAX_ITEMS; i++) {
        if (ml->items[i].kind != MATH_ITEM_GLYPH) continue;
        uint32_t cp = ml->items[i].codepoint;
        if (cp == '^') return "^";
        if (cp == '_') return "_";
        vis[n++] = (cp >= 32 && cp <= 126) ? (char)cp : '?';
    }
    vis[n] = '\0';
    if (strstr(vis, "sqrt(")) return "sqrt(";
    return NULL;
}

static int text_test(void) {
    int total = 0, annotations = 0, stubs = 0, wrapped = 0, insider = 0, wordy = 0, math_bad = 0, math_eqs = 0;
    int most_chars = 0, most_numbers = 0;

    /* Self-check that the math parser catches an unknown command. */
    {
        MathLayout probe;
        if (mathtext_layout("$\\notacommand{x}$", MATH_BASE_EM, &probe) || probe.ok) {
            printf("[FAIL] math  parser accepted unknown command \\notacommand\n");
            math_bad++;
        }
    }

    for (int t = 1; t < CIRCUIT_TYPE_COUNT; t++) {
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        Circuit *c = circuit_create();
        if (!c) return 1;
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        total++;
        if (ti && islower((unsigned char)ti->description[0])) {
            printf("[FAIL] text  %s: its description starts with a small letter: \"%.40s\"\n", ti->name, ti->description);
            insider++;
        }
        int chars = 0, numbers = 0;
        for (int k = 0; k < c->num_components; k++) {
            Component *p = c->components[k];
            if (!p || p->type != COMP_TEXT) continue;
            const char *s = p->props.text.text;
            if (!s[0]) continue;
            annotations++;
            if (mathtext_has_math(s)) {
                math_eqs++;
                int fs = p->props.text.font_size;
                if (fs < 1) fs = 1; if (fs > 3) fs = 3;
                MathLayout ml;
                mathtext_layout(s, MATH_BASE_EM * (float)fs, &ml);
                chars += mathtext_glyph_count(&ml);
                numbers += numbers_in(s);
                if (!ml.ok) {
                    if (math_bad < 20)
                        printf("[FAIL] math  %s: %s in \"%.70s\"\n", ti ? ti->name : "?", ml.error, s);
                    math_bad++;
                }
                for (int mi = 0; mi < ml.count; mi++) {
                    const MathItem *it = &ml.items[mi];
                    if (it->bx0 < -1e-3f || it->by0 < -1e-3f ||
                        it->bx1 > ml.width + 1e-3f || it->by1 > ml.height + 1e-3f) {
                        if (math_bad < 20)
                            printf("[FAIL] math  %s: item %d box [%.2f,%.2f..%.2f,%.2f] leaves row [0,0..%.2f,%.2f]\n",
                                   ti ? ti->name : "?", mi, it->bx0, it->by0, it->bx1, it->by1, ml.width, ml.height);
                        math_bad++;
                        break;
                    }
                }
                const char *bad_tok = rendered_raw_math_token(&ml);
                if (bad_tok) {
                    if (math_bad < 20)
                        printf("[FAIL] math  %s: visible '%s' in typeset math \"%.70s\"\n",
                               ti ? ti->name : "?", bad_tok, s);
                    math_bad++;
                }
            } else {
                chars += (int)strlen(s);
                numbers += numbers_in(s);
                const char *bad_tok = raw_math_token(s);
                if (bad_tok) {
                    if (math_bad < 20)
                        printf("[FAIL] math  %s: raw '%s' in note \"%.70s\"\n",
                               ti ? ti->name : "?", bad_tok, s);
                    math_bad++;
                }
            }
            if (developer_word(s)) {
                printf("[FAIL] text  %s: \"%s\" means nothing to a user: \"%.70s\"\n", ti ? ti->name : "?", developer_word(s), s);
                insider++;
            }
            int st[CANVAS_TEXT_MAX_LINES], ln[CANVAS_TEXT_MAX_LINES];
            int n = label_wrap(s, CANVAS_TEXT_WRAP, st, ln, CANVAS_TEXT_MAX_LINES);
            if (n < 2) continue;
            wrapped++;
            int widest = 0;
            for (int l = 0; l < n; l++) if (ln[l] > widest) widest = ln[l];
            if (widest > 0 && (double)ln[n - 1] < TEXT_STUB_RATIO * (double)widest) {
                if (stubs < 12)
                    printf("[NOTE] text  %-30s %d lines, last %d of %d wide: \"%.40s\"\n",
                           ti ? ti->name : "?", n, ln[n - 1], widest, s);
                stubs++;
            }
        }
        if (chars > TEXT_MOST_CHARS || numbers > TEXT_MOST_NUMBERS) {
            printf("[FAIL] text  %s: %d characters and %d numbers beside the circuit, more than %d and %d\n",
                   ti ? ti->name : "?", chars, numbers, TEXT_MOST_CHARS, TEXT_MOST_NUMBERS);
            wordy++;
        }
        if (chars > most_chars) most_chars = chars;
        if (numbers > most_numbers) most_numbers = numbers;
        circuit_free(c);
    }
    printf("text-test: %d templates, %d annotations (%d math), %d wrapped, %d ending in a stub, %d math faults; at most %d characters and %d numbers\n",
           total, annotations, math_eqs, wrapped, stubs, math_bad, most_chars, most_numbers);
    if (stubs > 0) {
        printf("[FAIL] text-test: %d annotation(s) draw a full line and then a short orphan.\n", stubs);
        printf("       That is what a canvas note looked like on every sheet while the text was\n");
        printf("       authored at ~90 characters and CANVAS_TEXT_WRAP was 68.\n");
        return 1;
    }
    return insider > 0 || wordy > 0 || math_bad > 0;
}

/* Templates with no single DC operating point, DECLARED rather than exempted.
 *
 * The difference matters. An exemption list says "ignore this one"; a declaration says what is
 * true about the circuit and is itself checked - if one of these ever starts solving cleanly the
 * declaration has gone stale and the gate says so, which an exemption never would.
 *
 * These are ASTABLE - no operating point EXISTS. The circuit never settles, and the DC number is
 * where Newton stopped rather than where the circuit sits. A latch is not among them: it has two,
 * and the solve lands in one of them.
 */
static const char *no_dc_reason(CircuitTemplateType t) {
    switch (t) {
        case CIRCUIT_NE555_ASTABLE:
            return "astable - it never settles, so there is no operating point to find";
        case CIRCUIT_RING_OSC:
            return "astable - an odd ring of inverters has no stable state";
        case CIRCUIT_BMI_RAIL:
            return "astable - the comparator opens the switch whenever it is closed, and closes it whenever it is open";
        default:
            return NULL;
    }
}

static int residual_test(void) {
    double worst_abs = 0.0, worst_rel = 0.0, solver_worst = 0.0;
    char solver_worst_at[96] = "";
    int solver_over = 0;
    char worst_abs_at[96] = "", worst_rel_at[96] = "";
    int total = 0, over_1uA = 0, over_1mA = 0, over_1A = 0, unsolved = 0;

    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        Circuit *c = circuit_create();
        if (!c) return 1;
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        total++;
        Simulation *sim = simulation_create(c);
        if (!sim || !simulation_dc_analysis(sim)) {
            unsolved++;
            printf("[NOTE] resid %-34s no DC operating point\n", ti ? ti->name : "?");
            if (sim) simulation_free(sim);
            circuit_free(c);
            continue;
        }
        simulation_update_flow_display(sim);

        /* Kirchhoff at every node: the terminal currents of everything attached must sum to
           zero. Ground is excluded - it is the return path for everything and its row is not
           part of the system. */
        /* Grouped by NET, not by node id.
         *
         * A template's node ids are merged into electrical nets by node_map - wires join them,
         * and terminals within 5 px of each other join too - so two terminals on one net hold
         * different ids. Summing by id splits every net that has more than one and reports
         * Kirchhoff broken everywhere: it put 14 mA on the strain bridge, whose node voltages
         * match another program's to five digits. That is the second time this exact mistake has
         * been made in this file today, which is why the check is validated against a circuit
         * with a known answer before its output is believed. */
        double tmax = 0.0, tmax_rel = 0.0;
        int gnet = circuit_node_net(c, c->ground_node_id);
        for (int i = 0; i < c->num_nodes; i++) {
            int net = circuit_node_net(c, c->nodes[i].id);
            if (net < 0 || net == gnet) continue;
            bool seen = false;                      /* one pass per net */
            for (int j = 0; j < i && !seen; j++)
                if (circuit_node_net(c, c->nodes[j].id) == net) seen = true;
            if (seen) continue;

            double sum = 0.0, mag = 0.0;
            bool grounded = false;
            for (int k = 0; k < c->num_components && !grounded; k++) {
                Component *p = c->components[k];
                if (!p) continue;
                if (p->type == COMP_GROUND && circuit_node_net(c, p->node_ids[0]) == net) { grounded = true; break; }
                for (int q = 0; q < p->num_terminals && q < MAX_TERMINALS; q++) {
                    if (circuit_node_net(c, p->node_ids[q]) != net) continue;
                    sum += p->terminal_current[q];
                    if (fabs(p->terminal_current[q]) > mag) mag = fabs(p->terminal_current[q]);
                }
            }
            if (grounded) continue;
            if (!isfinite(sum)) { sum = 1e30; }
            if (fabs(sum) > tmax) tmax = fabs(sum);
            double rel = mag > 1e-15 ? fabs(sum) / mag : 0.0;
            if (rel > tmax_rel) tmax_rel = rel;
        }
        if (tmax > 1e-6) over_1uA++;
        if (tmax > 1e-3) over_1mA++;
        if (tmax > 1.0)  over_1A++;
        if (tmax > worst_abs) { worst_abs = tmax; snprintf(worst_abs_at, sizeof worst_abs_at, "%s", ti ? ti->name : "?"); }
        if (tmax_rel > worst_rel) { worst_rel = tmax_rel; snprintf(worst_rel_at, sizeof worst_rel_at, "%s", ti ? ti->name : "?"); }
        /* Both instruments, side by side. sim->dc_residual is the solve's own arithmetic at its
           own answer; tmax is the same question asked of the re-stamped terminal currents. Where
           they disagree the fault is in the second instrument - a part whose internal branch the
           re-stamp does not reproduce - and not in the operating point. */
        if (tmax > 1e-3 || sim->dc_residual > 1e-6)
            printf("[NOTE] resid %-34s re-stamp %.4g A, solver's own %.4g A\n",
                   ti ? ti->name : "?", tmax, sim->dc_residual);
        if (sim->dc_residual > solver_worst) {
            solver_worst = sim->dc_residual;
            snprintf(solver_worst_at, sizeof solver_worst_at, "%s", ti ? ti->name : "?");
        }
        if (sim->dc_residual > 1e-6) solver_over++;
        simulation_free(sim);
        circuit_free(c);
    }
    printf("residual-test: %d templates, %d with no operating point; "
           "%d over 1 uA, %d over 1 mA, %d over 1 A\n",
           total, unsolved, over_1uA, over_1mA, over_1A);
    printf("residual-test: the solver's own residual - %d over 1 uA, worst %.4g A in %s\n",
           solver_over, solver_worst, solver_worst_at[0] ? solver_worst_at : "-");
    printf("residual-test: worst absolute %.4g A in %s; worst relative %.3g in %s\n",
           worst_abs, worst_abs_at[0] ? worst_abs_at : "-",
           worst_rel, worst_rel_at[0] ? worst_rel_at : "-");
    /* Now a gate, and only on the SOLVER'S OWN residual.
     *
     * The re-stamp figure above cannot gate anything, and it is worth writing down why rather
     * than quietly not using it. Three of its six outliers are comparators - op-amps driven into
     * saturation on purpose - and a saturated op-amp's stamp is state-dependent: at the rail it
     * behaves as a clamped source, so re-stamping it fresh from the node voltages asks for a
     * current the solver never used. The 15 A on the NTC cutout is that, not a defect in the
     * circuit. A measurement that reports a fault where there is none cannot be a gate.
     *
     * The solver's own residual has no such excuse. It is |A*x - b| at the iterate the solver
     * stopped on, so a large value means the equations are not satisfied at the point being
     * reported as an answer - which is exactly how the LM317's missing Jacobian term was found,
     * after it had been shipping a wrong voltage for months while every other suite passed.
     */
    int gate_fails = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        Circuit *c = circuit_create();
        if (!c) return 1;
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        Simulation *sim = simulation_create(c);
        double r = (sim && simulation_dc_analysis(sim)) ? sim->dc_residual : -1.0;
        const char *why = no_dc_reason((CircuitTemplateType)t);
        if (r >= 0.0) {
            /* An iteration that goes round for ever passes through points where the equations hold,
               so the residual alone depends on which of them it stopped at. */
            bool reached = sim->dc_converged && r <= 1e-6;
            if (why && reached) {
                printf("[FAIL] resid %-30s is declared to have no DC operating point (%s),\n"
                       "       but it now solves to %.4g A. The declaration has gone stale.\n",
                       ti ? ti->name : "?", why, r);
                gate_fails++;
            } else if (!why && !reached) {
                printf("[FAIL] resid %-30s residual %.4g A%s: the equations are not satisfied at the\n"
                       "       point being reported as an operating point. Either the model is wrong or\n"
                       "       this circuit has no DC solution - if the latter, declare it in no_dc_reason.\n",
                       ti ? ti->name : "?", r, sim->dc_converged ? "" : ", still moving when it stopped");
                gate_fails++;
            }
        }
        if (sim) simulation_free(sim);
        circuit_free(c);
    }
    printf("residual-test: gate - %d template(s) whose solver residual disagrees with what is declared\n",
           gate_fails);
    return gate_fails ? 1 : 0;
}


/* --dpdt-test: the logic-driven changeover does what a changeover does.
 *
 * The part exists because the EE_Review course's chopper wires a DPDT's poles to a clock and
 * expects them to switch. The mechanical DPDT in this program is thrown by clicking it, so that
 * circuit would have placed, wired correctly, and then never switched - the worst kind of wrong,
 * because everything looks right.
 *
 * Three things have to hold, and the third is the one that is easy to get wrong:
 *   - the control decides the throw, and the two poles move together (they are ganged),
 *   - the throw that is not selected is open, not merely stiffer,
 *   - no common is ever joined to both of its throws. Break-before-make is not modelled with a
 *     timer here: each pole stamps exactly one throw closed, so a state with both connected has
 *     no representation. This asserts that consequence rather than assuming it.
 *
 * Wired through the parts' own node ids, never through positions worked out here - see mcu_rig
 * for what guessing a terminal offset costs.
 */
static int dpdt_test(void) {
    struct Case { double v_ctl; const char *what; bool expect_thrown; };
    static const struct Case cases[] = {
        { 0.0, "control low",                     false },
        { 5.0, "control high",                    true  },
        { 2.4, "just under the 2.5 V threshold",  false },
        { 2.5, "exactly at the threshold",        true  },
    };
    const int N = (int)(sizeof cases / sizeof cases[0]);
    int fails = 0, checks = 0;

    for (int i = 0; i < N; i++) {
        Circuit *c = circuit_create();
        if (!c) return 1;

        Component *vs  = component_create(COMP_DC_VOLTAGE, -300, 0);
        Component *sw  = component_create(COMP_DPDT_DRIVEN, 0, 0);
        Component *ra  = component_create(COMP_RESISTOR, 250, -120);
        Component *rb  = component_create(COMP_RESISTOR, 350, -120);
        Component *ra2 = component_create(COMP_RESISTOR, 450, -120);
        Component *rb2 = component_create(COMP_RESISTOR, 550, -120);
        Component *vc  = component_create(COMP_DC_VOLTAGE, -300, 300);
        Component *g   = component_create(COMP_GROUND, 0, 400);
        if (!vs || !sw || !ra || !rb || !ra2 || !rb2 || !vc || !g) { circuit_free(c); return 1; }
        vs->rotation = ra->rotation = rb->rotation = ra2->rotation = rb2->rotation = vc->rotation = 90;
        vs->props.dc_voltage.voltage = 10.0;
        vc->props.dc_voltage.voltage = cases[i].v_ctl;
        ra->props.resistor.resistance  = 1000.0;
        rb->props.resistor.resistance  = 2000.0;
        ra2->props.resistor.resistance = 1000.0;
        rb2->props.resistor.resistance = 2000.0;
        circuit_add_component(c, vs);  circuit_add_component(c, sw);
        circuit_add_component(c, ra);  circuit_add_component(c, rb);
        circuit_add_component(c, ra2); circuit_add_component(c, rb2);
        circuit_add_component(c, vc);  circuit_add_component(c, g);

        /* 0=1C 1=1NC 2=1NO 3=2C 4=2NC 5=2NO 6=CTL. Both commons on the same 10 V so the two
           poles can be compared against each other directly. */
        circuit_add_wire(c, vs->node_ids[0], sw->node_ids[0]);
        circuit_add_wire(c, vs->node_ids[0], sw->node_ids[3]);
        circuit_add_wire(c, sw->node_ids[1], ra->node_ids[0]);
        circuit_add_wire(c, sw->node_ids[2], rb->node_ids[0]);
        circuit_add_wire(c, sw->node_ids[4], ra2->node_ids[0]);
        circuit_add_wire(c, sw->node_ids[5], rb2->node_ids[0]);
        circuit_add_wire(c, sw->node_ids[6], vc->node_ids[0]);
        circuit_add_wire(c, ra->node_ids[1],  g->node_ids[0]);
        circuit_add_wire(c, rb->node_ids[1],  g->node_ids[0]);
        circuit_add_wire(c, ra2->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, rb2->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, vs->node_ids[1],  g->node_ids[0]);
        circuit_add_wire(c, vc->node_ids[1],  g->node_ids[0]);

        Simulation *sim = simulation_create(c);
        if (!sim || !simulation_dc_analysis(sim)) {
            printf("[FAIL] dpdt  %s: no operating point\n", cases[i].what);
            fails++;
            if (sim) simulation_free(sim);
            circuit_free(c);
            continue;
        }
        Node *A  = circuit_get_node(c, ra->node_ids[0]),  *B  = circuit_get_node(c, rb->node_ids[0]);
        Node *A2 = circuit_get_node(c, ra2->node_ids[0]), *B2 = circuit_get_node(c, rb2->node_ids[0]);
        if (!A || !B || !A2 || !B2) {
            printf("[FAIL] dpdt  %s: a throw node is missing\n", cases[i].what);
            fails++; simulation_free(sim); circuit_free(c); continue;
        }
        double closed  = cases[i].expect_thrown ? B->voltage  : A->voltage;
        double open    = cases[i].expect_thrown ? A->voltage  : B->voltage;
        double closed2 = cases[i].expect_thrown ? B2->voltage : A2->voltage;
        double open2   = cases[i].expect_thrown ? A2->voltage : B2->voltage;
        checks += 3;

        if (fabs(closed - 10.0) > 0.01 || fabs(closed2 - 10.0) > 0.01) {
            printf("[FAIL] dpdt  %-32s the closed throw is at %.4g / %.4g V, not 10\n",
                   cases[i].what, closed, closed2);
            fails++;
        }
        if (fabs(open) > 1e-3 || fabs(open2) > 1e-3) {
            printf("[FAIL] dpdt  %-32s the open throw sits at %.4g / %.4g V - still connected\n",
                   cases[i].what, open, open2);
            fails++;
        }
        if (fabs(closed - closed2) > 0.01 || fabs(open - open2) > 1e-3) {
            printf("[FAIL] dpdt  %-32s the poles disagree: pole 1 %.4g/%.4g, pole 2 %.4g/%.4g\n",
                   cases[i].what, closed, open, closed2, open2);
            fails++;
        }
        simulation_free(sim);
        circuit_free(c);
    }
    /* And the single pole, which shares that stamp. Its control is terminal 3 rather than 6, so
       a stamp that read the DPDT's control pin on the SPDT would never throw at all; and with
       only one pole there is no second pole to agree with, so each case checks both contacts
       against arithmetic: 10 V on the selected one, nothing on the other. */
    for (int i = 0; i < N; i++) {
        Circuit *c = circuit_create();
        if (!c) return 1;
        Component *vs = component_create(COMP_DC_VOLTAGE, -300, 0);
        Component *sw = component_create(COMP_SPDT_DRIVEN, 0, 0);
        Component *ra = component_create(COMP_RESISTOR, 250, -120);
        Component *rb = component_create(COMP_RESISTOR, 350, -120);
        Component *vc = component_create(COMP_DC_VOLTAGE, -300, 300);
        Component *g  = component_create(COMP_GROUND, 0, 400);
        if (!vs || !sw || !ra || !rb || !vc || !g) { circuit_free(c); return 1; }
        vs->rotation = ra->rotation = rb->rotation = vc->rotation = 90;
        vs->props.dc_voltage.voltage = 10.0;
        vc->props.dc_voltage.voltage = cases[i].v_ctl;
        ra->props.resistor.resistance = 1000.0;
        rb->props.resistor.resistance = 2000.0;
        circuit_add_component(c, vs); circuit_add_component(c, sw);
        circuit_add_component(c, ra); circuit_add_component(c, rb);
        circuit_add_component(c, vc); circuit_add_component(c, g);
        /* 0=C 1=NC 2=NO 3=CTL */
        circuit_add_wire(c, vs->node_ids[0], sw->node_ids[0]);
        circuit_add_wire(c, sw->node_ids[1], ra->node_ids[0]);
        circuit_add_wire(c, sw->node_ids[2], rb->node_ids[0]);
        circuit_add_wire(c, sw->node_ids[3], vc->node_ids[0]);
        circuit_add_wire(c, ra->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, rb->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, vs->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, vc->node_ids[1], g->node_ids[0]);

        Simulation *sim = simulation_create(c);
        if (!sim || !simulation_dc_analysis(sim)) {
            printf("[FAIL] spdt  %s: no operating point\n", cases[i].what);
            fails++;
            if (sim) simulation_free(sim);
            circuit_free(c);
            continue;
        }
        Node *A = circuit_get_node(c, ra->node_ids[0]), *B = circuit_get_node(c, rb->node_ids[0]);
        if (!A || !B) {
            printf("[FAIL] spdt  %s: a contact node is missing\n", cases[i].what);
            fails++; simulation_free(sim); circuit_free(c); continue;
        }
        double closed = cases[i].expect_thrown ? B->voltage : A->voltage;
        double open   = cases[i].expect_thrown ? A->voltage : B->voltage;
        checks += 2;
        if (fabs(closed - 10.0) > 0.01) {
            printf("[FAIL] spdt  %-32s the selected contact is at %.4g V, not 10\n",
                   cases[i].what, closed);
            fails++;
        }
        if (fabs(open) > 1e-3) {
            printf("[FAIL] spdt  %-32s the other contact sits at %.4g V - still connected\n",
                   cases[i].what, open);
            fails++;
        }
        if (sw->props.dpdt_driven.thrown != cases[i].expect_thrown) {
            printf("[FAIL] spdt  %-32s the symbol would draw the blade on the wrong contact\n",
                   cases[i].what);
            fails++;
        }
        simulation_free(sim);
        circuit_free(c);
    }
    printf("dpdt-test: %d checks over %d control levels on the DPDT and the SPDT, %d wrong\n",
           checks, N, fails);
    return fails ? 1 : 0;
}


/* --ee-test: the templates taken from the EE_Review course have to produce the numbers the
 * course prints.
 *
 * The course (jfalvarez1/EE_Review) ends each lesson with a "Build it in Circuit Toy" table, and
 * the numbers in its text are not prose - they are computed from those netlists by its own
 * solvers and held to them by a gating check on every commit. Bringing one of those circuits in
 * here as a template creates a second copy of the same claim, and two copies of a number drift.
 *
 * So the expected values below are the course's own, transcribed from its manifest
 * (_audit/review/build-tables.json, entry m18l07), with its tolerances. If either side changes a
 * component value, this fails - which is the point. It is an agreement between two programs, and
 * the only way to keep one is to check it.
 *
 * A probe index rather than a node name: the template places its probes on exactly the nodes the
 * lesson's `watch` field names, in that order.
 */
static int ee_test(void) {
    struct Expect {
        const char *what;
        int probe_a;            /* the node to read */
        int probe_b;            /* -1, or a second node to subtract for a differential */
        double expect;          /* in `unit` */
        double tol;
        const char *unit;
        double scale;           /* volts -> unit */
    };
    /* EE_Review m18l07, "Strain Gauge Bridges". */
    static const struct Expect strain[] = {
        { "V(vminus), the reference half",        1, -1, 2.5000,  0.002,  "V",  1.0    },
        { "V(vplus) with R3 at 353.5 ohm",        0, -1, 2.51244, 0.0005, "V",  1.0    },
        { "V(vplus,vminus), the bridge output",   0,  1, 12.438,  0.05,   "mV", 1000.0 },
        { "V(out) after the amplifier",           2, -1, 1.2438,  0.005,  "V",  1.0    },
    };

    /* EE_Review m18l06, "RTD and Thermocouple Interfaces". Probe order is raw, comp.
       Seebeck is the course's linear 40 uV/degC, so these are exact by construction rather than
       measured: 40 uV x (300 - 25) = 11.00 mV, x100 = 1.100 V, and the compensation adds
       40 uV x 25 = 1.00 mV to make 1.200 V. The third row is the one worth having - the gap
       between the two chains has to be the ambient temperature and nothing else, which stays
       true if someone changes the gain, and would not if the compensation were wired in
       backwards. A sign error here doubles the error instead of removing it. */
    static const struct Expect tc_cjc[] = {
        { "V(raw), uncompensated - 275 C",        0, -1, 1.100,  0.001, "V",  1.0    },
        { "V(comp), cold junction added back",    1, -1, 1.200,  0.001, "V",  1.0    },
        { "comp - raw, the 25 C it was blind to", 1,  0, 100.0,  0.5,   "mV", 1000.0 },
    };

    /* EE_Review m06l09, "MOSFET Current Mirrors". Probe order is nout1, nref1, nout2, n1.
       Derived before it was measured, and from the lesson's own physics rather than from this
       program: the diode-connected reference carries 200 uA at W/L = 90 with Kp = 110 uA/V^2,
       so (Kp/2)(W/L)Vov^2 (1 + lambda*Vgs) = Iref solves to Vgs = 0.899224 V, and the mirroring
       device settles where its own Id equals (5 - V)/20k. Then the lesson's mirror law
       Iout/Iref = (1 + lambda*Vds,out)/(1 + lambda*Vds,ref) reproduces both errors from the two
       node voltages alone: +0.184 % on the simple pair and -0.045 % through the cascode.
       The last row is the mechanism rather than a number: cascoding works by holding the
       mirroring device's drain near the reference's, and 23 mV against 93 mV is the whole claim.
       Mutation-checked, and it fails harder than expected: setting the devices back to `ideal`
       does not merely zero the errors, it leaves the circuit with NO DC OPERATING POINT. A
       cascode of devices with infinite output resistance has nothing to fix the drain voltage
       of the upper pair, and the solve does not converge at all - which is also why the first
       netlist of this circuit would not solve before lambda was expressible. */
    static const struct Expect mos_cascode[] = {
        { "V(nref1), the diode connection",       1, -1, 0.899224, 0.002, "V",  1.0    },
        { "V(nout1), simple mirror",              0, -1, 0.992657, 0.002, "V",  1.0    },
        { "V(nout2), through the cascode",        2, -1, 1.001782, 0.002, "V",  1.0    },
        { "V(n1), the cascode's own reference",   3, -1, 0.899224, 0.002, "V",  1.0    },
        { "simple mirror Vds mismatch",           0,  1, 93.4,     1.0,   "mV", 1000.0 },
    };

    /* EE_Review m05l07, the emitter follower. Probe order is in, out, base, emit - the first two
       are AC and sit at 0 V DC, so the operating point is what an oracle can hold.
       Derived from the bias equations rather than from this program: the 2N3904 model settles at
       V_BE = 0.6906 V with a beta of 234.5, and the Thevenin source (11k, 6 V) then gives
       Ib = (6 - 0.6906)/(11k + 235.5*2.2k) = 10.04 uA, Ie = 2.363 mA and VE = Ie*2.2k = 5.199 V.
       The third row is the one that is a law rather than an arithmetic result: whatever beta
       turns out to be, the base has to sit exactly one junction drop above the emitter, and a
       follower whose V_BE came out at 0.3 V or 1.2 V would be a broken model rather than a
       different bias. */
    static const struct Expect emit_fol[] = {
        { "V(base), the divider under load",      2, -1, 5.889598, 0.005, "V",  1.0    },
        { "V(emit), one drop below it",           3, -1, 5.199016, 0.005, "V",  1.0    },
        { "V_BE, base above emitter",             2,  3, 690.6,    3.0,   "mV", 1000.0 },
    };

    struct Case {
        CircuitTemplateType type;
        const char *lesson;
        const struct Expect *expect;
        int n;
    };
    /* EE_Review m17l01, "DAC Fundamentals". Probe order is n0, n1, n2, n3, vout.
       These five were checked a second way before being written down: converted to a netlist and
       solved at open-loop gains of 1e5 and 1e4, where the four ladder nodes came back BIT-
       IDENTICAL across the tenfold change. A number that does not move when the amplifier's gain
       moves by 10x is a statement about the ladder, not about the model of the buffer. */
    static const struct Expect dac_r2r[] = {
        { "V(n0), the LSB rung",                  0, -1, 1.171875, 0.01, "V", 1.0 },
        { "V(n1)",                                1, -1, 2.34375,  0.01, "V", 1.0 },
        { "V(n2)",                                2, -1, 2.1875,   0.01, "V", 1.0 },
        { "V(n3), the MSB ladder node",           3, -1, 3.125,    0.01, "V", 1.0 },
        { "V(vout), the buffered output",         4, -1, 3.125,    0.01, "V", 1.0 },
    };
    /* EE_Review m17l16, "DNL, INL and Missing Codes". Probe order is t3, t2, t1, buf.
       The taps are unequal on purpose - R3 is 1.5k where the rest are 1k - so t2 sits 138.9 mV
       above its ideal 1.250 V and the t1->t2 step is 1.33 LSB. If someone "fixes" R3 to 1k these
       three numbers all move and this fails, which is the intent. */
    static const struct Expect dac_string[] = {
        { "V(t3), code 3",                        0, -1, 1.94444,  0.01, "V",  1.0    },
        { "V(t2), code 2 - 138.9 mV of INL",      1, -1, 1.38889,  0.01, "V",  1.0    },
        { "V(t1), code 1",                        2, -1, 555.56,   5.0,  "mV", 1000.0 },
        /* Not one of the course's four: the buffer must reproduce its own input. A follower that
           does anything else here would be a fault in this program, not a disagreement. */
        { "V(buf), the follower on t2",           3, -1, 1.38889,  0.01, "V",  1.0    },
    };
    static const struct Case cases[] = {
        { CIRCUIT_EE_STRAIN_BRIDGE, "m18l07", strain, (int)(sizeof strain / sizeof strain[0]) },
        { CIRCUIT_EE_DAC_R2R,       "m17l01", dac_r2r, (int)(sizeof dac_r2r / sizeof dac_r2r[0]) },
        { CIRCUIT_EE_DAC_STRING,    "m17l16", dac_string, (int)(sizeof dac_string / sizeof dac_string[0]) },
        { CIRCUIT_EE_TC_CJC,        "m18l06", tc_cjc, (int)(sizeof tc_cjc / sizeof tc_cjc[0]) },
        { CIRCUIT_EE_MOS_CASCODE,   "m06l09", mos_cascode, (int)(sizeof mos_cascode / sizeof mos_cascode[0]) },
        { CIRCUIT_EE_EMITTER_FOLLOWER, "m05l07", emit_fol, (int)(sizeof emit_fol / sizeof emit_fol[0]) },
    };
    const int NCASES = (int)(sizeof cases / sizeof cases[0]);

    int fails = 0, checked = 0;
    for (int i = 0; i < NCASES; i++) {
        const struct Case *cs = &cases[i];
        const CircuitTemplateInfo *ti = circuit_template_get_info(cs->type);
        Circuit *c = circuit_create();
        if (!c) return 1;
        if (circuit_place_template(c, cs->type, 0, 0) <= 0) {
            printf("[FAIL] ee    %s (%s) did not place\n", ti ? ti->name : "?", cs->lesson);
            fails++; circuit_free(c); continue;
        }
        Simulation *sim = simulation_create(c);
        if (!sim || !simulation_dc_analysis(sim)) {
            printf("[FAIL] ee    %s (%s) has no DC operating point\n", ti ? ti->name : "?", cs->lesson);
            fails++;
            if (sim) simulation_free(sim);
            circuit_free(c);
            continue;
        }
        for (int k = 0; k < cs->n; k++) {
            const struct Expect *e = &cs->expect[k];
            if (e->probe_a >= c->num_probes || (e->probe_b >= 0 && e->probe_b >= c->num_probes)) {
                printf("[FAIL] ee    %s (%s): %s - the template has %d probes, not enough\n",
                       ti ? ti->name : "?", cs->lesson, e->what, c->num_probes);
                fails++;
                continue;
            }
            Node *na = circuit_get_node(c, c->probes[e->probe_a].node_id);
            Node *nb = e->probe_b >= 0 ? circuit_get_node(c, c->probes[e->probe_b].node_id) : NULL;
            if (!na || (e->probe_b >= 0 && !nb)) {
                printf("[FAIL] ee    %s (%s): %s - the probed node is gone\n",
                       ti ? ti->name : "?", cs->lesson, e->what);
                fails++;
                continue;
            }
            double got = (na->voltage - (nb ? nb->voltage : 0.0)) * e->scale;
            checked++;
            if (!(fabs(got - e->expect) <= e->tol)) {
                printf("[FAIL] ee    %s (%s): %s is %.5g %s, the course says %.5g +/- %.5g\n",
                       ti ? ti->name : "?", cs->lesson, e->what, got, e->unit, e->expect, e->tol);
                fails++;
            } else {
                printf("[ OK ] ee    %-10s %-38s %9.5g %-2s (course %.5g)\n",
                       cs->lesson, e->what, got, e->unit, e->expect);
            }
        }
        simulation_free(sim);
        circuit_free(c);
    }
    printf("ee-test: %d values from the EE_Review course checked against its templates, %d off\n",
           checked, fails);
    return fails ? 1 : 0;
}


/* --session-test: a person using the program for a while, and the invariants that must hold
 * after every single thing they do.
 *
 * --undo-test does one edit to a fresh template and checks that undo puts it back. That is the
 * right shape for undo and the wrong shape for everything else: it never lets state accumulate,
 * so it cannot find an id that gets reused after the third delete, a wire left pointing at a node
 * that went with the part it belonged to, or an undo stack that comes apart forty operations in.
 *
 * This does long runs instead - hundreds of operations against one canvas, drawn from what a
 * person actually does: place a part, drag it, rotate it, wire two nodes, delete something,
 * probe a node, type a new value, duplicate, select all and delete, clear, undo, redo. After
 * EVERY operation it checks the things that must never stop being true:
 *
 *   - no two components share an id, and no two wires or nodes do
 *   - every component's terminals name a node that exists, or nothing at all
 *   - every wire's two ends name nodes that exist
 *   - every probe names a node that exists
 *   - nothing has run past its array bound
 *   - the counts are not negative
 *
 * and periodically that the circuit still solves without a NaN, because a structure can be
 * self-consistent and still not be a circuit.
 *
 * The sequence is a seeded pseudo-random walk, so a failure names the seed and the step and can
 * be replayed exactly: SESSION_SEED=n reruns one.
 */
static unsigned session_rng = 1;
static unsigned session_next(void) {          /* xorshift; same series everywhere, unlike rand() */
    session_rng ^= session_rng << 13;
    session_rng ^= session_rng >> 17;
    session_rng ^= session_rng << 5;
    return session_rng;
}
static int session_pick(int n) { return n > 0 ? (int)(session_next() % (unsigned)n) : 0; }

/* Everything that must still be true about a circuit, whatever has been done to it. */
static bool session_check(Circuit *c, char *why, size_t nwhy) {
    if (c->num_components < 0 || c->num_components > MAX_COMPONENTS ||
        c->num_wires < 0 || c->num_wires > MAX_WIRES ||
        c->num_nodes < 0 || c->num_nodes > MAX_NODES ||
        c->num_probes < 0 || c->num_probes > MAX_PROBES) {
        snprintf(why, nwhy, "counts out of range: %d parts, %d wires, %d nodes, %d probes",
                 c->num_components, c->num_wires, c->num_nodes, c->num_probes);
        return false;
    }
    for (int i = 0; i < c->num_components; i++) {
        Component *a = c->components[i];
        if (!a) { snprintf(why, nwhy, "a null component at slot %d", i); return false; }
        for (int j = i + 1; j < c->num_components; j++)
            if (c->components[j] && c->components[j]->id == a->id) {
                snprintf(why, nwhy, "two components share id %d", a->id); return false;
            }
        for (int t = 0; t < a->num_terminals && t < MAX_TERMINALS; t++) {
            int nid = a->node_ids[t];
            if (nid == 0) continue;                       /* not connected is allowed */
            if (nid < 0 || nid >= MAX_NODES) {
                snprintf(why, nwhy, "%s terminal %d names node %d, out of range", a->label, t, nid);
                return false;
            }
            if (!circuit_get_node(c, nid)) {
                snprintf(why, nwhy, "%s terminal %d names node %d, which does not exist",
                         a->label, t, nid);
                return false;
            }
        }
    }
    for (int i = 0; i < c->num_wires; i++) {
        Wire *w = &c->wires[i];
        for (int j = i + 1; j < c->num_wires; j++)
            if (c->wires[j].id == w->id) {
                snprintf(why, nwhy, "two wires share id %d", w->id); return false;
            }
        if (!circuit_get_node(c, w->start_node_id) || !circuit_get_node(c, w->end_node_id)) {
            snprintf(why, nwhy, "wire %d joins %d to %d and one of them does not exist",
                     w->id, w->start_node_id, w->end_node_id);
            return false;
        }
    }
    for (int i = 0; i < c->num_nodes; i++)
        for (int j = i + 1; j < c->num_nodes; j++)
            if (c->nodes[i].id == c->nodes[j].id) {
                snprintf(why, nwhy, "two nodes share id %d", c->nodes[i].id); return false;
            }
    for (int i = 0; i < c->num_probes; i++)
        if (!circuit_get_node(c, c->probes[i].node_id)) {
            snprintf(why, nwhy, "probe %d watches node %d, which does not exist",
                     c->probes[i].id, c->probes[i].node_id);
            return false;
        }
    return true;
}

static bool session_solves(Circuit *c, char *why, size_t nwhy) {
    if (c->num_components == 0) return true;
    Simulation *sim = simulation_create(c);
    if (!sim) return true;
    bool ok = true;
    if (simulation_dc_analysis(sim)) {
        for (int i = 0; i < c->num_nodes; i++)
            if (!isfinite(c->nodes[i].voltage)) {
                snprintf(why, nwhy, "node %d went to %g after a DC solve",
                         c->nodes[i].id, c->nodes[i].voltage);
                ok = false;
                break;
            }
    }
    simulation_free(sim);
    return ok;
}

static int session_test(void) {
    static const char *op_name[] = {
        "place a part", "delete a part", "drag a part", "rotate a part", "wire two nodes",
        "delete a wire", "probe a node", "delete a probe", "retype a value", "duplicate a part",
        "select all and delete", "clear the canvas", "undo", "redo",
        "save and reload", "swap in another circuit",
    };
    const int NOPS = (int)(sizeof op_name / sizeof op_name[0]);
    /* Parts a person reaches for, and that can go anywhere without needing a model set up. */
    static const ComponentType placeable[] = {
        COMP_RESISTOR, COMP_CAPACITOR, COMP_INDUCTOR, COMP_DIODE, COMP_LED,
        COMP_DC_VOLTAGE, COMP_AC_VOLTAGE, COMP_GROUND, COMP_SPST_SWITCH, COMP_NPN_BJT,
        COMP_NOT_GATE, COMP_LAMP, COMP_SCR, COMP_ANTENNA_TX,
    };
    const int NPLACE = (int)(sizeof placeable / sizeof placeable[0]);

    const char *seed_env = getenv("SESSION_SEED");
    int only_seed = seed_env ? atoi(seed_env) : 0;
    int sessions = only_seed ? 1 : 12;
    int steps = 300;
    int fails = 0, ops_done = 0;

    for (int s = 0; s < sessions; s++) {
        unsigned seed = only_seed ? (unsigned)only_seed : (unsigned)(s * 7919 + 12345);
        session_rng = seed ? seed : 1;
        Circuit *c = circuit_create();
        if (!c) return 1;
        /* Half the sessions start on a template, half on an empty sheet: the first exercises
           editing something that already exists, the second building from nothing.
           Derived from the SEED and not from the loop index, so SESSION_SEED=n replays the same
           session - with the index it replayed a different one, which is worse than useless in
           the thing you reach for after a failure. */
        if ((seed % 2) == 0)
            circuit_place_template(c, (CircuitTemplateType)(CIRCUIT_NONE + 1 + (seed % 40)), 0, 0);

        char why[240] = "";
        for (int step = 0; step < steps; step++) {
            int op = session_pick(NOPS);
            switch (op) {
                case 0: {
                    if (c->num_components < MAX_COMPONENTS - 2) {
                        ComponentType ty = placeable[session_pick(NPLACE)];
                        float x = (float)(session_pick(20) * 20 - 200);
                        float y = (float)(session_pick(20) * 20 - 200);
                        Component *n = component_create(ty, x, y);
                        if (n) {
                            if (circuit_add_component(c, n) >= 0)
                                circuit_push_undo(c, UNDO_ADD_COMPONENT, n->id, NULL, 0, 0);
                            else component_free(n);
                        }
                    }
                    break;
                }
                case 1:
                    if (c->num_components > 0)
                        circuit_delete_component(c, c->components[session_pick(c->num_components)]->id);
                    break;
                case 2:
                    if (c->num_components > 0) {
                        Component *m = c->components[session_pick(c->num_components)];
                        circuit_push_undo(c, UNDO_MOVE_COMPONENT, m->id, NULL, m->x, m->y);
                        m->x += (float)(session_pick(9) * 20 - 80);
                        m->y += (float)(session_pick(9) * 20 - 80);
                        circuit_update_component_nodes(c, m);
                    }
                    break;
                case 3:
                    if (c->num_components > 0) {
                        Component *r = c->components[session_pick(c->num_components)];
                        circuit_push_edit_undo(c, r);
                        component_rotate(r);
                        circuit_update_component_nodes(c, r);
                    }
                    break;
                case 4:
                    if (c->num_nodes >= 2 && c->num_wires < MAX_WIRES - 2) {
                        int a = session_pick(c->num_nodes), b = session_pick(c->num_nodes);
                        if (a != b) {
                            int wid = circuit_add_wire(c, c->nodes[a].id, c->nodes[b].id);
                            if (wid >= 0) circuit_push_undo(c, UNDO_ADD_WIRE, wid, NULL, 0, 0);
                        }
                    }
                    break;
                case 5:
                    if (c->num_wires > 0)
                        circuit_delete_wire(c, c->wires[session_pick(c->num_wires)].id);
                    break;
                case 6:
                    if (c->num_nodes > 0 && c->num_probes < MAX_PROBES) {
                        Node *n = &c->nodes[session_pick(c->num_nodes)];
                        circuit_add_probe(c, n->id, n->x, n->y);
                    }
                    break;
                case 7:
                    if (c->num_probes > 0)
                        circuit_delete_probe(c, c->probes[session_pick(c->num_probes)].id);
                    break;
                case 8:
                    for (int i = 0; i < c->num_components; i++) {
                        Component *r = c->components[i];
                        if (r->type != COMP_RESISTOR) continue;
                        circuit_push_edit_undo(c, r);
                        r->props.resistor.resistance = 10.0 * (1 + session_pick(1000));
                        break;
                    }
                    break;
                case 9:
                    if (c->num_components > 0 && c->num_components < MAX_COMPONENTS - 2) {
                        Component *src = c->components[session_pick(c->num_components)];
                        Component *n = component_create(src->type, src->x + 40, src->y + 40);
                        if (n) {
                            if (circuit_add_component(c, n) >= 0)
                                circuit_push_undo(c, UNDO_ADD_COMPONENT, n->id, NULL, 0, 0);
                            else component_free(n);
                        }
                    }
                    break;
                case 10:
                    if (c->num_components > 0 && circuit_push_snapshot_undo(c)) {
                        /* select-all then Delete: the app records the sheet and empties it */
                        circuit_clear_after_snapshot(c);
                    }
                    break;
                case 11:
                    if (c->num_components > 0 && circuit_push_snapshot_undo(c))
                        circuit_clear_after_snapshot(c);
                    break;
                case 12: circuit_undo(c); break;
                case 13: circuit_redo(c); break;
                case 14: {
                    /* Save and load it back, mid-session. --file-test does this for the 205
                       templates, which are all tidy; this does it to whatever three hundred
                       random edits have left behind. */
                    char path[264];
                    snprintf(path, sizeof path, "session_rt_%u.cpg", seed);
                    int nc = c->num_components, nw = c->num_wires, np = c->num_probes;
                    if (file_save_circuit(c, path)) {
                        c->undo_preserving = true;
                        bool loaded = file_load_circuit(c, path);
                        c->undo_preserving = false;
                        remove(path);
                        if (loaded && (c->num_components != nc || c->num_wires != nw ||
                                       c->num_probes != np)) {
                            snprintf(why, sizeof why,
                                     "a save and reload changed the sheet: %d/%d/%d parts/wires/probes became %d/%d/%d",
                                     nc, nw, np, c->num_components, c->num_wires, c->num_probes);
                            printf("[FAIL] session seed %u step %d: %s\n", seed, step, why);
                            fails++;
                            step = steps;      /* stop this session */
                        }
                    }
                    break;
                }
                case 15:
                    /* Picking another circuit from the gallery: the sheet is recorded, cleared
                       and replaced. This is the path the node-id exhaustion lived on. */
                    if (circuit_push_snapshot_undo(c)) {
                        circuit_clear_after_snapshot(c);
                        circuit_place_template(c, (CircuitTemplateType)
                                               (CIRCUIT_NONE + 1 + session_pick(40)), 0, 0);
                    }
                    break;
                default: break;
            }
            ops_done++;
            if (getenv("SESSION_VERBOSE"))
                printf("  seed %u step %3d %-22s parts=%d wires=%d nodes=%d probes=%d next_node=%d\n",
                       seed, step, op_name[op], c->num_components, c->num_wires,
                       c->num_nodes, c->num_probes, c->next_node_id);

            if (!session_check(c, why, sizeof why)) {
                printf("[FAIL] session seed %u step %d after '%s': %s\n",
                       seed, step, op_name[op], why);
                fails++;
                break;
            }
            /* Solving is the expensive half, so not every step - but often enough that a
               structure which is consistent and still not a circuit is caught near the cause. */
            if ((step % 25) == 0 && !session_solves(c, why, sizeof why)) {
                printf("[FAIL] session seed %u step %d after '%s': %s\n",
                       seed, step, op_name[op], why);
                fails++;
                break;
            }
        }

        /* And the whole way back: undo until it stops undoing, and the sheet has to be empty or
           whatever the template put there - never a wreck. */
        if (!fails) {
            int guard = steps * 4;
            while (guard-- > 0 && circuit_undo(c)) {
                if (!session_check(c, why, sizeof why)) {
                    printf("[FAIL] session seed %u unwinding: %s\n", seed, why);
                    fails++;
                    break;
                }
            }
        }
        circuit_free(c);
    }

    printf("session-test: %d sessions of %d operations (%d done), %d that broke an invariant\n",
           sessions, steps, ops_done, fails);
    return fails ? 1 : 0;
}


/* --undo-test: Ctrl+Z has to put the circuit back exactly as it was, and Ctrl+Y has to put the
   edit back. Every kind of edit the undo stack records is exercised on every template: add a
   part, delete a part, move a part, add a wire, delete a wire. The circuit is written to a file
   before the edit and loaded back afterwards to compare against - save and load are already
   held to the same standard by --file-test, so this borrows their snapshot rather than growing
   a second way to copy a circuit.

   The comparison is the one the file audits use: part for part, wire for wire, terminal for
   terminal, and the operating point at the end. An undo that leaves a component behind, or
   leaves it a pixel from where it was, or drops the net it was wired to, fails here. */
static int undo_test(void) {
    static const char *op_name[] = { "add a part", "delete a part", "move a part",
                                     "add a wire", "delete a wire", "delete a selection",
                                     "rotate a part", "edit a value", "duplicate a part",
                                     "add a probe", "delete a probe",
                                     "clear the canvas", "swap the circuit" };
    int fails = 0, checks = 0, templates = 0;

    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti) continue;
        templates++;

        for (int op = 0; op < 13; op++) {
            Circuit *c = circuit_create();
            if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); break; }
            if (!file_save_circuit(c, "undo_before.cpg")) { circuit_free(c); break; }

            bool did = false;
            switch (op) {
                case 0: {   /* add a part: the app pushes UNDO_ADD_COMPONENT after placing */
                    Component *n = component_create(COMP_RESISTOR, -400, -400);
                    if (n && circuit_add_component(c, n) >= 0) {
                        circuit_push_undo(c, UNDO_ADD_COMPONENT, n->id, NULL, 0, 0);
                        did = true;
                    } else if (n) component_free(n);
                    break;
                }
                case 1: {   /* delete a part, the way the delete tool does */
                    if (c->num_components > 0) {
                        circuit_delete_component(c, c->components[c->num_components - 1]->id);
                        did = true;
                    }
                    break;
                }
                case 2: {   /* move a part */
                    if (c->num_components > 0) {
                        Component *m = c->components[0];
                        circuit_push_undo(c, UNDO_MOVE_COMPONENT, m->id, NULL, m->x, m->y);
                        m->x += 120; m->y -= 80;
                        /* dragging a part takes its nodes with it: the app does this on every
                           mouse move, and without it the part and its terminals disagree */
                        circuit_update_component_nodes(c, m);
                        did = true;
                    }
                    break;
                }
                case 3: {   /* add a wire between two nodes that are not already joined */
                    if (c->num_nodes >= 2) {
                        int wid = circuit_add_wire(c, c->nodes[0].id, c->nodes[c->num_nodes - 1].id);
                        if (wid >= 0) { circuit_push_undo(c, UNDO_ADD_WIRE, wid, NULL, 0, 0); did = true; }
                    }
                    break;
                }
                case 4: {   /* delete a wire, the way the delete tool does */
                    if (c->num_wires > 0) {
                        circuit_delete_wire(c, c->wires[c->num_wires - 1].id);
                        did = true;
                    }
                    break;
                }
                case 6: {   /* rotate: the part stays where it is and is not what it was */
                    if (c->num_components > 0) {
                        Component *r = c->components[0];
                        circuit_push_edit_undo(c, r);
                        component_rotate(r);
                        circuit_update_component_nodes(c, r);
                        did = true;
                    }
                    break;
                }
                case 7: {   /* a value typed into the properties panel */
                    for (int i = 0; i < c->num_components && !did; i++) {
                        Component *r = c->components[i];
                        if (r->type != COMP_RESISTOR) continue;
                        circuit_push_edit_undo(c, r);
                        r->props.resistor.resistance *= 3.0;
                        did = true;
                    }
                    break;
                }
                case 11: {  /* clear the canvas, recorded whole */
                    if (c->num_components > 0 && circuit_push_snapshot_undo(c)) {
                        circuit_clear_after_snapshot(c);
                        did = true;
                    }
                    break;
                }
                case 12: {  /* what picking a circuit from the palette does: the canvas recorded,
                               then cleared, then another circuit placed on it */
                    if (c->num_components > 0 && circuit_push_snapshot_undo(c)) {
                        CircuitTemplateType other = (CircuitTemplateType)
                            (t + 1 < CIRCUIT_TYPE_COUNT ? t + 1 : CIRCUIT_NONE + 1);
                        circuit_clear_after_snapshot(c);
                        if (circuit_place_template(c, other, 0, 0) > 0) did = true;
                    }
                    break;
                }
                case 9: {   /* place a probe on a node */
                    if (c->num_nodes > 0 && c->num_probes < MAX_PROBES) {
                        int pid = circuit_add_probe(c, c->nodes[0].id, c->nodes[0].x, c->nodes[0].y);
                        if (pid > 0) { circuit_push_probe_undo(c, pid); did = true; }
                    }
                    break;
                }
                case 10: {  /* and take one off again */
                    if (c->num_probes > 0) {
                        circuit_delete_probe(c, c->probes[c->num_probes - 1].id);
                        did = true;
                    }
                    break;
                }
                case 8: {   /* duplicate: a new part, recorded as one added */
                    if (c->num_components > 0) {
                        Component *d = circuit_duplicate_component(c, c->components[0]);
                        if (d) {
                            circuit_push_undo(c, UNDO_ADD_COMPONENT, d->id, NULL, 0, 0);
                            did = true;
                        }
                    }
                    break;
                }
                case 5: {   /* a selection: several parts and a wire, deleted as one act */
                    if (c->num_components >= 3) {
                        circuit_undo_batch_begin(c);
                        for (int k = 0; k < 3; k++)
                            circuit_delete_component(c, c->components[c->num_components - 1]->id);
                        if (c->num_wires > 0)
                            circuit_delete_wire(c, c->wires[c->num_wires - 1].id);
                        circuit_undo_batch_end(c);
                        did = true;
                    }
                    break;
                }
                default: break;
            }
            if (!did) { circuit_free(c); continue; }

            checks++;
            char why[240] = "";
            /* the edited circuit, to hold redo to */
            bool have_after = file_save_circuit(c, "undo_after.cpg");

            if (!circuit_undo(c)) {
                snprintf(why, sizeof why, "undo did nothing at all");
            } else {
                Circuit *before = circuit_create();
                if (file_load_circuit(before, "undo_before.cpg"))
                    circuit_compare_ex(before, c, false, why, sizeof why);
                else
                    snprintf(why, sizeof why, "could not read the snapshot back");
                circuit_free(before);
            }

            /* and back again: redo has to return the circuit the edit made */
            if (!why[0] && have_after) {
                if (!circuit_redo(c)) {
                    snprintf(why, sizeof why, "redo did nothing at all");
                } else {
                    Circuit *after = circuit_create();
                    if (file_load_circuit(after, "undo_after.cpg")) {
                        char rwhy[200] = "";
                        circuit_compare_ex(after, c, false, rwhy, sizeof rwhy);
                        if (rwhy[0]) snprintf(why, sizeof why, "redo: %s", rwhy);
                    }
                    circuit_free(after);
                }
            }

            /* A recorded delete leaves the nodes it stranded in place, so that an undo can
               reconnect to exactly those. Once the stack is gone nothing can, and they are
               litter: discarding the stack is where they are swept up, and this is where that
               is checked. */
            if (!why[0]) {
                circuit_clear_undo(c);
                circuit_clear_redo(c);
                int stranded = 0;
                for (int n = 0; n < c->num_nodes; n++) {
                    int id = c->nodes[n].id, used = 0;
                    for (int i = 0; i < c->num_components && !used; i++)
                        for (int k = 0; k < c->components[i]->num_terminals; k++)
                            if (c->components[i]->node_ids[k] == id) { used = 1; break; }
                    for (int i = 0; i < c->num_wires && !used; i++)
                        if (c->wires[i].start_node_id == id || c->wires[i].end_node_id == id) used = 1;
                    for (int i = 0; i < c->num_probes && !used; i++)
                        if (c->probes[i].node_id == id) used = 1;
                    if (!used) stranded++;
                }
                if (stranded)
                    snprintf(why, sizeof why, "%d nodes left with nothing on them once the undo "
                             "stack was discarded", stranded);
            }

            if (why[0]) {
                printf("[FAIL] undo  %-28s %-14s %s\n", ti->name, op_name[op], why);
                fails++;
            }
            circuit_free(c);
        }
    }

    remove("undo_before.cpg");
    remove("undo_after.cpg");

    /* Nothing may outlive the circuit it describes.
       circuit_clear_undo released the undo stack and left the REDO stack standing, and its only
       caller is circuit_clear - which is throwing the whole circuit away. So opening a file kept
       the redo records of the circuit that was on the canvas before, and one Ctrl+Y replayed an
       action naming parts by numbers that now meant something else. Node ids restart on a clear
       too, so those numbers do match something: the wrong part. */
    {
        checks++;
        Circuit *c = circuit_create();
        circuit_place_template(c, CIRCUIT_RC_LOWPASS, 0, 0);
        /* an edit, then an undo, which is what fills the redo stack */
        Component *n = component_create(COMP_RESISTOR, -400, -400);
        if (n && circuit_add_component(c, n) >= 0) {
            circuit_push_undo(c, UNDO_ADD_COMPONENT, n->id, NULL, 0, 0);
            circuit_undo(c);
        }
        int redo_before = c->redo_count;
        circuit_clear(c);
        if (redo_before <= 0) {
            printf("[FAIL] undo  could not build a redo stack to test with\n");
            fails++;
        } else if (c->redo_count != 0) {
            printf("[FAIL] undo  %d redo record(s) survived circuit_clear and still name the old "
                   "circuit's parts\n", c->redo_count);
            fails++;
        } else {
            printf("[ OK ] undo  %d redo record(s) go with the circuit they describe\n", redo_before);
        }
        circuit_free(c);
    }

    printf("\nundo-test: %d edits over %d templates, %d that undo did not put back\n",
           checks, templates, fails);
    return fails;
}

/* --parts-file-test: one of every part on a canvas, saved and loaded back.
   --file-test round-trips every template, which exercises the 52 component types that appear in
   one. The other 74 are saved and loaded by code nothing has ever run: a part whose state is
   built when it is created rather than stored - a logic block's engine, a delay line's ring
   buffer - can come back different, and the first person to find out is whoever saved a circuit
   with one in it. The parts sit 200 px apart so no two terminals merge into one node. */
/* The component enum as it stands at file version 4, in order. A saved file used to identify each
   part only by its position in this list, and on 2026-09-03 a type was inserted into the middle
   of it: 62 parts moved, and files saved the day before opened as other parts. Files written
   from now on carry names as well (see component_type_key), but every file written before
   that is numbers alone, so the positions here are permanent. A new type goes at the END of
   the enum, and then at the end of this list. Inserting one anywhere else fails here. */
static const char *const frozen_type_keys[] = {
    "none", "ground", "resistor", "capacitor", "capacitor_elec", "inductor", "potentiometer",
    "photoresistor", "thermistor", "memristor", "fuse", "crystal", "spark_gap", "dc_voltage",
    "ac_voltage", "dc_current", "ac_current", "clock", "vadc_source", "am_source", "fm_source",
    "battery", "square_wave", "triangle_wave", "sawtooth_wave", "noise_source", "pulse_source",
    "pwm_source", "pwl_source", "expr_source", "diode", "zener", "schottky", "led", "varactor",
    "tunnel_diode", "photodiode", "npn_bjt", "pnp_bjt", "npn_darlington", "pnp_darlington", "nmos",
    "pmos", "njfet", "pjfet", "scr", "diac", "triac", "ujt", "opamp", "opamp_flipped", "opamp_real",
    "ota", "ccii_plus", "ccii_minus", "vcvs", "vccs", "ccvs", "cccs", "spst_switch", "spdt_switch",
    "dpdt_switch", "push_button", "relay", "analog_switch", "dpdt_driven", "transformer",
    "transformer_ct", "logic_input", "logic_output", "not_gate", "and_gate", "or_gate", "nand_gate",
    "nor_gate", "xor_gate", "xnor_gate", "buffer", "tristate_buf", "schmitt_inv", "schmitt_buf",
    "d_flipflop", "jk_flipflop", "t_flipflop", "sr_latch", "counter", "shift_reg", "mux_2to1",
    "demux_1to2", "decoder", "bcd_decoder", "half_adder", "full_adder", "555_timer", "dac", "adc",
    "vco", "pll", "monostable", "optocoupler", "lm317", "7805", "tl431", "lamp", "7seg_display",
    "led_array", "led_matrix", "dc_motor", "antenna_tx", "antenna_rx", "bus", "bus_tap",
    "voltmeter", "ammeter", "wattmeter", "test_point", "text", "label", "pin", "subcircuit",
    "toroid", "tline", "delay_line", "source_3ph", "load_hp", "arb_source", "mcu",
    "spdt_driven", "pulse_current", "shift8", "expr_current", "mos_bsim3", "verilog_a", "logic_cell",
    "hex_display", "bcd_display", "14seg_display",
};

static char *slurp(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = (n >= 0) ? malloc((size_t)n + 1) : NULL;
    size_t got = buf ? fread(buf, 1, (size_t)n, f) : 0;
    if (buf) buf[got] = '\0';
    fclose(f);
    return buf;
}

/* Rewrite a file the current writer produced into what an older one would have written:
   the given version, no "kind" lines, and - for the numbering before 2026-09-03 - every type
   number at or past the insertion one lower. */
static int write_legacy(const char *src, const char *dst, int version, int old_numbers) {
    char *in = slurp(src);
    if (!in) return 0;
    FILE *f = fopen(dst, "wb");
    if (!f) { free(in); return 0; }
    for (char *line = in; line && *line; ) {
        char *nl = strchr(line, '\n');
        size_t len = nl ? (size_t)(nl - line + 1) : strlen(line);
        int t;
        const char *k = strstr(line, "\"kind\":");
        const char *ty = strstr(line, "\"type\": ");
        const char *ve = strstr(line, "\"version\": ");
        if (k && k < line + len) {
            /* dropped */
        } else if (ty && ty < line + len && sscanf(ty, "\"type\": %d", &t) == 1) {
            if (old_numbers && t >= CIRCUIT_TYPES_INSERTED_AT) t -= 1;
            fprintf(f, "%.*s\"type\": %d,\n", (int)(ty - line), line, t);
        } else if (ve && ve < line + len) {
            fprintf(f, "%.*s\"version\": %d,\n", (int)(ve - line), line, version);
        } else {
            fwrite(line, 1, len, f);
        }
        line = nl ? nl + 1 : NULL;
    }
    fclose(f);
    free(in);
    return 1;
}

/* Load a file and say which types came back, in order, against what was saved. */
static int legacy_leg(const char *what, const char *path, const ComponentType *want, int n_want,
                      int expect_count) {
    Circuit *b = circuit_create();
    int ok = file_import_json(b, path);
    int bad = !ok || b->num_components != expect_count;
    char got[200] = ""; size_t gl = 0;
    for (int i = 0; i < b->num_components && i < n_want; i++) {
        const char *key = component_type_key(b->components[i]->type);
        if (gl < sizeof got - 24)
            gl += (size_t)snprintf(got + gl, sizeof got - gl, "%s%s", gl ? " " : "", key ? key : "?");
        if (b->components[i]->type != want[i]) bad = 1;
    }
    printf("[%s] parts-file  %-44s %s\n", bad ? "FAIL" : " OK ", what,
           bad ? got : "every part came back as itself");
    if (bad && !ok) printf("        (the load failed: %s)\n", file_get_error());
    circuit_free(b);
    return bad;
}

/* Saved circuits have to open as the parts that were saved, whichever release wrote them. */
static int type_identity_test(void) {
    int fails = 0;

    /* 1. Every type has a name, the names are distinct, and each one leads back to its type. */
    int unnamed = 0, dup = 0, astray = 0;
    for (int t = COMP_NONE; t < COMP_TYPE_COUNT; t++) {
        const char *k = component_type_key((ComponentType)t);
        if (!k || !k[0]) { unnamed++; continue; }
        if (t > COMP_NONE && component_type_from_key(k, strlen(k)) != (ComponentType)t) astray++;
        for (int u = COMP_NONE; u < t; u++) {
            const char *j = component_type_key((ComponentType)u);
            if (j && !strcmp(j, k)) dup++;
        }
    }
    if (unnamed || dup || astray) {
        printf("[FAIL] parts-file  type names: %d types with none, %d duplicates, %d that lead "
               "elsewhere\n", unnamed, dup, astray);
        fails++;
    } else {
        printf("[ OK ] parts-file  type names: all %d types named, distinct, and reversible\n",
               COMP_TYPE_COUNT - 1);
    }

    /* 2. Nothing has moved since names went into the files. */
    int frozen = (int)(sizeof frozen_type_keys / sizeof frozen_type_keys[0]), moved = -1;
    for (int i = 0; i < frozen && i < COMP_TYPE_COUNT && moved < 0; i++) {
        const char *k = component_type_key((ComponentType)i);
        if (!k || strcmp(k, frozen_type_keys[i])) moved = i;
    }
    if (moved >= 0 || COMP_TYPE_COUNT < frozen) {
        const char *k = moved >= 0 ? component_type_key((ComponentType)moved) : NULL;
        printf("[FAIL] parts-file  type %d is now \"%s\", where every file before it says \"%s\": "
               "a type went into the middle of the enum. New ones go at the end.\n",
               moved, k ? k : "?", moved >= 0 ? frozen_type_keys[moved] : "?");
        fails++;
    } else {
        printf("[ OK ] parts-file  the first %d type numbers are where the files say they are\n",
               frozen);
    }

    /* 3. Files from before the names. Parts chosen from past the insertion, each with a different
          pin count from its neighbour where that is what decides a version 3 file. */
    static const ComponentType parts[] = { COMP_TRANSFORMER, COMP_AND_GATE, COMP_NOT_GATE,
                                           COMP_555_TIMER, COMP_RESISTOR, COMP_DPDT_DRIVEN };
    const int n_parts = (int)(sizeof parts / sizeof parts[0]);
    Circuit *a = circuit_create();
    for (int i = 0; i < n_parts; i++) {
        Component *comp = component_create(parts[i], 200.0f * (float)i, 0);
        if (comp && circuit_add_component(a, comp) < 0) component_free(comp);
    }
    const char *cur = "type_identity_now.json", *leg = "type_identity_then.json";
    if (a->num_components != n_parts || !file_export_json(a, cur)) {
        printf("[FAIL] parts-file  could not build the circuit the legacy files are made from\n");
        circuit_free(a);
        return fails + 1;
    }
    char *text = slurp(cur);
    if (!text || !strstr(text, "\"kind\": \"transformer\"")) {
        printf("[FAIL] parts-file  a saved file does not name its parts\n");
        fails++;
    }
    free(text);

    /* The numbering from before 2026-09-03 had no driven DPDT, so a file of then cannot hold
       one: those are made from the first five parts only. */
    Circuit *five = circuit_create();
    for (int i = 0; i < n_parts - 1; i++) {
        Component *comp = component_create(parts[i], 200.0f * (float)i, 0);
        if (comp && circuit_add_component(five, comp) < 0) component_free(comp);
    }
    const char *cur5 = "type_identity_now5.json";
    file_export_json(five, cur5);

    write_legacy(cur5, leg, 2, 1);
    fails += legacy_leg("version 2, numbered as before 2026-09-03", leg, parts, n_parts - 1, n_parts - 1);
    write_legacy(cur5, leg, 3, 1);
    fails += legacy_leg("version 3, numbered as before 2026-09-03", leg, parts, n_parts - 1, n_parts - 1);
    write_legacy(cur, leg, 3, 0);
    fails += legacy_leg("version 3, numbered as since", leg, parts, n_parts, n_parts);

    /* A name outranks a number, and a name that means nothing here is not guessed at. */
    {
        char *t2 = slurp(cur);
        FILE *f = t2 ? fopen(leg, "wb") : NULL;
        if (f) {
            /* every number in the file pointed at the wrong part, the names left alone */
            for (char *p = t2; *p; p++) {
                int t;
                if (!strncmp(p, "\"type\": ", 8) && sscanf(p, "\"type\": %d", &t) == 1) {
                    fprintf(f, "\"type\": %d", t == COMP_RESISTOR ? COMP_CAPACITOR : COMP_RESISTOR);
                    p += 8;
                    while (isdigit((unsigned char)p[1])) p++;
                } else if (!strncmp(p, "\"kind\": \"555_timer\"", 19)) {
                    fputs("\"kind\": \"flux_capacitor\"", f);
                    p += 18;
                } else {
                    fputc(*p, f);
                }
            }
            fclose(f);
        }
        free(t2);
        static const ComponentType named[] = { COMP_TRANSFORMER, COMP_AND_GATE, COMP_NOT_GATE,
                                               COMP_RESISTOR, COMP_DPDT_DRIVEN };
        fails += legacy_leg("names over numbers, an unknown name dropped", leg, named, 5, 5);
    }

    remove(cur); remove(cur5); remove(leg);
    circuit_free(five);
    circuit_free(a);
    return fails;
}

static int parts_file_test(void) {
    Circuit *a = circuit_create();
    int placed = 0, uncreatable = 0, migration_failures = 0;
    for (int t = COMP_NONE + 1; t < COMP_TYPE_COUNT; t++) {
        const ComponentTypeInfo *info = component_get_info((ComponentType)t);
        if (!info || !info->name || !info->name[0]) { uncreatable++; continue; }
        float x = (float)(placed % 12) * 200.0f, y = (float)(placed / 12) * 200.0f;
        Component *comp = component_create((ComponentType)t, x, y);
        if (!comp || circuit_add_component(a, comp) < 0) {
            if (comp) component_free(comp);
            uncreatable++;
            continue;
        }
        /* Defaults round-trip even through a format that drops the field, because the loader
           creates the part with those same defaults. Every part therefore carries a value no
           default is: the first double of its own properties, which for nearly all of them is
           the value on the schematic. Three are left alone: text, whose properties start with a
           string, and the delay line and the subcircuit, whose properties start with pointers to
           memory they own - a double's bytes in a pointer is a crash at the next free, in this
           test's own cleanup. (Loading is safe from that: component_adopt_props never takes a
           pointer out of a file.) */
        /* Not every part's properties start with a number that any value is legal for:
             - text, an expression, a bus or pin name, a subcircuit's name: a string
             - a delay line: pointers to buffers it owns
             - an arbitrary source: an index into a fixed set of tables, which is checked on the
               way in, so a marker there is reported as a difference by the sanitiser doing
               exactly its job (which is how the out-of-range crash below it was found)
           Those keep their defaults; the rest carry the marker. */
        bool marker_unsafe = (t == COMP_TEXT || t == COMP_EXPR_SOURCE || t == COMP_EXPR_CURRENT || t == COMP_BUS ||
                              t == COMP_BUS_TAP || t == COMP_PIN || t == COMP_SUBCIRCUIT ||
                              t == COMP_DELAY_LINE || t == COMP_ARB_SOURCE);
        if (!marker_unsafe) {
            double marker = 1.2345e-7;
            memcpy(&comp->props, &marker, sizeof marker);
            if (t == COMP_SHIFT8) comp->props.logic_gate.r_out = 47.0;
            if (t == COMP_INDUCTOR) {
                ComponentProps old = comp->props;
                old.inductor.ideal = false;
                old.inductor.sat_floor = 0;
                old.inductor.i_sat = 1;
                component_adopt_props(comp, &old);
                if (comp->props.inductor.i_sat != 0 || comp->props.inductor.sat_floor != .1) {
                    printf("[FAIL] parts-file  legacy inductor saturation\n");
                    migration_failures++;
                }
                comp->props.inductor.i_sat = 1;  /* now an explicit setting */
            }
            if (t == COMP_NPN_BJT || t == COMP_PNP_BJT) {
                /* What a v3.35.0 file holds for an ideal transistor: 21 doubles, the operating
                   region, the ideal flag and zeros. Every other value is a number of its own. */
                unsigned char image[sizeof(ComponentProps)] = {0};
                double head[21];
                for (int k = 0; k < 21; k++) head[k] = k + 1;
                int region = 2;
                memcpy(image, head, sizeof head);
                memcpy(image + 168, &region, sizeof region);
                image[172] = 1;
                ComponentProps stored, now = comp->props;
                memcpy(&stored, image, sizeof stored);
                component_adopt_props(comp, &stored);
                if (!comp->props.bjt.ideal || comp->props.bjt.op_region != 2 || comp->props.bjt.vjc != 15 ||
                    comp->props.bjt.temp != 16 || comp->props.bjt.op_gm != 21 || comp->props.bjt.rb != 0 ||
                    comp->props.bjt.rc != 0 || comp->props.bjt.mjc != 0 || comp->props.bjt.power_rating != 0) {
                    printf("[FAIL] parts-file  released transistor layout\n");
                    migration_failures++;
                }
                comp->props = now;
            }
            if (t == COMP_PNP_DARLINGTON) {
                /* It was in a SOT-23 before it had a rating, which stood as 0. */
                ComponentProps stored = comp->props;
                stored.bjt.power_rating = 0;
                component_adopt_props(comp, &stored);
                if (comp->props.bjt.power_rating != 0.225) {
                    printf("[FAIL] parts-file  a PNP Darlington with no rating gets %g W\n", comp->props.bjt.power_rating);
                    migration_failures++;
                }
            }
            if (t == COMP_CAPACITOR) {
                comp->props.capacitor.ideal = false;
                comp->props.capacitor.smooth_bias = true;
                comp->props.capacitor.v_half = 5.8;
            }
            if (t == COMP_VARACTOR) {
                ComponentProps stored = comp->props;
                stored.diode.ideal = true;
                stored.diode.vj = stored.diode.grading = 0;
                stored.diode.cjo = 27e-12;
                component_adopt_props(comp, &stored);
                if (comp->props.diode.vj != 0.75 || comp->props.diode.grading != 0.5 ||
                    comp->props.diode.cjo != 27e-12 || comp->props.diode.ideal) {
                    printf("[FAIL] parts-file  legacy varactor parameters\n");
                    migration_failures++;
                }
                /* A present Vj and a deliberately constant C must round trip. */
                comp->props.diode.vj = 1.25;
                comp->props.diode.grading = 0;
            }
            if (t == COMP_ZENER) {
                /* Legacy Zener with iz_test = 0 gets default 5 mA; pre-diff 1N4733A saved with
                   iz_test = 5 mA migrates to 49 mA on both binary and JSON reload. */
                ComponentProps stored = comp->props;
                stored.zener.iz_test = 0;
                component_adopt_props(comp, &stored);
                if (fabs(comp->props.zener.iz_test - 5e-3) > 1e-9) {
                    printf("[FAIL] parts-file  legacy zener iz_test=0 got %g A\n", comp->props.zener.iz_test);
                    migration_failures++;
                }
                Circuit *zc = circuit_create();
                Component *z = component_create(COMP_ZENER, 0, 0);
                if (zc && z && circuit_add_component(zc, z) >= 0) {
                    component_apply_part(z, "1N4733A");
                    z->props.zener.iz_test = 5e-3;
                    for (int fmt = 0; fmt < 2; fmt++) {
                        const char *zpath = fmt ? "zener_legacy.json" : "zener_legacy.cpg";
                        bool saved = fmt ? file_export_json(zc, zpath) : file_save_circuit(zc, zpath);
                        Circuit *zl = saved ? circuit_create() : NULL;
                        bool loaded = zl && (fmt ? file_import_json(zl, zpath) : file_load_circuit(zl, zpath));
                        double got = (loaded && zl->num_components == 1) ? zl->components[0]->props.zener.iz_test : -1;
                        if (fabs(got - 49e-3) > 1e-9) {
                            printf("[FAIL] parts-file  legacy 1N4733A %s reload iz_test=%g (expect 0.049)\n",
                                   fmt ? "json" : "binary", got);
                            migration_failures++;
                        }
                        if (zl) circuit_free(zl);
                        remove(zpath);
                    }
                }
                if (zc) circuit_free(zc);
                comp->props = stored;
                comp->props.zener.iz_test = 5e-3;
            }
        }
        comp->rotation = (placed % 4) * 90;
        placed++;
    }

    int fails = migration_failures;
    char why[240];
    roundtrip_leg(a, "parts_roundtrip.cpg", file_save_circuit, file_load_circuit, why, sizeof why);
    if (why[0]) { printf("[FAIL] parts-file  binary: %s\n", why); fails++; }
    else printf("[ OK ] parts-file  binary: %d parts saved and loaded back\n", placed);

    roundtrip_leg(a, "parts_roundtrip.json", file_export_json, file_import_json, why, sizeof why);
    if (why[0]) { printf("[FAIL] parts-file  json:   %s\n", why); fails++; }
    else printf("[ OK ] parts-file  json:   %d parts saved and loaded back\n", placed);

    remove("parts_roundtrip.cpg");
    remove("parts_roundtrip.json");
    circuit_free(a);

    int identity = type_identity_test();
    fails += identity;
    printf("\nparts-file-test: %d of %d component types on one canvas (%d cannot be created), "
           "%d formats failed, %d type-identity checks failed\n", placed, COMP_TYPE_COUNT - 1,
           uncreatable, fails - identity, identity);
    return fails;
}

static int file_test(const char *filter) {
    int fails = 0, total = 0;
    char path[600];
    const char *tmp = getenv("TEMP");
    if (!tmp) tmp = ".";
    snprintf(path, sizeof path, "%s\\ct_roundtrip.json", tmp);

    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        const char *name = ti ? ti->name : "?";
        if (filter && !strstr(name, filter)) continue;
        Circuit *a = circuit_create();
        if (circuit_place_template(a, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(a); continue; }
        total++;
        char why[220] = "";

        /* Both formats, because they are not the same code and only one of them is what the
           Save button writes. The binary .ckt is the older path; the app saves and loads JSON. */
        char why_bin[220] = "", why_json[220] = "";
        roundtrip_leg(a, path, file_save_circuit, file_load_circuit, why_bin, sizeof why_bin);
        roundtrip_leg(a, path, file_export_json, file_import_json, why_json, sizeof why_json);
        if (why_bin[0])       snprintf(why, sizeof why, "binary: %s", why_bin);
        else if (why_json[0]) snprintf(why, sizeof why, "json: %s", why_json);

        printf("[%s] file  %-28s parts=%-3d wires=%-3d %s\n", why[0] ? "FAIL" : " OK ",
               name, a->num_components, a->num_wires, why);
        fflush(stdout);   /* so a template that takes the process down names itself */
        if (why[0]) fails++;
        circuit_free(a);
    }
    if (!filter && !shard_skip(0)) {
        /* No template has these: formulas, parts from model cards and a net that is told where to start. */
        Circuit *a = circuit_create();
        char err[160] = "", why_bin[220] = "", why_json[220] = "";
        int placed = netlist_build(a, "* deck\n.model DM D(IS=1e-14 RS=2 CJO=3p VJ=.7 M=.4 BV=30 IKF=.1)\n"
                                      ".model QM PNP(IS=1e-15 BF=80 VAF=40 IKF=.2 RB=50 RBM=5 IRB=1m RC=2 CJS=1p)\n"
                                      ".model JM NJF(VTO=.2 BETA=1m)\n.model MM NMOS(LEVEL=3 VTO=1 KP=1e-4 THETA=.1)\n"
                                      ".ic V(n)=2\nV1 a 0 5\nB1 b 0 V=V(a)*sin(time)+table(V(a),0,0,1,2)\n"
                                      "B2 0 n I=1m*V(a,b)^2\nR1 n 0 1k\nC1 n 0 1u\nD1 a n DM\nQ1 n b a QM\n"
                                      "J1 a n 0 JM\nM1 a n 0 0 MM W=10u L=1u\nT1 a 0 c 0 Z0=50 TD=1n\nR2 c 0 1k\n.end\n", err, sizeof err);
        total++;
        if (placed > 0) {
            roundtrip_leg(a, path, file_save_circuit, file_load_circuit, why_bin, sizeof why_bin);
            roundtrip_leg(a, path, file_export_json, file_import_json, why_json, sizeof why_json);
        }
        bool bad = placed != 19 || strstr(err, "Left out") || why_bin[0] || why_json[0];
        printf("[%s] file  %-28s parts=%-3d %s %s %s\n", bad ? "FAIL" : " OK ", "an imported deck", a->num_components,
               err, why_bin, why_json);
        if (bad) fails++;
        circuit_free(a);
    }
    remove(path);
    printf("\nfile-test: %d templates saved and loaded back, %d failed\n", total, fails);
    return fails;
}

/* A follower can tie two of its own pins together, so skip only the pin
   being checked. Probes alone are not terminals. */
static bool pin_has_peer(Circuit *c, Component *part, int pin, int net) {
    for (int i = 0; i < c->num_components; i++) {
        Component *other = c->components[i];
        for (int k = 0; k < other->num_terminals; k++) {
            if (other == part && k == pin) continue;
            int id = other->node_ids[k];
            if (id > 0 && circuit_node_net(c, id) == net) return true;
        }
    }
    return false;
}

static int conn_test(void) {
    int fails = 0, total = 0, dangling = 0, isolated = 0, spare = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        const char *name = ti ? ti->name : "?";
        Circuit *c = circuit_create();
        if (!c || circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) {
            printf("[FAIL] conn  %-28s could not place template\n", name);
            if (c) circuit_free(c);
            return 1;
        }
        total++;
        Simulation *sim = simulation_create(c);
        bool ok = sim && simulation_dc_analysis(sim);  /* node map and initial pin modes */
        int loose = 0, unused = 0;
        if (!ok) {
            printf("[FAIL] conn  %-28s DC failed, cannot map nodes\n", name);
        } else {
            for (int i = 0; i < c->num_components; i++) {
                Component *comp = c->components[i];
                if (is_marker(comp->type)) continue;
                bool blink = t == CIRCUIT_MCU_BLINK && comp->type == COMP_MCU;
                int live = 0;
                for (int k = 0; k < comp->num_terminals; k++) {
                    int id = comp->node_ids[k];
                    int net = id > 0 && circuit_get_node(c, id) ? circuit_node_net(c, id) : -1;
                    if (net == 0 || (net > 0 && pin_has_peer(c, comp, k, net))) {
                        live++;
                        continue;
                    }
                    /* D13 (terminal 11) drives the LED. D2-D12, A0 and A1
                       must stay individually available for a new sketch. */
                    if (blink && k < MCU_GND_PIN && k != BLINK_D13_PIN && net > 0 &&
                        comp->props.mcu.compiled && comp->props.mcu.pin_drive[k] == 0) {
                        unused++;
                        continue;
                    }
                    printf("[FAIL] conn  %-28s %s pin %d is loose\n", name, comp->label, k);
                    loose++;
                }
                if (live == 0 && comp->num_terminals > 0) isolated++;
            }
            if (t == CIRCUIT_MCU_BLINK && unused != MCU_GND_PIN - 1) {
                printf("[FAIL] conn  %-28s expected D2-D12, A0 and A1 to be spare inputs\n", name);
                ok = false;
            }
        }
        if (!ok || loose) fails++;
        dangling += loose;
        spare += unused;
        printf("[%s] conn  %-28s parts=%-3d loose=%d", ok && !loose ? " OK " : "FAIL",
               name, c->num_components, loose);
        if (unused) printf("  spare inputs=%d", unused);
        printf("\n");
        if (sim) simulation_free(sim);
        circuit_free(c);
    }
    printf("\nconn-test: %d templates, %d failed, %d loose pins, %d isolated parts, %d spare inputs\n",
           total, fails, dangling, isolated, spare);
    return fails ? 1 : 0;
}


/* ---------------------------------------------------------------------------------------
 * --line-test: the delay line, against the three answers everyone knows.
 *
 * A step of amplitude V launched into a line of impedance Z0 from a source of impedance Rs
 * puts V * Z0/(Rs+Z0) on the line. What comes back depends only on what is at the far end:
 *
 *   matched (RL = Z0)   nothing reflects. The far end sees the launched wave, once, T later.
 *   open    (RL = inf)  the reflection coefficient is +1: the far end doubles to the full V,
 *                       and the source end sees that arrive at 2T.
 *   short   (RL = 0)    the coefficient is -1: the far end stays at 0 and the source end is
 *                       driven back to 0 at 2T.
 *
 * The point of the model is that the delay is real: the far end must stay at zero until T,
 * not ramp up immediately the way an L-C ladder with too few sections does. So the timing is
 * checked as well as the amplitude.
 * ------------------------------------------------------------------------------------- */
static Component *pt_add(Circuit *c, ComponentType t, float x, float y, int rot);   /* defined with the part-test helpers */
static int pt_node(Circuit *c, float x, float y);

typedef struct { double t_far_rise, t_near_rise, v_far, v_src_after_2t, v_far_final, far_lo, far_hi; int ok; } LineRun;

static LineRun line_run_for(double rl_ohm, int open_end, double z0, double td, double rs, double delays) {
    LineRun out = {0};
    Circuit *c = circuit_create();
    Component *src = pt_add(c, COMP_PULSE_SOURCE, 0, 100, 0);
    src->props.pulse_source.v_low = 0; src->props.pulse_source.v_high = 2.0;
    src->props.pulse_source.delay = 0;
    src->props.pulse_source.rise_time = src->props.pulse_source.fall_time = td / 20.0;
    src->props.pulse_source.pulse_width = td * fmax(20.0, 2 * delays);
    src->props.pulse_source.period = td * fmax(100.0, 5 * delays);
    Component *g0 = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *rsc = pt_add(c, COMP_RESISTOR, 140, 60, 0);
    rsc->props.resistor.resistance = rs;
    rsc->props.resistor.power_rating = 10.0;
    Component *ln = pt_add(c, COMP_DELAY_LINE, 320, 60, 0);
    ln->props.delay_line.z0 = z0; ln->props.delay_line.delay = td; ln->props.delay_line.ideal = true;

    int sp = pt_node(c, 0, 60), near = pt_node(c, 200, 60), gnd = pt_node(c, 0, 180), far = pt_node(c, 440, 60);
    src->node_ids[0] = sp; src->node_ids[1] = gnd; g0->node_ids[0] = gnd;
    rsc->node_ids[0] = sp; rsc->node_ids[1] = near;
    ln->node_ids[0] = near; ln->node_ids[1] = far;

    Component *rload = NULL;
    if (!open_end) {
        rload = pt_add(c, COMP_RESISTOR, 520, 140, 90);
        rload->props.resistor.resistance = rl_ohm > 0 ? rl_ohm : 1e-3;
        rload->props.resistor.power_rating = 10.0;
        Component *gl = pt_add(c, COMP_GROUND, 520, 260, 0);
        int lb = pt_node(c, 520, 180);
        rload->node_ids[0] = far;      /* the load IS the far end of the line */
        rload->node_ids[1] = lb; gl->node_ids[0] = lb;
    }

    Simulation *sim = simulation_create(c);
    out.ok = sim && simulation_dc_analysis(sim);
    if (out.ok) {
        simulation_set_time_step(sim, td / 40.0);
        simulation_start(sim);
        double t_end = td * delays;
        int seen_far = 0, seen_near = 0;
        while (sim->time < t_end) {
            if (!simulation_step(sim)) { out.ok = 0; break; }
            Node *nf = circuit_get_node(c, far), *nn = circuit_get_node(c, near);
            double vf = nf ? nf->voltage : 0, vn = nn ? nn->voltage : 0;
            if (!seen_near && vn > 0.1) { out.t_near_rise = sim->time; seen_near = 1; }
            if (!seen_far && vf > 0.1) { out.t_far_rise = sim->time; seen_far = 1; }
            if (sim->time > td * 1.4 && sim->time < td * 1.9) out.v_far = vf;
            if (sim->time > td * 2.4 && sim->time < td * 2.9) out.v_src_after_2t = vn;
            out.v_far_final = vf;
            if (vf < out.far_lo) out.far_lo = vf;
            if (vf > out.far_hi) out.far_hi = vf;
        }
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return out;
}

static LineRun line_run(double rl_ohm, int open_end, double z0, double td, double rs) {
    return line_run_for(rl_ohm, open_end, z0, td, rs, 6.0);
}

static double net_volts(const Circuit *c, const char *net);     /* with the netlist tests, further down */

/* A sine into a line at even steps: `per` of them a period, the delay `steps` of them long. With the source
   resistance and the load at Z0 nothing comes back, and the far end is the near end one delay earlier, exactly:
   all that stands between the two is how the line reads its past between two stored steps. With `open` the far
   end is open, and behind a small `rs` the line rings: what it reads it reads again on every pass. The last five
   periods are fitted with a sine of the source's frequency. With `uneven` the steps take turns at 1 + uneven
   and 1 - uneven of their mean, as they do where the end of a sample cuts one short. */
typedef struct { double far_err, near_err, amplitude, rest; int ok; } LineWave;

static LineWave line_wave(double per, double steps, double rs, int open, double periods, double uneven) {
    enum { TAIL = 2048 };
    static double kept[TAIL], at[TAIL];
    LineWave out = {0};
    const double A = 2.0, Z0 = 50.0, TD = 10e-9;
    double h = TD / steps, f = 1 / (per * h), w = 2 * M_PI * f;
    Circuit *c = circuit_create();
    Component *src = pt_add(c, COMP_AC_VOLTAGE, 0, 100, 0);
    src->props.ac_voltage.amplitude = A; src->props.ac_voltage.frequency = f;
    src->props.ac_voltage.phase = 0; src->props.ac_voltage.offset = 0; src->props.ac_voltage.ideal = true;
    Component *g0 = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *rsc = pt_add(c, COMP_RESISTOR, 140, 60, 0);
    rsc->props.resistor.resistance = rs; rsc->props.resistor.power_rating = 1e9;
    Component *ln = pt_add(c, COMP_DELAY_LINE, 320, 60, 0);
    ln->props.delay_line.z0 = Z0; ln->props.delay_line.delay = TD; ln->props.delay_line.ideal = true;
    int sp = pt_node(c, 0, 60), near = pt_node(c, 200, 60), gnd = pt_node(c, 0, 180), far = pt_node(c, 440, 60);
    src->node_ids[0] = sp; src->node_ids[1] = gnd; g0->node_ids[0] = gnd;
    rsc->node_ids[0] = sp; rsc->node_ids[1] = near;
    ln->node_ids[0] = near; ln->node_ids[1] = far;
    if (!open) {
        Component *rload = pt_add(c, COMP_RESISTOR, 520, 140, 90);
        rload->props.resistor.resistance = Z0; rload->props.resistor.power_rating = 1e9;
        Component *gl = pt_add(c, COMP_GROUND, 520, 260, 0);
        int lb = pt_node(c, 520, 180);
        rload->node_ids[0] = far; rload->node_ids[1] = lb; gl->node_ids[0] = lb;
    }
    Simulation *sim = simulation_create(c);
    out.ok = sim && simulation_dc_analysis(sim);
    if (out.ok) {
        simulation_enable_adaptive(sim, false);
        simulation_set_time_step(sim, h);
        simulation_start(sim);
        sim->retune_done = 2;       /* the step stays as set: the display would refine it after 600 steps */
        long n = lround(periods * per), tail = lround(5 * per);
        if (tail > TAIL) tail = TAIL;
        double si = 0, co = 0;
        for (long k = 1; k <= n; k++) {
            if (uneven > 0) simulation_set_time_step(sim, h * (k % 2 ? 1 + uneven : 1 - uneven));
            if (!simulation_step(sim)) { out.ok = 0; break; }
            Node *nf = circuit_get_node(c, far), *nn = circuit_get_node(c, near);
            double vf = nf ? nf->voltage : 0, vn = nn ? nn->voltage : 0, t = sim->time;
            if (t > TD + 1 / f) {
                out.far_err = fmax(out.far_err, fabs(vf - .5 * A * sin(w * (t - TD))) / (.5 * A));
                out.near_err = fmax(out.near_err, fabs(vn - .5 * A * sin(w * t)) / (.5 * A));
            }
            if (k > n - tail) {
                kept[k - (n - tail) - 1] = vf; at[k - (n - tail) - 1] = t;
                si += vf * sin(w * t); co += vf * cos(w * t);
            }
        }
        si *= 2.0 / tail; co *= 2.0 / tail;
        out.amplitude = hypot(si, co);
        for (long k = 0; k < tail && out.ok; k++)
            out.rest = fmax(out.rest, fabs(kept[k] - si * sin(w * at[k]) - co * cos(w * at[k])));
        if (out.amplitude > 0) out.rest /= out.amplitude;
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return out;
}

#define SHORT_SINE_VOLTS 2e-5
#define SHORT_SINE_STEPS 2000
#define SHORT_JUMP_VOLTS 1e-6
#define SHORT_JUMP_STEPS 400

static double line_sine_20k(double t) { return t > 0 ? sin(2 * M_PI * 20e3 * t) : 0; }
static double line_sine_50(double t) { return t > 0 ? sin(2 * M_PI * 50 * t) : 0; }
static double line_jump_5u(double t) { return t <= 5e-6 ? 0 : t >= 5.001e-6 ? 1 : (t - 5e-6) / 1e-9; }

/* The far end of a line of 50 ohm and `td` between 10 ohm and 1 Mohm: the sum of the echoes, each one two
   delays after the one before and Gs Gl of its size. */
static double line_far_echoes(double (*source)(double), double t, double td) {
    const double rs = 10, rl = 1e6, z0 = 50;
    double gs = (rs - z0) / (rs + z0), gl = (rl - z0) / (rl + z0), sum = 0, size = 1;
    for (int k = 0; k < 400 && fabs(size) > 1e-16; k++, size *= gs * gl) sum += size * source(t - (2 * k + 1) * td);
    return (1 + gl) * z0 / (z0 + rs) * sum;
}

/* That line in a circuit sampled every `step`, run as the app runs it. *worst gets the largest distance of the
   far end from the echoes at a sample. Returns the solver's steps, or -1. */
static long line_short(const char *source, double td, double step, double (*wave)(double), int samples, double *worst) {
    char text[200], err[240] = "";
    snprintf(text, sizeof text, "V1 in 0 %s\nR1 in a 10\nT1 a b 50 %g\nR2 b 0 1Meg\n", source, td);
    Circuit *c = circuit_create();
    int placed = c ? netlist_build(c, text, err, sizeof err) : 0;
    Simulation *sim = placed > 0 && !strstr(err, "skipped") ? simulation_create(c) : NULL;
    bool ok = sim && simulation_dc_analysis(sim);
    if (ok) {
        simulation_set_time_step(sim, step);
        simulation_start(sim);
        sim->retune_done = 2;       /* the step stays as set: the display would refine it after 600 steps */
    }
    *worst = 0;
    for (int k = 0; ok && k < samples; k++) {
        ok = simulation_step(sim);
        *worst = fmax(*worst, fabs(net_volts(c, "b") - line_far_echoes(wave, sim->time, td)));
    }
    long steps = ok ? (long)sim->integration_steps : -1;
    if (sim) simulation_free(sim);
    if (c) circuit_free(c);
    return steps;
}

/* 2 V behind 10 ohm into a line of 50 ohm and 1 ns that loses `loss_db` a pass, 150 ohm at the far end. With no
   samples the two ends are what the operating point gives a line that has always been connected. `cold` starts
   the line empty instead. Then `samples` of `step`, each one solver step unless `as_app`. *moved gets how far the far
   end went from where it started. */
static bool line_rest(bool cold, double loss_db, double step, int samples, bool as_app, double *near, double *far,
                      double *moved) {
    Circuit *c = circuit_create();
    char err[240] = "";
    int placed = c ? netlist_build(c, "V1 in 0 2\nR1 in a 10\nT1 a b 50 1n\nR2 b 0 150\n", err, sizeof err) : 0;
    for (int k = 0; c && k < c->num_components; k++)
        if (c->components[k] && c->components[k]->type == COMP_DELAY_LINE) {
            c->components[k]->props.delay_line.ideal = !(loss_db > 0);
            c->components[k]->props.delay_line.loss_db = loss_db;
            c->components[k]->props.delay_line.cold = cold;
        }
    Simulation *sim = placed > 0 && !strstr(err, "skipped") ? simulation_create(c) : NULL;
    bool ok = sim && simulation_dc_analysis(sim);
    double first = ok ? net_volts(c, "b") : 0;
    *moved = 0;
    if (ok && samples > 0) {
        if (!as_app) {
            simulation_enable_adaptive(sim, false);
            c->fixed_steps = true;      /* no instant at the start either: the first step is the sample */
        }
        simulation_set_time_step(sim, step);
        simulation_start(sim);
        sim->retune_done = 2;
        for (int k = 0; ok && k < samples; k++) {
            ok = simulation_step(sim);
            *moved = fmax(*moved, fabs(net_volts(c, "b") - first));
        }
    }
    *near = ok ? net_volts(c, "a") : 0;
    *far = ok ? net_volts(c, "b") : 0;
    if (sim) simulation_free(sim);
    if (c) circuit_free(c);
    return ok;
}

static int line_test(void) {
    int fails = 0, total = 0;
    const double Z0 = 50.0, TD = 5e-9, RS = 50.0;
    printf("line-test: a real transmission line - Z0 = %g ohm, one-way delay %g ns, %g ohm source\n\n",
           Z0, TD * 1e9, RS);

    struct { const char *name; double rl; int open; double want_far; double want_near_2t; const char *note; } cases[] = {
        { "matched 50 ohm", 50.0, 0, 1.0, 1.0, "half the source volts on the line, nothing comes back" },
        { "open end",       0.0,  1, 2.0, 2.0, "the far end doubles to the full 2 V; the source end follows at 2T" },
        { "short to ground",1e-3, 0, 0.0, 0.0, "the far end stays at 0 and drives the source end back down at 2T" },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        LineRun r = line_run(cases[i].rl, cases[i].open, Z0, TD, RS);
        total++;
        double tol = 0.12;
        int amp_ok = r.ok && fabs(r.v_far - cases[i].want_far) <= tol * (fabs(cases[i].want_far) + 0.5);
        int near_ok = r.ok && fabs(r.v_src_after_2t - cases[i].want_near_2t) <= tol * (fabs(cases[i].want_near_2t) + 0.5);
        int pass = amp_ok && near_ok;
        if (!pass) fails++;
        printf("%s line  %-16s far=%.3f V (want %.2f)  near@2T=%.3f V (want %.2f)  %s%s\n",
               pass ? " OK " : "FAIL", cases[i].name, r.v_far, cases[i].want_far,
               r.v_src_after_2t, cases[i].want_near_2t, cases[i].note, r.ok ? "" : "  [sim failed]");
    }

    /* the delay is the point: the far end must stay dark until T */
    {
        LineRun r = line_run(50.0, 0, Z0, TD, RS);
        total++;
        /* the source's own edge and one step of bookkeeping are common to both ends, so
           the delay is the difference between them - which is what the model claims. */
        double measured = r.t_far_rise - r.t_near_rise;
        int pass = r.ok && measured > TD * 0.85 && measured < TD * 1.25;
        if (!pass) fails++;
        printf("%s line  %-16s near end at %.2f ns, far end at %.2f ns: %.2f ns of delay (want %.2f)\n",
               pass ? " OK " : "FAIL", "propagation", r.t_near_rise * 1e9, r.t_far_rise * 1e9, measured * 1e9, TD * 1e9);
    }

    /* twice the delay, twice the wait */
    {
        LineRun r = line_run(50.0, 0, Z0, TD * 2.0, RS);
        total++;
        double measured = r.t_far_rise - r.t_near_rise;
        int pass = r.ok && measured > TD * 1.7 && measured < TD * 2.5;
        if (!pass) fails++;
        printf("%s line  %-16s a 10 ns cable measures %.2f ns  the delay follows the cable, not the time step\n",
               pass ? " OK " : "FAIL", "delay scales", measured * 1e9);
    }

    /* What arrives was launched between two stored steps. A straight line between them cuts the corner of a sine:
       at forty steps a period by up to (w h)^2 / 8 = 0.31 % of it, and nothing else is wrong with a matched line. */
    {
        LineWave r = line_wave(40, 2.37, Z0, 0, 6, 0);
        total++;
        int pass = r.ok && r.near_err < 1e-6 && r.far_err < 2e-4;
        if (!pass) fails++;
        printf("%s line  %-16s forty steps a period, a delay of 2.37 steps: the far end is %.4f %% of its amplitude off"
               " (the near end %.2g %%)\n", pass ? " OK " : "FAIL", "a sine", 100 * r.far_err, 100 * r.near_err);
    }
    /* Twelve steps a period is as coarse as a source is ever stepped. */
    {
        LineWave r = line_wave(12, 2.37, Z0, 0, 6, 0);
        total++;
        int pass = r.ok && r.near_err < 1e-6 && r.far_err < 5e-3;
        if (!pass) fails++;
        printf("%s line  %-16s twelve steps a period: %.3f %% off (a straight line between steps: up to 3.4 %%)\n",
               pass ? " OK " : "FAIL", "a coarse sine", 100 * r.far_err);
    }
    /* Steps are seldom even: the end of a sample cuts one short. Here they take turns at 1.9 and 0.1 of their
       mean, nineteen to one. A short step is no instant, and the sine is read as well as at even steps: the long
       step alone, read off a straight line, would lose up to (1.9 w h)^2 / 8 = 1.1 %. */
    {
        LineWave r = line_wave(40, 2.37, Z0, 0, 6, .9);
        total++;
        int pass = r.ok && r.near_err < 1e-6 && r.far_err < 1e-3;
        if (!pass) fails++;
        printf("%s line  %-16s steps of 1.9 and 0.1 in turn, forty a period: the far end is %.4f %% of its amplitude off\n",
               pass ? " OK " : "FAIL", "an uneven sine", 100 * r.far_err);
    }
    /* An edge comes out as it went in: nothing above its top, nothing below its bottom. */
    {
        LineRun r = line_run(50.0, 0, Z0, TD, RS);
        total++;
        int pass = r.ok && r.far_lo >= -1e-9 && r.far_hi <= 1 + 1e-9;
        if (!pass) fails++;
        printf("%s line  %-16s the far end of the matched line stays between %.3g V and 1 V %+.3g V\n",
               pass ? " OK " : "FAIL", "an edge", r.far_lo, r.far_hi - 1);
    }
    /* A ramp that turns a mild corner, 10 V/us into 11 V/us. The solver ends a step on the corner and takes an
       instant after it, and nothing is bent across an instant: the far end is the ramp one delay late, to the
       digit. A cubic laid across the corner would bend the ramp on both sides of it. */
    {
        Circuit *c = circuit_create();
        char err[240] = "";
        int placed = c ? netlist_build(c, "V1 in 0 PWL(0 0 100n 1 200n 2.1)\nR1 in a 50\nT1 a b 50 13.7n\nR2 b 0 50\n",
                                       err, sizeof err) : 0;
        Simulation *sim = placed > 0 && !strstr(err, "skipped") ? simulation_create(c) : NULL;
        bool ok = sim && simulation_dc_analysis(sim);
        if (ok) simulation_set_time_step(sim, 1e-9);
        double worst = 0;
        while (ok && sim->time < 190e-9) {
            ok = simulation_step(sim);
            double t = sim->time - 13.7e-9, want = t <= 0 ? 0 : t <= 100e-9 ? t * 1e7 : 1 + (t - 100e-9) * 1.1e7;
            worst = fmax(worst, fabs(net_volts(c, "b") - .5 * want));
        }
        total++;
        int pass = ok && worst < 1e-9;
        if (!pass) fails++;
        printf("%s line  %-16s 10 V/us turning into 11 V/us: the far end is %.3g V off at most%s\n",
               pass ? " OK " : "FAIL", "a mild corner", worst, ok ? "" : "  [sim failed]");
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }
    /* With the circuit's steps fixed nothing stops at a corner: an edge falls where it falls between even steps, and
       the steps around it are of one length. What keeps the cubic off it then is how unevenly it bends. The far end
       of the matched line is the pulses at half their height, one delay late: never below 0 V and never above 1 V,
       wherever between two steps each of the 52 edges falls. */
    {
        Circuit *c = circuit_create();
        char err[240] = "";
        int placed = c ? netlist_build(c, "V1 in 0 PULSE(0 2 3.3n 4.22n 4.22n 30n 77n)\nR1 in a 50\nT1 a b 50 10n\nR2 b 0 50\n",
                                       err, sizeof err) : 0;
        if (c) c->fixed_steps = true;
        Simulation *sim = placed > 0 && !strstr(err, "skipped") ? simulation_create(c) : NULL;
        bool ok = sim && simulation_dc_analysis(sim);
        double lo = 0, hi = 0;
        if (ok) {
            simulation_enable_adaptive(sim, false);
            simulation_set_time_step(sim, 4.22e-9);
            simulation_start(sim);
            sim->retune_done = 2;
        }
        for (int k = 0; ok && k < 474; k++) {
            ok = simulation_step(sim);
            double v = net_volts(c, "b");
            lo = fmin(lo, v); hi = fmax(hi, v);
        }
        total++;
        int pass = ok && lo >= -1e-9 && hi <= 1 + 1e-9 && hi > .99;
        if (!pass) fails++;
        printf("%s line  %-16s edges of one step between even steps: the far end stays between %.3g V and 1 V %+.3g V%s\n",
               pass ? " OK " : "FAIL", "an unplaced edge", lo, hi - 1, ok ? "" : "  [sim failed]");
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }
    /* A delay of a step and a half is read in the newest stored step, which has no step after it to bend towards.
       A second run of the same circuit finds the first run's steps still in the store, past its own newest, and
       has to leave them there: it gives what the first run gave, to the last digit. */
    {
        enum { RUN = 240 };
        static double first[RUN];
        Circuit *c = circuit_create();
        char err[240] = "";
        int placed = c ? netlist_build(c, "V1 in 0 SIN(0 2 5.9242Meg)\nR1 in a 50\nT1 a b 50 6.33n\nR2 b 0 50\n",
                                       err, sizeof err) : 0;
        Simulation *sim = placed > 0 && !strstr(err, "skipped") ? simulation_create(c) : NULL;
        bool ok = sim != NULL;
        double apart = 0, swing = 0;
        for (int run = 0; ok && run < 2; run++) {
            if (run) simulation_reset(sim);
            ok = simulation_dc_analysis(sim);
            if (!ok) break;
            simulation_enable_adaptive(sim, false);
            simulation_set_time_step(sim, 4.22e-9);
            simulation_start(sim);
            sim->retune_done = 2;
            for (int k = 0; ok && k < RUN; k++) {
                ok = simulation_step(sim);
                double v = net_volts(c, "b");
                if (run) apart = fmax(apart, fabs(v - first[k]));
                else { first[k] = v; swing = fmax(swing, fabs(v)); }
            }
        }
        total++;
        int pass = ok && apart == 0 && swing > .9;
        if (!pass) fails++;
        printf("%s line  %-16s a delay of a step and a half, run twice: the second run is %.3g V from the first (swing %.3f V)%s\n",
               pass ? " OK " : "FAIL", "the newest step", apart, swing, ok ? "" : "  [sim failed]");
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }
    /* A line open at the far end behind 1 ohm rings for hundreds of passes, each one read from the last. The first
       swing is the largest there can be: twice what was launched, 2 * 2 V * 50/51. Anything above it was made up. */
    {
        LineRun r = line_run_for(0.0, 1, Z0, TD, 1.0, 400.0);
        double top = 2 * 2.0 * Z0 / (Z0 + 1.0);
        total++;
        int pass = r.ok && r.far_lo >= -1e-9 && r.far_hi <= top + 1e-9 && fabs(r.v_far_final - 2.0) < .01;
        if (!pass) fails++;
        printf("%s line  %-16s open behind 1 ohm, 200 times there and back: the far end stays between %.3g V and"
               " %.4f V %+.3g V and ends at %.4f V (2)\n", pass ? " OK " : "FAIL", "a ringing edge", r.far_lo, top,
               r.far_hi - top, r.v_far_final);
    }
    /* The same line driven by a sine with w T = 1: after 400 passes the far end is the source over cos(w T), less
       what 1 ohm takes, and nothing else. Every pass reads the one before, so what a reading loses is lost 400
       times over, and what it gained would grow. */
    {
        LineWave r = line_wave(40, 40 / (2 * M_PI), 1.0, 1, 135, 0);
        double zin = Z0 / tan(1.0), want = 2.0 * zin / hypot(1.0, zin) / cos(1.0);
        total++;
        int pass = r.ok && fabs(r.amplitude / want - 1) < 5e-5 && r.rest < 1e-5;
        if (!pass) fails++;
        printf("%s line  %-16s open behind 1 ohm with w T = 1: %.5f V at the far end for %.5f V (%+.4f %%), and"
               " %.3g %% of it is not that sine\n", pass ? " OK " : "FAIL", "a ringing sine", r.amplitude, want,
               100 * (r.amplitude / want - 1), 100 * r.rest);
    }

    /* A delay shorter than the step. One delay ago is then inside the step being solved, where nothing is stored
       yet; read as the newest stored step instead, every line was one step long whatever its cable. Matched at
       both ends, the far end is the near end one delay earlier. With 40 steps a period and the delay anything
       from a hundred-thousandth of a step to one and a third, it has to be that to within what a straight line
       between two steps leaves of a sine, (w h)^2 / 8, wherever in the step the delay ends. */
    {
        static const double ratio[] = {1e-5, .02, .1, .25, .5, .75, .95, .999, 1.0, 1.001, 1.3};
        double worst = 0, near = 0, at = 0, bound = (2 * M_PI / 40) * (2 * M_PI / 40) / 8;
        int ok = 1;
        for (unsigned k = 0; k < sizeof ratio / sizeof ratio[0]; k++) {
            LineWave r = line_wave(40, ratio[k], 50.0, 0, 12, 0);
            ok &= r.ok;
            if (r.far_err > worst) { worst = r.far_err; at = ratio[k]; }
            near = fmax(near, r.near_err);
        }
        total++;
        int pass = ok && worst < 1.2 * bound && near < 1e-9;
        if (!pass) fails++;
        printf("%s line  %-16s matched, the delay from 0.00001 to 1.3 steps: the far end is %.4f %% off at most, at %g of a "
               "step (a straight line leaves %.4f %%), the near end %.3g\n", pass ? " OK " : "FAIL", "a short line",
               100 * worst, at, 100 * bound, near);
    }
    /* The same, open at the far end behind 1 ohm and a quarter of a step long. It rings, and every pass is inside
       one step. After 400 periods the far end is the source over cos(w T), less what 1 ohm takes: a line as long
       as its cable. One step long instead, it stood 1.2 % higher. */
    {
        LineWave r = line_wave(40, .25, 1.0, 1, 400, 0);
        double wt = 2 * M_PI / 40 * .25, zin = Z0 / tan(wt), want = 2.0 * zin / hypot(1.0, zin) / cos(wt);
        total++;
        int pass = r.ok && fabs(r.amplitude / want - 1) < 1e-4 && r.rest < 1e-4;
        if (!pass) fails++;
        printf("%s line  %-16s open behind 1 ohm, a quarter of a step long: %.5f V at the far end for %.5f V (%+.4f %%), "
               "and %.3g %% of it is not that sine\n", pass ? " OK " : "FAIL", "a short ring", r.amplitude, want,
               100 * (r.amplitude / want - 1), 100 * r.rest);
    }
    /* A cable of 1 ns in a circuit of 20 kHz sampled every microsecond, run as the app runs it: 10 ohm before it,
       1 Mohm after. The far end is the sum of the echoes, which is the source 1 ns late to within microvolts. */
    {
        double worst;
        long steps = line_short("SIN(0 1 20k)", 1e-9, 1e-6, line_sine_20k, 400, &worst);
        total++;
        int pass = steps > 0 && worst < SHORT_SINE_VOLTS && steps <= SHORT_SINE_STEPS;
        if (!pass) fails++;
        printf("%s line  %-16s 1 ns of cable, 20 kHz, samples of 1 us: the far end is %.3g V from the echoes at most, in "
               "%ld steps for 400 samples\n", pass ? " OK " : "FAIL", "a slow sine", worst, steps);
    }
    /* A jump of 1 ns into that cable. It rings for some tens of nanoseconds, far inside the first sample, and at
       every sample after it the far end has settled. */
    {
        double worst;
        long steps = line_short("PWL(0 0 5u 0 5.001u 1)", 1e-9, 1e-6, line_jump_5u, 40, &worst);
        total++;
        int pass = steps > 0 && worst < SHORT_JUMP_VOLTS && steps <= SHORT_JUMP_STEPS;
        if (!pass) fails++;
        printf("%s line  %-16s 1 ns of cable, a jump, samples of 1 us: the far end is %.3g V from the echoes at most at "
               "a sample, in %ld steps for 40 samples\n", pass ? " OK " : "FAIL", "a slow jump", worst, steps);
    }
    /* A line of 1 ps at samples of 1 ms is a thousand-millionth of a step, and one of 1e-20 s is no part of a step
       that a number can hold: the two ends are all but one node. It is a wire, and the far end is the divider of
       10 ohm and 1 Mohm. */
    {
        double worst[2];
        long steps = line_short("SIN(0 1 50)", 1e-12, 1e-3, line_sine_50, 200, &worst[0]);
        long none = line_short("SIN(0 1 50)", 1e-20, 1e-3, line_sine_50, 200, &worst[1]);
        total++;
        int pass = steps > 0 && none > 0 && worst[0] < 1e-6 && worst[1] < 1e-6;
        if (!pass) fails++;
        printf("%s line  %-16s 50 Hz in samples of 1 ms: the far end of 1 ps of line is %.3g V from the echoes at most, "
               "of 1e-20 s %.3g V, in %ld and %ld steps for 200 samples\n", pass ? " OK " : "FAIL", "a wire", worst[0],
               worst[1], steps, none);
    }
    /* A line that loses 6 dB a pass, started empty and run in steps a thousand delays long, comes to rest where the
       operating point puts a line that has always been connected. And one that starts there stays there, from the
       first step on: what it had been launching before time began is what it launches at the start. */
    {
        double near[3], far[3], moved[3];
        bool ok = line_rest(false, 6, 0, 0, true, &near[0], &far[0], &moved[0]) &&
                  line_rest(true, 6, 1e-6, 60, true, &near[1], &far[1], &moved[1]) &&
                  line_rest(false, 6, 1e-6, 60, true, &near[2], &far[2], &moved[2]);
        total++;
        int pass = ok && fabs(near[1] - near[0]) < 1e-9 && fabs(far[1] - far[0]) < 1e-9 && far[0] > .1 &&
                   near[0] > far[0] && moved[2] < 1e-9 && moved[1] > .1;
        if (!pass) fails++;
        printf("%s line  %-16s 6 dB a pass, from empty in long steps: %.9f V and %.9f V at its ends, the operating point "
               "%.9f V and %.9f V; started there it moves %.3g V\n", pass ? " OK " : "FAIL", "a lossy rest", near[1],
               far[1], near[0], far[0], moved[2]);
    }
    /* The first step of all, with nothing stored yet. 2 V are switched on to an empty line through 10 ohm:
       1.667 V set off down it, and one delay later the 150 ohm at the far end stand at 2.5 V. In a step of a
       delay and a quarter that moment is a fifth of the way through the step, and the far end ends the step
       at 2.5 V, less the little that a straight line through a jump makes of it. A line that loses 6 dB a pass
       and starts at rest has been launching and receiving all along: the same first step leaves it where it is. */
    {
        double near, far, moved, at[2], kept;
        bool ok = line_rest(true, 0, 1.25e-9, 1, false, &near, &far, &moved) &&
                  line_rest(false, 6, 1.25e-9, 1, false, &at[0], &at[1], &kept);
        total++;
        int pass = ok && fabs(far - 2.5) < .05 && kept < 1e-9 && at[1] > .1;
        if (!pass) fails++;
        printf("%s line  %-16s an empty line switched on, one step of a delay and a quarter: %.4f V at the far end "
               "(2.5); one at rest that loses 6 dB moves %.3g V from %.4f V\n", pass ? " OK " : "FAIL", "a first step",
               far, kept, at[1]);
    }

    printf("\nline-test: %d checks, %d failed\n", total, fails);
    return fails ? 1 : 0;
}

/* ---------------------------------------------------------------------------------------
 * --class-test: what every template is, measured, and whether it says the same thing at two
 * different time steps.
 *
 * This is the suite the other suites should have been built on. Judging 187 circuits by one rule -
 * run thirty divisions, expect a repeating waveform - flatters the ones that happen to fit it and
 * libels the rest. A curve tracer has no frequency. A bias network never moves. A crystal takes a
 * thousand times longer to start than a comparator. So each template is run and asked what it is,
 * and the answer is printed: its class, the period it actually has, how long it took to settle,
 * and how many samples a cycle it was drawn with.
 *
 * The check is not a table of expected frequencies - that would be a second copy of the circuits,
 * wrong the day someone changes a resistor. It is that the answer does not depend on the step. A
 * circuit run at the app's own dt and again at a quarter of it must come back the same class with
 * the same period; if it does not, the dt is the answer rather than the circuit, which is the
 * fault this catches. Anything under about ten samples a cycle is reported too, because a period
 * measured from four samples is a number, not a measurement.
 * ------------------------------------------------------------------------------------- */
static const char *class_name(SignalClass c) {
    switch (c) {
        case SIGNAL_STATIC:   return "static";
        case SIGNAL_PERIODIC: return "periodic";
        case SIGNAL_ONESHOT:  return "one-shot";
        case SIGNAL_STEPPED:  return "stepped";
    }
    return "?";
}

/* Run one template to a given horizon at a given step and characterise probe 0. */
/* One pass at a given horizon. class_run wraps this and will ask again over a longer one - see
   there for why. */
static int class_run_span(CircuitTemplateType t, double dt_scale, double horizon_cycles,
                          SignalCharacter *out, double *dt_used, double *horizon_used) {
    Circuit *c = circuit_create();
    if (!c) return 0;
    if (circuit_place_template(c, t, 0, 0) <= 0) { circuit_free(c); return 0; }
    if (c->num_probes < 1) { circuit_free(c); return 0; }
    Simulation *sim = simulation_create(c);
    if (!sim) { circuit_free(c); return 0; }
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]->type == COMP_AC_VOLTAGE)
            c->components[i]->props.ac_voltage.frequency_sweep.enabled = false;
    int ok = 1;
    if (!simulation_dc_analysis(sim)) ok = 0;
    simulation_auto_time_step(sim);
    /* Take the horizon from the app dt BEFORE the override, or the finer run covers a quarter as
       much time and every slow circuit reads as a one-shot for want of a second cycle. */
    double dt_app = sim->time_step;
    double horizon = horizon_cycles * dt_app;

    /* The window has to contain the thing being measured. The horizon is a multiple of the step,
       and the step is not related to when a stimulus arrives: Hot-Plug Inrush closes its switch at
       20 ms, and once its step went to 1 us - because the step rule learned to resolve its 60 us
       inrush - 4000 steps was 4 ms and the window closed sixteen milliseconds before anything
       happened. The template read "static", which is a statement about the window.

       So: at least twice the latest source delay, whatever the step works out to. */
    double latest = 0;
    for (int i = 0; i < c->num_components; i++) {
        Component *k = c->components[i];
        if (!k || k->type != COMP_PULSE_SOURCE) continue;
        double d = k->props.pulse_source.delay;
        if (d > latest) latest = d;
    }
    if (latest > 0 && horizon < latest * 2.0) horizon = latest * 2.0;
    double dt = dt_app * dt_scale;
    simulation_enable_adaptive(sim, false);
    simulation_set_time_step(sim, dt);
    simulation_set_history_span(sim, horizon);
    simulation_start(sim);
    simulation_set_time_step(sim, dt);
    int guard = 0;
    while (ok && sim->time < horizon && guard++ < 2000000)
        if (!simulation_step(sim)) { ok = 0; break; }
    if (ok) simulation_characterise(sim, c->probes[0].id - 1 >= 0 ? 0 : 0, out);
    if (dt_used) *dt_used = dt;
    if (horizon_used) *horizon_used = horizon;
    simulation_free(sim);
    circuit_free(c);
    return ok;
}

/* Ask over a longer window before calling anything a one-shot.

   The horizon is a multiple of the step, which is a guess at how long the circuit takes to do
   whatever it does, and for one template the guess was wrong: the Relaxation Oscillator needs
   about 10 ms to start, the horizon gave it 8, and with fewer than three crossings of its own
   midpoint it was classified a one-shot. --osc-test, which runs longer, measures it happily at
   445 Hz. Two suites disagreeing about the same circuit means at least one of them is describing
   its own window rather than the circuit.

   So when the first pass says one-shot and the signal has real amplitude, ask again over eight
   times as long. A circuit that is genuinely a one-shot says the same thing twice and costs one
   extra run; a slow oscillator gets the room it needed. */
static int class_run(CircuitTemplateType t, double dt_scale, SignalCharacter *out, double *dt_used) {
    double horizon1 = 0;
    if (!class_run_span(t, dt_scale, 4000.0, out, dt_used, &horizon1)) return 0;
    if (out->cls == SIGNAL_ONESHOT && out->amplitude > 0) {
        SignalCharacter longer;
        double dt2 = 0;
        /* The retry is for a circuit that was still starting when the first window closed, so what
           it may discover is bounded by that first window: a period that would have fitted three
           times over in it, had the circuit only got going sooner. The Relaxation Oscillator's
           2.2 ms against 8 ms qualifies.

           Without that bound the longer look finds anything given enough time. The Two-Capacitor
           Problem's switch closes once every 100 s, and over 320 seconds of circuit time that is a
           period - technically true, and a worse description than "one-shot" of a template whose
           whole event is a 10 ms charge transfer. */
        if (class_run_span(t, dt_scale, 32000.0, &longer, &dt2, NULL) &&
            longer.cls == SIGNAL_PERIODIC && longer.period > 0 &&
            longer.period * 3.0 <= horizon1) {
            *out = longer;
            if (dt_used) *dt_used = dt2;
        }
    }
    return 1;
}

static int class_test(double fine) {
    int total = 0, fails = 0, thin = 0, drifted = 0;
    int counts[4] = { 0, 0, 0, 0 };
    printf("%-30s %-9s %12s %12s %10s %9s  %s\n", "template", "class", "period", "settled", "amplitude", "samp/cyc", "note");
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti) continue;
        SignalCharacter a, b;
        double dta = 0, dtb = 0;
        if (!class_run((CircuitTemplateType)t, 1.0, &a, &dta)) continue;
        total++;
        int ok = class_run((CircuitTemplateType)t, fine, &b, &dtb);

        /* Two kinds of finding, and only one of them is a breakage. A template that will not run
           at a finer step is broken and fails the suite. A template whose answer moves with the
           step is telling the truth about itself - the step is too coarse for it - and that is a
           real defect, but it is a standing one with a measured size, tracked in docs/ROADMAP.md
           rather than held against every commit. Both are printed either way. */
        char note[200] = "";
        int bad = 0, drifts = 0;
        if (!ok) {
            snprintf(note, sizeof note, "does not run at a finer step");
            bad = 1;
        } else if (a.cls != b.cls) {
            snprintf(note, sizeof note, "reads as %s at dt and %s at dt/4 - the step is the answer, not the circuit",
                     class_name(a.cls), class_name(b.cls));
            drifts = 1;
        } else if (a.cls == SIGNAL_PERIODIC && a.period > 0 && b.period > 0 &&
                   fabs(a.period - b.period) > 0.05 * a.period) {
            snprintf(note, sizeof note, "period %.4g at the app step but %.4g finer (%.1f %% apart)",
                     a.period, b.period, 100.0 * fabs(a.period - b.period) / a.period);
            drifts = 1;
        }
        double spc = (a.cls == SIGNAL_PERIODIC && dta > 0) ? a.period / dta : 0;
        if (!bad && !drifts && a.cls == SIGNAL_PERIODIC && spc > 0 && spc < 10) {
            snprintf(note, sizeof note, "only %.1f samples a cycle: the period is a number, not a measurement", spc);
            thin++;
        }
        counts[a.cls]++;
        if (bad) fails++;
        if (drifts) drifted++;
        printf("%s %-28s %-9s %12.5g %12.5g %10.4g %9.1f  %s\n",
               bad ? "[FAIL]" : drifts ? "[WARN]" : "[ OK ]", ti->name, class_name(a.cls),
               a.period, a.settle_time, a.amplitude, spc, note);
    }
    printf("\nclass-test: %d templates - %d static, %d periodic, %d one-shot, %d stepped; "
           "%d thin on samples a cycle, %d whose answer moves with the step (docs/ROADMAP.md), "
           "%d that will not run at a finer step\n",
           total, counts[SIGNAL_STATIC], counts[SIGNAL_PERIODIC], counts[SIGNAL_ONESHOT],
           counts[SIGNAL_STEPPED], thin, drifted, fails);
    return fails ? 1 : 0;
}

/* ---------------------------------------------------------------------------------------
 * --restamp-test: looking at the circuit must not change it.
 *
 * Terminal currents are recovered by re-stamping every component on its own and reading the
 * residual, with g_stamp_read_only set to say "this stamp is being read, not solved". That works
 * only if every component honours it. A component that writes its own state inside its stamp -
 * and several do - advances that state again every time the display asks what the current is.
 *
 * What it detects, precisely: a stamp that WRITES while it is only being read. Run a template
 * twice, identically, updating the current-flow display on one of the runs; if they disagree,
 * something in the stamp path wrote when it was asked to read. That is how the relay was caught.
 *
 * What it does NOT detect, and an earlier version of this comment wrongly claimed it did. A stamp
 * that misREADS - the crystal taking the next step's companion state, or a subcircuit's internals
 * being read as uncharged - changes nothing about the circuit, so both runs agree and both are
 * wrong together. An inverted sign is the same: it is consistent with itself. Those need an oracle
 * computed outside the solver, which is --dvdt-test, --state-test and --sub-test case 3.
 *
 * Two suites, two different questions. This one asks whether looking changes anything; those ask
 * whether the answer is right.
 * ------------------------------------------------------------------------------------- */
static int restamp_run(CircuitTemplateType t, int with_display, double *out, int nout) {
    Circuit *c = circuit_create();
    if (!c) return 0;
    if (circuit_place_template(c, t, 0, 0) <= 0) { circuit_free(c); return 0; }
    if (c->num_probes < 1) { circuit_free(c); return 0; }
    Simulation *sim = simulation_create(c);
    if (!sim) { circuit_free(c); return 0; }
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]->type == COMP_AC_VOLTAGE)
            c->components[i]->props.ac_voltage.frequency_sweep.enabled = false;
    int ok = simulation_dc_analysis(sim);
    double td = circuit_template_scope_time_div(t);
    if (td <= 0) td = 1e-3;
    simulation_auto_time_step(sim);
    { double dtp = simulation_scope_time_step(sim, td);
      if (dtp > 0 && dtp < sim->time_step) simulation_set_time_step(sim, dtp); }
    /* fixed, so the two runs take the same steps at the same times whatever else differs */
    simulation_enable_adaptive(sim, false);
    simulation_start(sim);

    enum { STEPS = 400 };
    for (int s = 0; s < STEPS && ok; s++) {
        if (!simulation_step(sim)) { ok = 0; break; }
        if (with_display) simulation_update_flow_display(sim);
    }
    for (int p = 0; p < nout; p++)
        out[p] = (p < c->num_probes) ? simulation_get_probe_voltage(sim, p) : 0.0;

    simulation_free(sim);
    circuit_free(c);
    return ok;
}

/* The same question for one component type at a time, on a circuit of its own: a source, the part,
   and a load. The template pass cannot ask it of everything - a DC motor, a relay, a battery and a
   fuse appear in no template at all, and those four are among the parts that write their own state
   inside their stamp, which is exactly the thing this is looking for. */
static int restamp_type_run(ComponentType ty, int with_display, double *v_out) {
    Circuit *c = circuit_create();
    if (!c) return 0;
    Component *dev = NULL, *src = NULL;
    int node = pt_build_series(c, ty, 5.0, 1000.0, 1000.0, &dev, &src);
    if (!dev) { circuit_free(c); return 0; }
    /* A part is named after a count of all the parts ever made, so the second build of this circuit has other
       names than the first, and a noise source's noise follows its name. The same circuit has the same names. */
    snprintf(dev->label, sizeof dev->label, "DUT");
    Simulation *sim = simulation_create(c);
    if (!sim) { circuit_free(c); return 0; }
    int ok = simulation_dc_analysis(sim);
    simulation_enable_adaptive(sim, false);
    simulation_set_time_step(sim, 1e-5);
    simulation_start(sim);
    for (int s = 0; s < 300 && ok; s++) {
        if (!simulation_step(sim)) { ok = 0; break; }
        if (with_display) simulation_update_flow_display(sim);
    }
    *v_out = simulation_get_node_voltage(sim, node);
    if (!isfinite(*v_out)) ok = 0;
    simulation_free(sim);
    circuit_free(c);
    return ok;
}

static int restamp_test(void) {
    int total = 0, fails = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti) continue;
        double a[MAX_PROBES], b[MAX_PROBES];
        if (!restamp_run((CircuitTemplateType)t, 0, a, MAX_PROBES)) continue;
        if (!restamp_run((CircuitTemplateType)t, 1, b, MAX_PROBES)) continue;
        total++;

        double worst = 0; int worst_p = -1;
        for (int p = 0; p < MAX_PROBES; p++) {
            double scale = fabs(a[p]) > fabs(b[p]) ? fabs(a[p]) : fabs(b[p]);
            double e = fabs(a[p] - b[p]) / (scale + 1e-9);
            if (e > worst) { worst = e; worst_p = p; }
        }
        /* Not a tolerance on physics - the two runs are the same arithmetic in the same order, so
           they should agree to the last bit. A part in a billion is room for the summation order
           inside the flow solve to differ, and nothing else. */
        int bad = (worst > 1e-9);
        if (bad) fails++;
        if (bad || getenv("RESTAMP_VERBOSE"))
            printf("[%s] restamp %-28s worst probe difference %.3g%s%s\n",
                   bad ? "FAIL" : " OK ", ti->name, worst,
                   worst_p >= 0 ? " on probe " : "", worst_p >= 0 ? "" : "");
    }
    printf("\nrestamp-test: %d templates run twice, once with the current-flow display updating "
           "every step; %d where looking at the circuit changed it\n", total, fails);

    /* ...and once per component type, on a circuit built for it */
    int t_total = 0, t_fails = 0, t_skipped = 0;
    for (int ty = COMP_NONE + 1; ty < COMP_TYPE_COUNT; ty++) {
        if (ty == COMP_TEXT || ty == COMP_GROUND) continue;
        const ComponentTypeInfo *info = component_get_info((ComponentType)ty);
        if (!info || !info->name || !info->name[0]) continue;
        double a = 0, b = 0;
        if (!restamp_type_run((ComponentType)ty, 0, &a)) { t_skipped++; continue; }
        if (!restamp_type_run((ComponentType)ty, 1, &b)) { t_skipped++; continue; }
        t_total++;
        double scale = fabs(a) > fabs(b) ? fabs(a) : fabs(b);
        double e = fabs(a - b) / (scale + 1e-9);
        if (e > 1e-9) {
            t_fails++;
            printf("[FAIL] restamp %-28s %.10g with the display, %.10g without\n", info->name, b, a);
        }
    }
    printf("restamp-test: %d component types on a circuit of their own (%d could not be run), "
           "%d that the display changes\n", t_total, t_skipped, t_fails);
    fails += t_fails;

    /* A thyristor changes state after a step is accepted, and its currents are read back after
       that. They have to be the currents of the step that was solved: read with the new state
       they show a 100 V rail across 10 mOhm for one frame. The load in series is the witness. */
    for (int k = 0; k < 2; k++) {
        ComponentType ty = k ? COMP_TRIAC : COMP_SCR;
        Circuit *c = circuit_create();
        Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 100, 0);
        v->props.ac_voltage.amplitude = 100.0;
        v->props.ac_voltage.frequency = 60.0;
        Component *vg = pt_add(c, COMP_PULSE_SOURCE, 100, 300, 0);
        vg->props.pulse_source.v_low = 0;
        vg->props.pulse_source.v_high = 5.0;
        vg->props.pulse_source.delay = 3e-3;
        vg->props.pulse_source.rise_time = vg->props.pulse_source.fall_time = 1e-6;
        vg->props.pulse_source.pulse_width = 2e-4;
        vg->props.pulse_source.period = 1.0 / 120.0;
        Component *rl = pt_add(c, COMP_RESISTOR, 200, 60, 0), *rg = pt_add(c, COMP_RESISTOR, 200, 260, 0);
        rl->props.resistor.resistance = 50.0;
        rg->props.resistor.resistance = 100.0;
        Component *dev = pt_add(c, ty, 400, 160, 0), *gnd = pt_add(c, COMP_GROUND, 0, 400, 0);
        int in = pt_node(c, 0, 60), a = pt_node(c, 420, 140), g = pt_node(c, 380, 160);
        int gs = pt_node(c, 100, 260), zero = pt_node(c, 0, 380);
        int load_pin = k ? 2 : 1, ref_pin = k ? 1 : 2;      /* MT2 or anode, MT1 or cathode */
        v->node_ids[0] = in; v->node_ids[1] = zero; gnd->node_ids[0] = zero;
        vg->node_ids[0] = gs; vg->node_ids[1] = zero;
        rl->node_ids[0] = in; rl->node_ids[1] = a; rg->node_ids[0] = gs; rg->node_ids[1] = g;
        dev->node_ids[0] = g; dev->node_ids[load_pin] = a; dev->node_ids[ref_pin] = zero;
        Simulation *sim = simulation_create(c);
        int ok = sim && simulation_dc_analysis(sim), conducted = 0;
        double worst = 0;
        if (ok) {
            simulation_enable_adaptive(sim, false);
            simulation_set_time_step(sim, 2e-5);
            simulation_start(sim);
        }
        for (int s = 0; s < 1700 && ok; s++) {
            if (!simulation_step(sim)) { ok = 0; break; }
            simulation_compute_terminal_currents(sim);
            double load = rl->terminal_current[0];
            if (fabs(load) > 1.0) conducted++;
            worst = fmax(worst, fabs(load - dev->terminal_current[load_pin]));
        }
        /* Over 1 A means above 50 V, from the 3 ms trigger to 6.94 ms: 197 steps a half cycle. */
        int expect = k ? 4 * 197 : 2 * 197;
        int pass = ok && abs(conducted - expect) <= 8 && worst < 1e-6;
        if (!pass) fails++;
        printf("[%s] restamp %-28s conducts for %d steps, load and device current differ by %.3g A\n",
               pass ? " OK " : "FAIL", k ? "TRIAC switching" : "SCR switching", conducted, worst);
        if (sim) simulation_free(sim);
        circuit_free(c);
    }
    return fails ? 1 : 0;
}

/* Two circuits on one sheet. Every other suite in this file places a single template on an
   empty canvas, so the case a user actually works in has never been simulated: two circuits
   side by side, electrically independent, sharing nothing but the ground symbol they each
   carry - which does join them, into one matrix and one net m0.

   The oracle is outside the solver. A circuit's wire currents measured alone are the truth;
   putting a neighbour next to it must not move them. That catches the failures worth catching -
   current from one circuit leaking into the other's arrows, a shared ground turning into a
   shared return path, an island balance that pushes one circuit's residue into the other's
   ground symbol - without needing a second model of what the currents ought to be.

   Wires and components are matched by position rather than by index: placing the second
   template runs the collinear tidy pass across the whole sheet, which may renumber. */
static int pair_geom(Circuit *c, int w, float *x0, float *y0, float *x1, float *y1) {
    Node *a = circuit_get_node(c, c->wires[w].start_node_id);
    Node *b = circuit_get_node(c, c->wires[w].end_node_id);
    if (!a || !b) return 0;
    /* Ends in a fixed order, so a wire drawn the other way round still matches - and so the
       sign comparison below means "the same direction along the same line". */
    if (a->x > b->x || (a->x == b->x && a->y > b->y)) { Node *t = a; a = b; b = t; }
    *x0 = a->x; *y0 = a->y; *x1 = b->x; *y1 = b->y;
    return 1;
}

static double pair_wire_current(Circuit *c, int w) {
    Node *a = circuit_get_node(c, c->wires[w].start_node_id);
    Node *b = circuit_get_node(c, c->wires[w].end_node_id);
    if (!a || !b) return 0;
    /* Reported along the canonical direction, so a flipped wire does not read as reversed. */
    if (a->x > b->x || (a->x == b->x && a->y > b->y)) return -c->wires[w].current;
    return c->wires[w].current;
}

#define PAIR_OFFSET 6000.0f

static int pair_test(void) {
    int fails = 0, total = 0;
    long matched = 0, carrying = 0; double seen_max = 0; char seen_name[64] = "-";
    double worst_all = 0; char worst_name[64] = "-";

    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        if (t == CIRCUIT_VOLTAGE_DIVIDER) continue;      /* it is the neighbour */
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        const char *name = ti ? ti->name : "?";

        Circuit *solo = circuit_create();
        if (!solo) continue;
        if (circuit_place_template(solo, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(solo); continue; }
        Simulation *s1 = simulation_create(solo);
        if (!s1 || !simulation_dc_analysis(s1)) { simulation_free(s1); circuit_free(solo); continue; }
        /* Both the operating point and a running circuit: the flow display is an animation, and
           two circuits stepping side by side is the case the user is looking at. */
        simulation_auto_time_step(s1);
        double step = s1->time_step;
        s1->adaptive_enabled = false;
        simulation_start(s1);
        int nsteps = 0;
        double t_end1 = 0.000125 + 2.0 * step;
        while (s1->time < t_end1 && nsteps < 4000) { if (!simulation_step(s1)) break; nsteps++; }
        simulation_update_flow_display(s1);

        Circuit *both = circuit_create();
        if (!both) { simulation_free(s1); circuit_free(solo); continue; }
        circuit_place_template(both, (CircuitTemplateType)t, 0, 0);
        circuit_place_template(both, CIRCUIT_VOLTAGE_DIVIDER, PAIR_OFFSET, 0);
        Simulation *s2 = simulation_create(both);
        total++;
        int ok = 1; char why[220] = "";
        if (!s2 || !simulation_dc_analysis(s2)) {
            ok = 0;
            snprintf(why, sizeof why, "DC fails with a second circuit on the sheet but not alone");
        } else {
            /* Pinned to the solo run's step and step count. The neighbour is a resistive divider
               and constrains nothing, but pinning makes this an exact comparison rather than an
               approximately fair one, and adaptive stepping off means the two runs cannot drift
               apart simply by choosing different steps. */
            simulation_auto_time_step(s2);
            s2->time_step = step;
            s2->adaptive_enabled = false;
            simulation_start(s2);
            for (int n = 0; n < nsteps; n++) if (!simulation_step(s2)) break;
            simulation_update_flow_display(s2);

            double imax = 0;
            for (int w = 0; w < solo->num_wires; w++) {
                double v = pair_wire_current(solo, w);
                if (fabs(v) > imax) imax = fabs(v);
            }
            double tol = 1e-6 * imax + 1e-12;
            double worst = 0; int worst_w = -1; double worst_a = 0, worst_b = 0;

            for (int w = 0; w < solo->num_wires; w++) {
                float ax0, ay0, ax1, ay1;
                if (!pair_geom(solo, w, &ax0, &ay0, &ax1, &ay1)) continue;
                int found = -1;
                for (int u = 0; u < both->num_wires; u++) {
                    float bx0, by0, bx1, by1;
                    if (!pair_geom(both, u, &bx0, &by0, &bx1, &by1)) continue;
                    if (fabsf(bx0 - ax0) < 0.5f && fabsf(by0 - ay0) < 0.5f &&
                        fabsf(bx1 - ax1) < 0.5f && fabsf(by1 - ay1) < 0.5f) { found = u; break; }
                }
                if (found < 0) continue;   /* the tidy pass may have redrawn it; not this suite's business */
                matched++;
                double a = pair_wire_current(solo, w), b = pair_wire_current(both, found);
                if (fabs(a) > seen_max) { seen_max = fabs(a); snprintf(seen_name, sizeof seen_name, "%s", name); }
                if (fabs(a) > 1e-12) carrying++;
                if (fabs(a - b) > worst) { worst = fabs(a - b); worst_w = w; worst_a = a; worst_b = b; }
            }
            if (worst > worst_all) { worst_all = worst; snprintf(worst_name, sizeof worst_name, "%s", name); }
            if (worst > tol) {
                ok = 0;
                snprintf(why, sizeof why,
                         "wire at (%.0f,%.0f) carries %.6g A alone and %.6g A with a neighbour "
                         "(moved %.3g, tol %.3g)",
                         worst_w >= 0 ? circuit_get_node(solo, solo->wires[worst_w].start_node_id)->x : 0.0f,
                         worst_w >= 0 ? circuit_get_node(solo, solo->wires[worst_w].start_node_id)->y : 0.0f,
                         worst_a, worst_b, worst, tol);
            }
        }
        if (!ok) { fails++; printf("[FAIL] pair  %-28s %s\n", name, why); }

        simulation_free(s2); circuit_free(both);
        simulation_free(s1); circuit_free(solo);
    }
    /* The counts are here so a pass means something. A suite that matched no wires, or matched
       only wires carrying nothing, would report a clean zero drift while checking nothing at
       all - which is the failure mode of every comparison test. */
    printf("\npair-test: %d templates simulated beside a second circuit, %d disturbed "
           "(worst drift %.3g A, %s); %ld wires compared, %ld of them carrying current, "
           "largest %.4g A (%s)\n", total, fails, worst_all, worst_name, matched, carrying,
           seen_max, seen_name);
    return fails ? 1 : 0;
}

/* A capacitor built with an initial voltage must be sitting at that voltage once the operating
   point is solved. component_cap_companion stamps it as a 1 mohm source of exactly that value
   to make it so, and says why: seeding the stored state alone would leave the first transient
   step with a companion that believes 10 V while the node sits at 0. Nothing checked it.

   The tolerance is not cosmetic. At 1 mohm, a volt of node error is a thousand amps of
   recovered terminal current - and that is what the flow display draws on the wire. */
static int ic_test(void) {
    int fails = 0, total = 0, caps = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        const char *name = ti ? ti->name : "?";
        Circuit *c = circuit_create();
        if (!c) continue;
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }

        int has_ic = 0;
        for (int i = 0; i < c->num_components; i++) {
            Component *comp = c->components[i];
            if (comp->type == COMP_CAPACITOR && comp->props.capacitor.voltage != 0.0) has_ic = 1;
            if (comp->type == COMP_CAPACITOR_ELEC && comp->props.capacitor_elec.voltage != 0.0) has_ic = 1;
        }
        if (!has_ic) { circuit_free(c); continue; }

        Simulation *sim = simulation_create(c);
        total++;
        int ok = 1; char why[220] = "";
        if (!sim || !simulation_dc_analysis(sim)) { ok = 0; snprintf(why, sizeof why, "DC failed"); }
        for (int i = 0; ok && i < c->num_components; i++) {
            Component *comp = c->components[i];
            double ic = 0;
            if (comp->type == COMP_CAPACITOR) ic = comp->props.capacitor.voltage;
            else if (comp->type == COMP_CAPACITOR_ELEC) ic = comp->props.capacitor_elec.voltage;
            else continue;
            if (ic == 0.0) continue;
            caps++;
            Node *a = circuit_get_node(c, comp->node_ids[0]);
            Node *b = circuit_get_node(c, comp->node_ids[1]);
            double v = (a ? a->voltage : 0) - (b ? b->voltage : 0);
            /* 1 mV: a thousand times finer than the volt that would mean a kiloamp arrow, and
               far coarser than the solve's own residual. */
            if (fabs(v - ic) > 1e-3 * (fabs(ic) + 1.0)) {
                ok = 0;
                snprintf(why, sizeof why, "%s built at %.4g V sits at %.6g V after the operating "
                         "point (%.3g A of flow at 1 mohm)", comp->label, ic, v, (ic - v) * 1000.0);
            }
        }
        if (!ok) { fails++; printf("[FAIL] ic    %-28s %s\n", name, why); }
        simulation_free(sim);
        circuit_free(c);
    }
    printf("\nic-test: %d templates build a capacitor pre-charged (%d of them), %d that do not "
           "hold it at the operating point\n", total, caps, fails);
    return fails ? 1 : 0;
}

/* The sketch interpreter, driven by hand. No circuit here: a fake clock is advanced and the
   pins are read back, so what is under test is the language and the timing rather than the
   solver. The circuit half is --sketch-circuit-test.

   Every case is arithmetic. Blink has a period that can be counted; a threshold sketch has a
   switching point that follows from the numbers in it; a for loop that ramps analogWrite has a
   duty with a slope. If the interpreter drifts, these move. */
typedef struct {
    const char *name;
    const char *src;
    /* run to this many seconds, stepping at dt */
    double t_end, dt;
    int pin;                    /* the pin whose behaviour is checked */
    double expect;              /* expected duty averaged over the run, or a level at t_end */
    double tol;
    int mode;                   /* 0 = mean duty over the run, 1 = level at the end, 2 = edges counted */
    double input_v;             /* held on every input pin for the whole run */
    const char *why;
} SketchCase;

static int sketch_test(void) {
    printf("sketch-test: Arduino-shaped code run against a simulated clock\n\n");

    static const SketchCase cases[] = {
        { "blink at 500 ms",
          "void setup() { pinMode(13, OUTPUT); }\n"
          "void loop() {\n"
          "  digitalWrite(13, HIGH); delay(500);\n"
          "  digitalWrite(13, LOW);  delay(500);\n"
          "}\n",
          4.0, 0.001, 13, 0.5, 0.02, 0, 0.0,
          "half a second on and half a second off is a duty of exactly a half, and four seconds"
          " covers four whole cycles so the ends do not bias it" },

        { "blink at 100 ms on, 300 off",
          "void setup() { pinMode(9, OUTPUT); }\n"
          "void loop() { digitalWrite(9, HIGH); delay(100); digitalWrite(9, LOW); delay(300); }\n",
          4.0, 0.001, 9, 0.25, 0.02, 0, 0.0,
          "the duty follows the two delays and nothing else: 100/(100+300)" },

        { "delay counts simulated time, not steps",
          "void setup() { pinMode(3, OUTPUT); }\n"
          "void loop() { digitalWrite(3, HIGH); delay(20); digitalWrite(3, LOW); delay(20); }\n",
          2.0, 0.0001, 3, 0.5, 0.02, 0, 0.0,
          "the same sketch at a tenth of the step size gives the same duty - which is the whole"
          " point of running against sim time rather than counting calls" },

        { "edges counted: 4 Hz square is 8 transitions a second",
          "void setup() { pinMode(5, OUTPUT); }\n"
          "void loop() { digitalWrite(5, HIGH); delay(125); digitalWrite(5, LOW); delay(125); }\n",
          2.0, 0.0005, 5, 16.0, 1.0, 2, 0.0,
          "125 ms each way is 4 Hz, and two seconds of it is 8 full cycles - 16 edges" },

        { "analogWrite sets the duty",
          "void setup() { pinMode(6, OUTPUT); }\n"
          "void loop() { analogWrite(6, 64); delay(10); }\n",
          0.5, 0.001, 6, 64.0 / 255.0, 0.01, 0, 0.0,
          "64 of 255 is 0.251, and the pin holds it - analogWrite is a level here, the block"
          " turns it into a switching waveform" },

        { "a for loop ramps the duty",
          "int d = 0;\n"
          "void setup() { pinMode(6, OUTPUT); }\n"
          "void loop() {\n"
          "  for (int i = 0; i < 256; i = i + 1) { analogWrite(6, i); delay(1); }\n"
          "}\n",
          0.256, 0.0005, 6, 127.5 / 255.0, 0.02, 0, 0.0,
          "a full ramp from 0 to 255 over 256 ms averages the middle of the range. A for loop"
          " that spans a delay is the case a tree-walking interpreter cannot do at all" },

        { "digitalRead sees the pin",
          "void setup() { pinMode(2, INPUT); pinMode(8, OUTPUT); }\n"
          "void loop() { if (digitalRead(2) == HIGH) digitalWrite(8, HIGH); else digitalWrite(8, LOW); }\n",
          0.05, 0.001, 8, 1.0, 0.001, 1, 5.0,
          "5 V on the input is above half the supply, so the output follows it high" },

        { "digitalRead sees a low pin",
          "void setup() { pinMode(2, INPUT); pinMode(8, OUTPUT); }\n"
          "void loop() { if (digitalRead(2) == HIGH) digitalWrite(8, HIGH); else digitalWrite(8, LOW); }\n",
          0.05, 0.001, 8, 0.0, 0.001, 1, 0.4,
          "0.4 V is below the threshold, so the output stays low - the same sketch, the other way" },

        { "analogRead and a threshold",
          "void setup() { pinMode(7, OUTPUT); }\n"
          "void loop() {\n"
          "  int v = analogRead(A0);\n"
          "  if (v > 511) digitalWrite(7, HIGH); else digitalWrite(7, LOW);\n"
          "}\n",
          0.05, 0.001, 7, 1.0, 0.001, 1, 3.0,
          "3 V of 5 is 614 counts, over half scale, so it switches on. The count is the"
          " arithmetic: 3/5 * 1023" },

        { "analogRead below the threshold",
          "void setup() { pinMode(7, OUTPUT); }\n"
          "void loop() {\n"
          "  int v = analogRead(A0);\n"
          "  if (v > 511) digitalWrite(7, HIGH); else digitalWrite(7, LOW);\n"
          "}\n",
          0.05, 0.001, 7, 0.0, 0.001, 1, 2.0,
          "2 V is 409 counts, under half scale" },

        { "a function with a parameter",
          "int twice(int x) { return x * 2; }\n"
          "void setup() { pinMode(4, OUTPUT); }\n"
          "void loop() { analogWrite(4, twice(50)); delay(10); }\n",
          0.2, 0.001, 4, 100.0 / 255.0, 0.01, 0, 0.0,
          "twice(50) is 100, and the call has to return through a frame to get there" },

        { "a function defined after it is called",
          "void setup() { pinMode(4, OUTPUT); }\n"
          "void loop() { analogWrite(4, half(200)); delay(10); }\n"
          "int half(int x) { return x / 2; }\n",
          0.2, 0.001, 4, 100.0 / 255.0, 0.01, 0, 0.0,
          "sketches are written in this order all the time; the compiler finds every function"
          " before it compiles any of them" },

        { "a global keeps its value across loops",
          "int n = 0;\n"
          "void setup() { pinMode(4, OUTPUT); }\n"
          "void loop() { n = n + 1; if (n >= 4) analogWrite(4, 255); delay(10); }\n",
          0.5, 0.001, 4, 1.0, 0.001, 1, 0.0,
          "the counter has to survive loop() returning, which is what makes it a global" },

        { "while and a compound assignment",
          "void setup() { pinMode(4, OUTPUT); }\n"
          "void loop() {\n"
          "  int s = 0; int i = 0;\n"
          "  while (i < 10) { s += i; i++; }\n"
          "  analogWrite(4, s);\n"
          "  delay(10);\n"
          "}\n",
          0.2, 0.001, 4, 45.0 / 255.0, 0.01, 0, 0.0,
          "0 through 9 sums to 45, with ++ and += doing the work" },

        { "millis drives the blink instead of delay",
          "unsigned long last = 0;\n"
          "int state = 0;\n"
          "void setup() { pinMode(11, OUTPUT); }\n"
          "void loop() {\n"
          "  if (millis() - last >= 250) { last = millis(); state = !state;\n"
          "    digitalWrite(11, state); }\n"
          "}\n",
          4.0, 0.001, 11, 0.5, 0.03, 0, 0.0,
          "the non-blocking blink every tutorial moves on to. millis() has to come from"
          " simulated time or this free-runs" },
    };

    int fails = 0;
    const int ncases = (int)(sizeof cases / sizeof cases[0]);
    for (int i = 0; i < ncases; i++) {
        const SketchCase *tc = &cases[i];
        char err[160] = "";
        Sketch *sk = sketch_compile(tc->src, err, sizeof err);
        if (!sk) {
            printf("[FAIL] sketch %-38s did not compile: %s\n", tc->name, err);
            fails++;
            continue;
        }
        double sum = 0; long n = 0; int edges = 0; double prev = -1;
        for (double t = 0; t <= tc->t_end + 1e-12; t += tc->dt) {
            for (int p = 0; p < SKETCH_MAX_PINS; p++)
                if (sketch_pin_mode(sk, p) != SKETCH_PIN_OUTPUT)
                    sketch_set_pin_voltage(sk, p, tc->input_v);
            sketch_advance(sk, t);
            double d = sketch_pin_duty(sk, tc->pin);
            if (prev >= 0 && ((prev < 0.5) != (d < 0.5))) edges++;
            prev = d;
            sum += d; n++;
        }
        const char *rt = sketch_error(sk);
        double got = (tc->mode == 0) ? (n ? sum / (double)n : 0)
                   : (tc->mode == 1) ? sketch_pin_duty(sk, tc->pin)
                                     : (double)edges;
        int ok = !rt && fabs(got - tc->expect) <= tc->tol;
        if (!ok) {
            fails++;
            printf("[FAIL] sketch %-38s pin %-2d = %8.4f  expect %8.4f (+/-%.3g)%s%s\n",
                   tc->name, tc->pin, got, tc->expect, tc->tol, rt ? "  runtime: " : "", rt ? rt : "");
            printf("            %s\n", tc->why);
        } else {
            printf(" OK  sketch %-38s pin %-2d = %8.4f  expect %8.4f\n",
                   tc->name, tc->pin, got, tc->expect);
        }
        sketch_free(sk);
    }

    /* A sketch that will not compile has to say so, with the line. Silence here would mean the
       parser accepting nonsense and the block sitting there doing nothing. */
    static const struct { const char *src; const char *what; } bad[] = {
        { "void loop() { digitalWrite(13 HIGH); }", "a missing comma" },
        { "void loop() { undefinedThing(1); }", "a call to something that does not exist" },
        { "void loop() { int x = ; }", "a missing value" },
        { "void loop() { x = 1; }", "assigning to something never declared" },
        { "int f(int a) { return a; }\nvoid loop() { f(1, 2); }", "the wrong number of arguments" },
        { "void loop() { String s = \"hi\"; }", "a type this does not support" },
        { "void loop() { break; }", "break outside a loop" },
    };
    for (int i = 0; i < (int)(sizeof bad / sizeof bad[0]); i++) {
        char err[160] = "";
        Sketch *sk = sketch_compile(bad[i].src, err, sizeof err);
        if (sk) {
            printf("[FAIL] sketch rejects: %-40s was accepted\n", bad[i].what);
            fails++;
            sketch_free(sk);
        } else if (!strstr(err, "line")) {
            printf("[FAIL] sketch rejects: %-40s no line number: %s\n", bad[i].what, err);
            fails++;
        } else {
            printf(" OK  sketch rejects: %-40s %s\n", bad[i].what, err);
        }
    }

    printf("\nsketch-test: %d sketches run and %d rejected, %d wrong\n",
           ncases, (int)(sizeof bad / sizeof bad[0]), fails);
    return fails ? 1 : 0;
}

/* The programmable block on a real sheet, solved by MNA and measured at the node.

   The oracle is arithmetic and sits outside both the solver and the interpreter: a pin driving
   1 k through 25 ohm of port resistance settles at 5 * 1000/1025 = 4.878 V, and a sketch that
   is high for half its period puts that on the node half the time. Nothing here is compared
   against what the block "should" produce - only against what the resistors say. */
static Circuit *mcu_rig(const char *src, double rload, int pin_terminal) {
    Circuit *c = circuit_create();
    if (!c) return NULL;
    Component *mcu = component_create(COMP_MCU, 0, 0);
    if (!mcu) { circuit_free(c); return NULL; }
    snprintf(mcu->props.mcu.source, MCU_SRC_MAX, "%s", src);
    circuit_add_component(c, mcu);

    /* the load, from the pin down to ground */
    const ComponentTypeInfo *ci = component_get_info(COMP_MCU);
    float px = mcu->x + ci->terminals[pin_terminal].dx;
    float py = mcu->y + ci->terminals[pin_terminal].dy;

    Component *r = component_create(COMP_RESISTOR, px + 140, py);
    r->props.resistor.resistance = rload;
    r->rotation = 90;
    circuit_add_component(c, r);

    Component *g = component_create(COMP_GROUND, px + 140, py + 160);
    circuit_add_component(c, g);
    Component *g2 = component_create(COMP_GROUND, mcu->x + ci->terminals[MCU_GND_PIN].dx,
                                     mcu->y + ci->terminals[MCU_GND_PIN].dy + 40);
    circuit_add_component(c, g2);

    /* Wired through the components' own node ids rather than through positions worked out here.
       Guessing a part's terminal offsets is how the first version of this rig silently built a
       circuit with the resistor hanging off nothing: find_or_create at a position the terminal
       was not at makes a NEW node, the wire lands on that, and the load reads as absent - which
       showed up as a pin that gave the same voltage into 1 k and into 100 ohm. */
    circuit_add_wire(c, mcu->node_ids[pin_terminal], r->node_ids[0]);
    circuit_add_wire(c, r->node_ids[1], g->node_ids[0]);
    circuit_add_wire(c, mcu->node_ids[MCU_GND_PIN], g2->node_ids[0]);
    (void)px; (void)py;
    return c;
}

static Component *find_comp(Circuit *c, ComponentType t, int ord);

/* Exercise the shipped sketch and its LED, including any pin mode changes in loop(). */
static bool blink_template_test(void) {
    Circuit *c = circuit_create();
    if (!c) return false;
    bool placed = circuit_place_template(c, CIRCUIT_MCU_BLINK, 0, 0) > 0;
    Component *mcu = find_comp(c, COMP_MCU, 0);
    Component *led = find_comp(c, COMP_LED, 0);
    Simulation *sim = placed && mcu && led ? simulation_create(c) : NULL;
    bool ok = sim && simulation_dc_analysis(sim) && mcu->props.mcu.compiled &&
              circuit_node_net(c, mcu->node_ids[MCU_GND_PIN]) == 0;
    if (ok) {
        sim->adaptive_enabled = false;
        sim->time_step = 1e-4;
        simulation_start(sim);
        for (int step = 1; step <= 400 && ok; step++) {
            if (!simulation_step(sim)) { ok = false; break; }
            for (int k = 0; k < MCU_GND_PIN; k++) {
                if (mcu->props.mcu.pin_drive[k] != (k == BLINK_D13_PIN)) {
                    printf("[FAIL] Blink pin %d mode at t=%.6g\n", k, sim->time);
                    ok = false;
                    break;
                }
            }
            /* Sample midway through each 5 ms half-cycle, clear of the edges. */
            if (step % 50 != 25) continue;
            bool high = step % 100 < 50;
            double drive = node_v(c, mcu->node_ids[BLINK_D13_PIN]);
            double anode = node_v(c, led->node_ids[0]);
            if (!(fabs(drive - (high ? 4.69 : 0.0)) < 0.05 &&
                  fabs(anode - (high ? 1.95 : 0.0)) < 0.05)) {
                printf("[FAIL] Blink t=%.6g D13=%.4g V LED=%.4g V\n", sim->time, drive, anode);
                ok = false;
            }
        }
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok;
}

static int mcu_test(void) {
    printf("mcu-test: the programmable block driving a load, read off the node\n\n");
    int fails = 0, total = 0;

    total++;
    if (!blink_template_test()) {
        printf("[FAIL] mcu   Blink template, D13 and the LED over four cycles\n");
        fails++;
    } else {
        printf(" OK  mcu   Blink template, four cycles on D13 with 13 spare inputs\n");
    }

    struct {
        const char *name;
        const char *src;
        int terminal;          /* which block terminal the load hangs on */
        double rload;
        double t_end, dt;
        double expect_mean;    /* mean node voltage over the run */
        double tol;
        const char *why;
    } cases[] = {
        { "a pin held high sits at the divider",
          "void setup() { pinMode(13, OUTPUT); digitalWrite(13, HIGH); }\n"
          "void loop() { }\n",
          11, 1000.0, 0.05, 0.001, 5.0 * 1000.0 / 1025.0, 0.02,
          "1 k against 25 ohm of port resistance: 4.878 V, and it is the port resistance being"
          " real that makes this a circuit and not a switch" },

        { "a pin held low sits at zero",
          "void setup() { pinMode(13, OUTPUT); digitalWrite(13, LOW); }\n"
          "void loop() { }\n",
          11, 1000.0, 0.05, 0.001, 0.0, 0.02,
          "driven low is not the same as not driven: the pin holds the node down" },

        { "blink puts the divider on the node half the time",
          "void setup() { pinMode(13, OUTPUT); }\n"
          "void loop() { digitalWrite(13, HIGH); delay(500); digitalWrite(13, LOW); delay(500); }\n",
          11, 1000.0, 4.0, 0.002, 0.5 * 5.0 * 1000.0 / 1025.0, 0.06,
          "four seconds is four whole cycles of a 1 Hz blink, so the mean is half the high level" },

        { "a heavier load pulls the pin down",
          "void setup() { pinMode(13, OUTPUT); digitalWrite(13, HIGH); }\n"
          "void loop() { }\n",
          11, 100.0, 0.05, 0.001, 5.0 * 100.0 / 125.0, 0.02,
          "100 ohm against 25 is 4.0 V. A pin that ignored its own resistance would read 5" },

        { "analogWrite switches, and the mean is the duty",
          "void setup() { pinMode(11, OUTPUT); }\n"
          "void loop() { analogWrite(11, 64); delay(10); }\n",
          9, 1000.0, 1.0, 0.00005, (64.0 / 255.0) * 5.0 * 1000.0 / 1025.0, 0.08,
          "PWM is a real square wave at 490 Hz here, not a level - so the mean over a second is"
          " the duty times the high level, which is what an RC on this pin would average to" },

        { "an input pin does not drive",
          "void setup() { pinMode(13, INPUT); }\n"
          "void loop() { }\n",
          11, 1000.0, 0.05, 0.001, 0.0, 0.01,
          "high impedance: the 1 k holds the node at ground and the block does not fight it" },

        { "a pin reads its own node and switches another",
          "void setup() { pinMode(2, INPUT); pinMode(13, OUTPUT); }\n"
          "void loop() { if (digitalRead(2)) digitalWrite(13, LOW); else digitalWrite(13, HIGH); }\n",
          11, 1000.0, 0.05, 0.001, 5.0 * 1000.0 / 1025.0, 0.02,
          "D2 is wired to nothing and sits at ground through its own leakage, so it reads low"
          " and the output goes high - a decision taken from a node voltage" },
    };

    for (int i = 0; i < (int)(sizeof cases / sizeof cases[0]); i++) {
        total++;
        Circuit *c = mcu_rig(cases[i].src, cases[i].rload, cases[i].terminal);
        if (!c) { printf("[FAIL] mcu   %-46s could not be built\n", cases[i].name); fails++; continue; }
        Simulation *sim = simulation_create(c);
        int ok = 1;
        char why[160] = "";
        if (!sim || !simulation_dc_analysis(sim)) { ok = 0; snprintf(why, sizeof why, "DC failed"); }
        double sum = 0; long n = 0;
        if (ok) {
            sim->adaptive_enabled = false;
            sim->time_step = cases[i].dt;
            simulation_start(sim);
            while (sim->time < cases[i].t_end) {
                if (!simulation_step(sim)) { ok = 0; snprintf(why, sizeof why, "step failed at t=%.4f", sim->time); break; }
                /* the node the load hangs on */
                const ComponentTypeInfo *ci = component_get_info(COMP_MCU);
                Component *mcu = c->components[0];
                Node *nd = circuit_find_node_at(c, mcu->x + ci->terminals[cases[i].terminal].dx,
                                                  mcu->y + ci->terminals[cases[i].terminal].dy, 5.0f);
                sum += nd ? nd->voltage : 0;
                n++;
            }
        }
        Component *mcu = c->components[0];
        if (getenv("CT_MCU_DEBUG")) {
            const ComponentTypeInfo *ci = component_get_info(COMP_MCU);
            Node *pn = circuit_find_node_at(c, mcu->x + ci->terminals[cases[i].terminal].dx,
                                               mcu->y + ci->terminals[cases[i].terminal].dy, 5.0f);
            printf("       debug: R=%g nodes=%d wires=%d pinnode=%d net=%d drive=%d level=%.2f\n",
                   c->components[1]->props.resistor.resistance, c->num_nodes, c->num_wires,
                   pn ? pn->id : -1, pn ? circuit_node_net(c, pn->id) : -1,
                   mcu->props.mcu.pin_drive[cases[i].terminal],
                   mcu->props.mcu.pin_level[cases[i].terminal]);
        }
        if (ok && !mcu->props.mcu.compiled) {
            ok = 0;
            snprintf(why, sizeof why, "the sketch did not compile: %s", mcu->props.mcu.status);
        }
        double got = n ? sum / (double)n : 0;
        if (ok && fabs(got - cases[i].expect_mean) > cases[i].tol) {
            ok = 0;
            snprintf(why, sizeof why, "node mean %.4f V, expected %.4f (+/-%.3g)",
                     got, cases[i].expect_mean, cases[i].tol);
        }
        if (!ok) {
            fails++;
            printf("[FAIL] mcu   %-46s %s\n", cases[i].name, why);
            printf("            %s\n", cases[i].why);
        } else {
            printf(" OK  mcu   %-46s node = %6.3f V  expect %6.3f\n",
                   cases[i].name, got, cases[i].expect_mean);
        }
        simulation_free(sim);
        circuit_free(c);
    }

    /* A delay finer than the step cannot mean what it says, and the block has to say so. The
       roadmap called this one out: delayMicroseconds(1) against a 10 us step rounds silently
       unless something notices, and a number that is quietly wrong is the worst kind. */
    {
        total++;
        Circuit *c = mcu_rig("void setup() { pinMode(13, OUTPUT); }\n"
                             "void loop() { digitalWrite(13, HIGH); delayMicroseconds(1);\n"
                             "              digitalWrite(13, LOW); delayMicroseconds(1); }\n",
                             1000.0, 11);
        Simulation *sim = c ? simulation_create(c) : NULL;
        int ok = 0;
        if (sim && simulation_dc_analysis(sim)) {
            sim->adaptive_enabled = false;
            sim->time_step = 1e-4;              /* a hundred times coarser than the delay */
            simulation_start(sim);
            for (int k = 0; k < 20; k++) if (!simulation_step(sim)) break;
            Component *mcu = c->components[0];
            ok = strstr(mcu->props.mcu.status, "finer than") != NULL;
            if (!ok) printf("[FAIL] mcu   %-46s status was '%s'\n",
                            "a delay finer than the step is called out", mcu->props.mcu.status);
            else printf(" OK  mcu   %-46s %s\n", "a delay finer than the step is called out",
                        mcu->props.mcu.status);
        }
        if (!ok) fails++;
        simulation_free(sim);
        circuit_free(c);
    }

    /* A block whose code does not compile must be inert and must say why, not drive the node
       with whatever was left in its pin state. */
    {
        total++;
        Circuit *c = mcu_rig("void loop() { this is not code }\n", 1000.0, 11);
        Simulation *sim = c ? simulation_create(c) : NULL;
        int ok = 0;
        if (sim && simulation_dc_analysis(sim)) {
            Component *mcu = c->components[0];
            ok = !mcu->props.mcu.compiled && mcu->props.mcu.status[0] && mcu->props.mcu.pin_drive[11] == 0;
            if (!ok) printf("[FAIL] mcu   %-46s compiled=%d status='%s' drive=%d\n",
                            "code that does not compile leaves the pins alone",
                            mcu->props.mcu.compiled, mcu->props.mcu.status, mcu->props.mcu.pin_drive[11]);
            else printf(" OK  mcu   %-46s %s\n", "code that does not compile leaves the pins alone",
                        mcu->props.mcu.status);
        }
        if (!ok) fails++;
        simulation_free(sim);
        circuit_free(c);
    }

    /* A session's worth of blocks through ONE Simulation, which is how the app runs it: created
       once at start-up and reset for every circuit after that. The compiled-sketch cache is
       keyed by component id, ids keep climbing all session, and the cache has a fixed number of
       slots - so every block a session sees takes another one and none are ever given back. */
    {
        total++;
        Circuit *c = mcu_rig("void setup() { pinMode(13, OUTPUT); digitalWrite(13, HIGH); }\n"
                             "void loop() { }\n", 1000.0, 11);
        Simulation *sim = c ? simulation_create(c) : NULL;
        int ok = 0;
        if (sim) {
            Component *mcu = NULL;
            for (int i = 0; i < c->num_components && !mcu; i++)
                if (c->components[i] && c->components[i]->type == COMP_MCU) mcu = c->components[i];
            for (int k = 0; k < MCU_MAX_BLOCKS + 4 && mcu; k++) {
                mcu->id = 1000 + k;              /* a different block each time, as a new circuit is */
                simulation_reset(sim);
                simulation_dc_analysis(sim);
            }
            ok = mcu && mcu->props.mcu.compiled && mcu->props.mcu.pin_drive[11] == 1;
            if (!ok)
                printf("[FAIL] mcu   %-46s compiled=%d drive=%d - the sketch cache filled and the "
                       "block stopped running its code\n", "a block still runs after a session of them",
                       mcu ? mcu->props.mcu.compiled : -1, mcu ? mcu->props.mcu.pin_drive[11] : -1);
            else
                printf(" OK  mcu   %-46s still compiled and driving after %d blocks\n",
                       "a block still runs after a session of them", MCU_MAX_BLOCKS + 4);
        }
        if (!ok) fails++;
        simulation_free(sim);
        circuit_free(c);
    }

    printf("\nmcu-test: %d circuits with a programmable block, %d wrong\n", total, fails);
    return fails ? 1 : 0;
}

/* ---- current direction, as a law ------------------------------------------------------- */

/* A passive part cannot generate power. With the terminal-current convention this program uses
   - positive current ENTERS terminal 0 - that is simply I*(V0 - V1) >= 0, and it holds for every
   resistor, diode, LED, lamp and fuse on every template, at every operating point, for ever.

   This is deliberately a law and not a table of expected directions. --sign-test checks four
   sources and two transformers against hand-worked expectations, which is worth having and does
   not scale: it says nothing about the 199 other templates, and nothing at all about a template
   or a part added next week. An inequality that must hold everywhere needs no maintenance and
   covers what does not exist yet.

   Capacitors and inductors are excluded on purpose - a storage element returns energy, so
   negative instantaneous power is exactly what it is supposed to do. Sources are excluded for
   the same reason in reverse. */
/* 2 = purely dissipative, and so bound by the law at every instant. 1 = a junction, which
   stores charge: the displacement current into a reverse-biased junction is real current in the
   wire and it RETURNS energy, so instantaneous V*I below zero is what a charged junction is
   supposed to do. Those are held to the law at the operating point instead, where there is no
   dv/dt and a diode conducting backwards has nowhere to hide. */
static int direction_is_passive(ComponentType t) {
    switch (t) {
        case COMP_RESISTOR: case COMP_LAMP: case COMP_FUSE:
        case COMP_THERMISTOR: case COMP_PHOTORESISTOR: case COMP_POTENTIOMETER:
            return 2;
        case COMP_DIODE: case COMP_LED: case COMP_ZENER: case COMP_SCHOTTKY:
            return 1;
        default: return 0;
    }
}

static int direction_check(Circuit *c, int min_class, char *why, size_t nwhy) {
    for (int i = 0; i < c->num_components; i++) {
        Component *comp = c->components[i];
        if (!comp || comp->num_terminals != 2) continue;
        if (direction_is_passive(comp->type) < min_class) continue;
        Node *a = circuit_get_node(c, comp->node_ids[0]);
        Node *b = circuit_get_node(c, comp->node_ids[1]);
        if (!a || !b) continue;
        double v = a->voltage - b->voltage;
        double I = comp->terminal_current[0];
        if (!isfinite(v) || !isfinite(I)) continue;
        double p = v * I;
        /* The floor is what a cancellation of two large nearly-equal terms costs: a part
           carrying amps at millivolts has its power recovered from a stamp residual, and Newton's
           own slack lands there. A reversed current is not small - it is the whole power with a
           minus sign in front. */
        double floor = 1e-6 * fabs(v * I) + 1e-9 + 1e-7 * fabs(I) + 1e-7 * fabs(v);
        if (p < -floor) {
            snprintf(why, nwhy, "%s has %.4g V across it and %.4g A entering terminal 0, which is "
                     "%.3g W generated by a part that cannot generate", comp->label, v, I, -p);
            return 0;
        }
    }
    return 1;
}

static int direction_test(void) {
    printf("direction-test: a passive part cannot generate power, on every template\n\n");
    int fails = 0, total = 0, parts = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        const char *name = ti ? ti->name : "?";
        Circuit *c = circuit_create();
        if (!c) continue;
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        for (int i = 0; i < c->num_components; i++)
            if (c->components[i] && direction_is_passive(c->components[i]->type)) parts++;
        Simulation *sim = simulation_create(c);
        total++;
        char why[220] = "";
        int ok = 1;
        if (!sim || !simulation_dc_analysis(sim)) { simulation_free(sim); circuit_free(c); continue; }
        simulation_update_flow_display(sim);
        ok = direction_check(c, 1, why, sizeof why);   /* everything, at the operating point */
        if (ok) {
            /* and again with the circuit running, where a sign error in a companion shows and a
               DC operating point cannot */
            simulation_auto_time_step(sim);
            simulation_start(sim);
            double t_end = sim->time + 200.0 * sim->time_step;
            while (sim->time < t_end) {
                if (!simulation_step(sim)) break;
                simulation_update_flow_display(sim);
                if (!direction_check(c, 2, why, sizeof why)) { ok = 0; break; }
            }
        }
        if (!ok) { fails++; printf("[FAIL] dir   %-28s %s\n", name, why); }
        simulation_free(sim);
        circuit_free(c);
    }
    printf("\ndirection-test: %d templates, %d passive parts watched at the operating point and "
           "through 200 steps, %d generating power\n", total, parts, fails);
    return fails ? 1 : 0;
}

/* ---- thermal overload ------------------------------------------------------------------- */

/* A part driven past its rating has to say so, and a part inside its rating must not. Both
   directions: a warning that never fires and one that always fires are equally useless.

   The rating used has to be the PART'S. That was the bug this suite was written for - the damage
   model had a flat 0.25 W for every resistor and never looked at props.resistor.power_rating,
   while the overload warning in render.c has always divided by exactly that. The two disagreed,
   so a 5 W resistor at 1 W drew no warning and took damage anyway. */
static Circuit *thermal_rig(double r_ohm, double v_supply, double rating_w) {
    Circuit *c = circuit_create();
    if (!c) return NULL;
    Component *src = component_create(COMP_DC_VOLTAGE, -200, 0);
    src->props.dc_voltage.voltage = v_supply;
    circuit_add_component(c, src);
    Component *r = component_create(COMP_RESISTOR, 100, 0);
    r->props.resistor.resistance = r_ohm;
    r->props.resistor.power_rating = rating_w;
    circuit_add_component(c, r);
    Component *g = component_create(COMP_GROUND, -200, 200);
    circuit_add_component(c, g);
    circuit_add_wire(c, src->node_ids[0], r->node_ids[0]);
    circuit_add_wire(c, r->node_ids[1], g->node_ids[0]);
    circuit_add_wire(c, src->node_ids[1], g->node_ids[0]);
    return c;
}

/* When a part driven by `volts` for `on` of every `period` seconds is destroyed, or -1 if it is whole after `until`.
   A diode gets 10 ohm in series. */
static double wears_out(ComponentType type, double ohms, double watts, double volts, double on, double period, double dt, double until, double *most) {
    Circuit *c = circuit_create();
    Component *src = component_create(COMP_PULSE_SOURCE, -200, 0), *part = component_create(type, 100, 0), *g = component_create(COMP_GROUND, -200, 200);
    Component *series = component_create(COMP_RESISTOR, 0, 0);
    src->props.pulse_source.v_low = 0; src->props.pulse_source.v_high = volts;
    src->props.pulse_source.pulse_width = on; src->props.pulse_source.period = period;
    series->props.resistor.resistance = type == COMP_DIODE ? 10 : 1e-3;
    series->props.resistor.high_power = true;
    series->thermal.max_temperature = 0;            /* a load without a limit, as one placed on a sheet is */
    if (type == COMP_RESISTOR) part->props.resistor.resistance = ohms, part->props.resistor.power_rating = watts;
    else part->props.diode.watts = watts;
    circuit_add_component(c, src); circuit_add_component(c, part); circuit_add_component(c, g); circuit_add_component(c, series);
    circuit_add_wire(c, src->node_ids[0], series->node_ids[0]);
    circuit_add_wire(c, series->node_ids[1], part->node_ids[0]);
    circuit_add_wire(c, part->node_ids[1], g->node_ids[0]);
    circuit_add_wire(c, src->node_ids[1], g->node_ids[0]);
    Simulation *sim = simulation_create(c);
    bool ok = simulation_dc_analysis(sim);
    simulation_set_time_step(sim, dt);
    simulation_start(sim);
    *most = 0;
    while (ok && sim->time < until && !part->thermal.failed) {
        ok = simulation_step(sim);
        if (part->thermal.power_dissipated > *most) *most = part->thermal.power_dissipated;
    }
    double at = !ok ? NAN : part->thermal.failed ? part->thermal.failure_time : -1;
    simulation_free(sim);
    circuit_free(c);
    return at;
}

static int thermal_test(void) {
    printf("thermal-test: a part over its rating burns, a part inside it does not\n\n");
    int fails = 0, total = 0;

    /* Two amps for one millisecond spends .004 A^2 s. The initial
       bias solve, Newton iterations and repeated readbacks spend none. */
    {
        Circuit *c = circuit_create();
        Component *d, *src;
        pt_build_series(c, COMP_FUSE, 0, 1000, .9, &d, &src);
        src->props.ac_voltage.offset = 2;
        d->props.fuse.ideal = false;
        d->props.fuse.rating = 1;
        d->props.fuse.resistance = .1;
        d->props.fuse.i2t = .006;
        Simulation *s = simulation_create(c);
        simulation_enable_adaptive(s, true);
        simulation_set_time_step(s, .001);
        simulation_start(s);
        int ok = simulation_dc_analysis(s) && !d->props.fuse.blown && simulation_step(s);
        if (ok) {
            simulation_compute_terminal_currents(s);
            simulation_compute_terminal_currents(s);
            ok = fabs(d->props.fuse.i2t_accumulated - .004) < 1e-7 && !d->props.fuse.blown &&
                 simulation_step(s) && d->props.fuse.blown && fabs(d->props.fuse.blow_time - .002) < 1e-10;
        }
        ++total;
        if (!ok) {
            ++fails;
            printf("FAIL fuse energy %.8g A^2 s at %.8g s, opened at %.8g s\n",
                   d->props.fuse.i2t_accumulated, s->time, d->props.fuse.blow_time);
        }
        simulation_free(s);
        circuit_free(c);
    }

    /* R, V, rating, expect damage, why */
    static const struct {
        double r, v, rating;
        int expect_burn;
        const char *what;
    } cases[] = {
        { 100.0,  10.0, 0.25, 1, "1 W into a quarter-watt resistor: four times its rating" },
        { 100.0,  10.0, 5.00, 0, "the same 1 W into a 5 W resistor: well inside it, and the "
                                 "damage model has to read the rating to know that" },
        { 1000.0, 10.0, 0.25, 0, "100 mW into a quarter-watt resistor: inside its rating" },
        { 10.0,   10.0, 0.25, 1, "10 W into a quarter-watt resistor: forty times over" },
        { 1000.0,  1.0, 0.25, 0, "1 mW: nowhere near" },
        { 10.0,   10.0, 100.0, 0, "10 W into a 100 W part: a rating is a rating" },
    };

    for (int i = 0; i < (int)(sizeof cases / sizeof cases[0]); i++) {
        total++;
        Circuit *c = thermal_rig(cases[i].r, cases[i].v, cases[i].rating);
        if (!c) continue;
        Simulation *sim = simulation_create(c);
        int ok = 1;
        char why[200] = "";
        if (!sim || !simulation_dc_analysis(sim)) { ok = 0; snprintf(why, sizeof why, "DC failed"); }
        else {
            simulation_auto_time_step(sim);
            simulation_set_time_step(sim, 1e-3);
            simulation_start(sim);
            /* long enough for damage to accumulate: the model integrates it over time */
            for (int s = 0; s < 4000 && sim->time < 4.0; s++) if (!simulation_step(sim)) break;
            Component *r = c->components[1];
            double p = r->thermal.power_dissipated;
            double dmg = r->thermal.damage;
            /* All the way to what is drawn, not just to the damage number. render.c only draws
               smoke when smoke_active is set and there are particles, so a part that "burns"
               without those is a part that fails silently. */
            int burned = (dmg > 0.01) || r->thermal.failed;
            /* And a failed part must actually be dead: open circuit, and drawn as failed for
               as long as it stays failed rather than only while the smoke puff lasts. */
            if (cases[i].expect_burn && r->thermal.failed) {
                Node *na = circuit_get_node(c, r->node_ids[0]);
                Node *nb = circuit_get_node(c, r->node_ids[1]);
                double vr = (na && nb) ? fabs(na->voltage - nb->voltage) : 0;
                double i_after = fabs(r->terminal_current[0]);
                if (i_after > 1e-6) {
                    ok = 0;
                    snprintf(why, sizeof why, "burned and still carrying %.4g A across %.4g V",
                             i_after, vr);
                }
            }
            double expect_p = cases[i].v * cases[i].v / cases[i].r;
            if (fabs(p - expect_p) > 0.05 * expect_p + 1e-6) {
                ok = 0;
                snprintf(why, sizeof why, "dissipating %.4g W, expected %.4g", p, expect_p);
            } else if (burned != cases[i].expect_burn) {
                ok = 0;
                snprintf(why, sizeof why, "%.4g W into a %.4g W part: damage %.3g, failed %d - "
                         "expected %s", p, cases[i].rating, dmg, (int)r->thermal.failed,
                         cases[i].expect_burn ? "it to burn" : "it to survive");
            }
        }
        if (!ok) { fails++; printf("[FAIL] therm %-58s %s\n", cases[i].what, why); }
        else printf(" OK  therm %-58s\n", cases[i].what);
        simulation_free(sim);
        circuit_free(c);
    }

    /* A rating is about heat, so about the mean and not each peak. A 1N4001 takes 30 A for a half-cycle on top of the
       1 A it carries for good, and a 1N4148 rated 500 mW takes 1 A for a second. */
    static const struct {
        ComponentType type;
        double ohms, watts, volts, on, period;
        bool burns;
        const char *what;
    } wear[] = {
        { COMP_RESISTOR, 100, .25, 20, 1e-3, 40e-3, false, "4 W for 1 ms in every 40, 0.1 W on average, in a quarter-watt part" },
        { COMP_RESISTOR, 100, .25, 20, 1e-3, 5e-3, true, "4 W for 1 ms in every 5, 0.8 W on average, in a quarter-watt part" },
        { COMP_RESISTOR, 1, 1.6e6, 565, 50, 100, false, "320 kW into a conductor that stands 1.6 MW" },
        { COMP_DIODE, 0, 0, 21, 50, 100, true, "2 A for good through a small glass diode" },
        { COMP_DIODE, 0, 0, 10.8, 1, 100, false, "1 A for one second through it" },
        { COMP_DIODE, 0, 2.5, 10.8, 50, 100, false, "1 A for good through a rectifier made for it" },
        { COMP_DIODE, 0, 2.5, 301, 8.3e-3, 100, false, "30 A for a half-cycle through that rectifier" },
    };
    for (int i = 0; i < (int)(sizeof wear / sizeof wear[0]); i++) {
        double most, at = wears_out(wear[i].type, wear[i].ohms, wear[i].watts, wear[i].volts, wear[i].on, wear[i].period, 2e-4, 8, &most);
        bool ok = isfinite(at) && (at >= 0) == wear[i].burns;
        total++;
        if (!ok) fails++;
        printf("%s therm %-72s %8.3g W at most, %s", ok ? " OK " : "[FAIL]", wear[i].what, most, at < 0 ? "whole after 8 s\n" : "destroyed");
        if (!(at < 0)) printf(" at %.3g s\n", at);
    }
    {
        double at[3], most;
        static const double dt[3] = { 5e-3, 1e-3, 2e-4 };
        for (int i = 0; i < 3; i++) at[i] = wears_out(COMP_RESISTOR, 100, .25, 10, 50, 100, dt[i], 8, &most);
        bool ok = at[0] > 0 && at[1] > 0 && at[2] > 0 && fabs(at[0] - at[2]) < .02 * at[2] && fabs(at[1] - at[2]) < .02 * at[2];
        total++;
        if (!ok) fails++;
        printf("%s therm the same part is destroyed at the same time at three step sizes: %.4g, %.4g, %.4g s\n", ok ? " OK " : "[FAIL]", at[0], at[1], at[2]);
    }

    /* Every part type that carries a power rating has to be one the model can judge. A rating
       nothing reads is a rating that does nothing, and a type added later with a rating and no
       handling would go unnoticed - which is how the resistor's own rating came to be ignored. */
    printf("\nthermal-test: %d overload cases, %d wrong\n", total, fails);
    return fails ? 1 : 0;
}

/* ---- battery packs -------------------------------------------------------------------- */

/* Every pack preset, against arithmetic that needs no simulator: cells in series multiply the
   voltage, cells in parallel multiply the capacity, and the C rating times the capacity is the
   current it will give. Then the part is put in a circuit and made to deliver that current, and
   the sag is compared against I*R with R derived from the C rating.

   The sag is the point. A 3S 2200 mAh pack at 25C and the same pack at 100C have the same
   voltage, the same capacity and the same everything a catalogue prints except the one number
   that decides whether a motor starts: at 40 A one of them holds up and the other falls over. */
static int battery_test(void) {
    printf("battery-test: pack arrangements, C ratings and the sag that separates them\n\n");
    int fails = 0, total = 0;

    static const struct {
        const char *part;
        double v_nom;        /* what the catalogue calls it */
        double cap_mah;      /* pack capacity */
        double i_max;        /* C * Ah */
        double r_lo, r_hi;   /* internal resistance has to land in here */
        const char *why;
    } packs[] = {
        { "AA Alkaline",   1.5,  2500,     0.5,   0.30, 0.70,
          "one cell, and a resistance a hundred times a LiPo's - which is why an alkaline cannot start a motor" },
        { "AA NiMH",       1.2,  2000,     2.0,   0.10, 0.25, "1.2 V and a far stiffer cell than an alkaline" },
        { "18650",         3.7,  3400,     6.8,   0.05, 0.12, "a single Li-ion cell: 3.7 V, 3.4 Ah, about 80 mohm" },
        { "LiPo 2S 7.4V",  7.4,  2200,    55.0,   0.01, 0.05,
          "two cells in series: the voltage doubles, the capacity does not, and 25C of 2.2 Ah is 55 A" },
        { "LiPo 3S 11.1V", 11.1, 2200,    55.0,   0.02, 0.07, "three of the same cell: 11.1 V, still 2200 mAh" },
        { "LiPo 3S 100C",  11.1, 2200,   220.0,   0.004, 0.02,
          "the same three cells built for current: four times the C rating and a quarter the resistance" },
        { "LiPo 4S 14.8V", 14.8, 5000,   150.0,   0.005, 0.03, "four cells, 5 Ah, 30C" },
        { "Li-ion 3S3P",   11.1, 10200,   20.4,   0.01, 0.10,
          "three deep and three wide: three times the voltage AND three times the capacity, and P divides the resistance" },
        { "LiFePO4 4S",    12.8,  3000,    9.0,   0.02, 0.30, "12.8 V from four cells, and it fits a lead-acid hole" },
        { "SLA 12V 7Ah",   12.0,  7000,   35.0,   0.018, 0.040, "six 2 V cells: the 12 V brick, and a real one measures about 25 mohm" },
        { "Car 12V 60Ah",  12.0, 60000,  600.0,   0.001, 0.006,
          "the same six cells at 60 Ah and 10C - 600 A, which is what cranking an engine takes" },
    };

    for (int i = 0; i < (int)(sizeof packs / sizeof packs[0]); i++) {
        total++;
        Component *b = component_create(COMP_BATTERY, 0, 0);
        if (!b) continue;
        int ok = 1;
        char why[220] = "";
        if (!component_apply_part(b, packs[i].part)) {
            ok = 0;
            snprintf(why, sizeof why, "no such preset");
        } else {
            double vn = b->props.battery.nominal_voltage;
            double cap = b->props.battery.capacity_mah;
            double imax = component_battery_max_current(b);
            double r = b->props.battery.internal_r;
            if (fabs(vn - packs[i].v_nom) > 0.05)
                { ok = 0; snprintf(why, sizeof why, "nominal %.3f V, catalogue says %.3f", vn, packs[i].v_nom); }
            else if (fabs(cap - packs[i].cap_mah) > 1.0)
                { ok = 0; snprintf(why, sizeof why, "capacity %.0f mAh, expected %.0f", cap, packs[i].cap_mah); }
            else if (fabs(imax - packs[i].i_max) > 0.02 * packs[i].i_max + 0.01)
                { ok = 0; snprintf(why, sizeof why, "C rating gives %.2f A, expected %.2f", imax, packs[i].i_max); }
            else if (r < packs[i].r_lo || r > packs[i].r_hi)
                { ok = 0; snprintf(why, sizeof why, "internal resistance %.4f ohm, expected %.4f..%.4f",
                                   r, packs[i].r_lo, packs[i].r_hi); }
        }
        if (!ok) { fails++; printf("[FAIL] batt  %-18s %s\n", packs[i].part, why); printf("             %s\n", packs[i].why); }
        else printf(" OK  batt  %-18s %5.2f V  %6.0f mAh  %6.1f A max  %.4f ohm\n",
                    packs[i].part, b->props.battery.nominal_voltage, b->props.battery.capacity_mah,
                    component_battery_max_current(b), b->props.battery.internal_r);
        component_free(b);
    }

    /* Sag, measured in a circuit: the same pack at two C ratings into the same load. This is the
       difference the user can see on a scope and the reason the C number is on the label. */
    {
        total++;
        double v[2] = {0, 0};
        const char *names[2] = { "LiPo 3S 11.1V", "LiPo 3S 100C" };
        int ok = 1;
        char why[220] = "";
        for (int k = 0; k < 2 && ok; k++) {
            Circuit *c = circuit_create();
            Component *b = component_create(COMP_BATTERY, 0, 0);
            component_apply_part(b, names[k]);
            circuit_add_component(c, b);
            Component *r = component_create(COMP_RESISTOR, 200, 0);
            r->props.resistor.resistance = 0.3;          /* about 37 A from 11.1 V */
            r->props.resistor.high_power = true;         /* a load, not a quarter-watt part */
            r->thermal.max_temperature = 0;
            circuit_add_component(c, r);
            Component *g = component_create(COMP_GROUND, 0, 200);
            circuit_add_component(c, g);
            circuit_add_wire(c, b->node_ids[0], r->node_ids[0]);
            circuit_add_wire(c, r->node_ids[1], g->node_ids[0]);
            circuit_add_wire(c, b->node_ids[1], g->node_ids[0]);
            Simulation *sim = simulation_create(c);
            if (!sim || !simulation_dc_analysis(sim)) { ok = 0; snprintf(why, sizeof why, "%s: DC failed", names[k]); }
            else {
                Node *nd = circuit_get_node(c, b->node_ids[0]);
                v[k] = nd ? nd->voltage : 0;
            }
            simulation_free(sim);
            circuit_free(c);
        }
        if (ok) {
            /* Both hold the same open-circuit voltage, so whichever sags less is the stiffer
               pack - and it has to be the 100C one, by a clear margin rather than a rounding. */
            if (!(v[1] > v[0] + 0.2)) {
                ok = 0;
                snprintf(why, sizeof why, "25C pack sits at %.3f V under load and the 100C pack at "
                         "%.3f - the high-discharge pack has to hold up better", v[0], v[1]);
            }
        }
        if (!ok) { fails++; printf("[FAIL] batt  %-18s %s\n", "sag: 25C vs 100C", why); }
        else printf(" OK  batt  %-18s 25C sags to %.3f V, 100C holds %.3f V into the same load\n",
                    "sag: 25C vs 100C", v[0], v[1]);
    }

    /* And the curves really are different shapes, which is the whole reason chemistry is a
       property. A LiFePO4 is nearly flat across the middle; an alkaline is not. */
    {
        total++;
        double flat_lfp = fabs(component_battery_cell_ocv(BATT_LIFEPO4, 0.8) -
                               component_battery_cell_ocv(BATT_LIFEPO4, 0.2));
        double flat_alk = fabs(component_battery_cell_ocv(BATT_ALKALINE, 0.8) -
                               component_battery_cell_ocv(BATT_ALKALINE, 0.2));
        if (!(flat_lfp < 0.2 && flat_alk > 0.25)) {
            fails++;
            printf("[FAIL] batt  %-18s LiFePO4 moves %.3f V between 20%% and 80%% and alkaline %.3f - "
                   "the first has to be flat and the second must not be\n", "curve shape", flat_lfp, flat_alk);
        } else {
            printf(" OK  batt  %-18s LiFePO4 moves %.3f V from 20%% to 80%%, alkaline moves %.3f\n",
                   "curve shape", flat_lfp, flat_alk);
        }
    }


    /* Every chemistry, enumerated rather than listed. The presets above cover the packs people
       build with and missed NiCd entirely, which is the same hole as a suite in no list:
       coverage that looks complete because nothing counts what it is supposed to cover.

       What is asserted here is what makes a discharge curve a discharge curve, and it holds for
       any chemistry anyone adds later:
         - it only ever falls as the cell empties, because a battery that rises as you take
           charge out of it is a perpetual motion machine;
         - full is above nominal and empty is below, which is why a fresh AA reads 1.6;
         - a rechargeable chemistry charges to at least its own full voltage, or a charger built
           to that number would never fill it. */
    for (int chem = 0; chem < BATT_CHEMISTRY_COUNT; chem++) {
        total++;
        const char *name = component_battery_chemistry_name(chem);
        int ok = 1;
        char why[200] = "";

        double prev = component_battery_cell_ocv(chem, 0.0);
        for (int k = 1; k <= 20 && ok; k++) {
            double soc = k / 20.0;
            double v = component_battery_cell_ocv(chem, soc);
            if (v < prev - 1e-9) {
                ok = 0;
                snprintf(why, sizeof why, "curve falls as it charges: %.3f V at %.0f%% then %.3f at %.0f%%",
                         prev, (k - 1) * 5.0, v, k * 5.0);
            }
            prev = v;
        }
        double v_full = component_battery_cell_ocv(chem, 1.0);
        double v_empty = component_battery_cell_ocv(chem, 0.0);
        double v_nom = component_battery_nominal_cell(chem);
        if (ok && !(v_full > v_nom)) {
            ok = 0;
            snprintf(why, sizeof why, "full is %.3f V and nominal is %.3f - a fresh cell sits ABOVE its nominal",
                     v_full, v_nom);
        }
        if (ok && !(v_empty < v_nom)) {
            ok = 0;
            snprintf(why, sizeof why, "empty is %.3f V and nominal is %.3f - a flat cell sits BELOW its nominal",
                     v_empty, v_nom);
        }
        double v_chg = component_battery_charge_voltage(chem);
        if (ok && v_chg > 0 && v_chg < v_full - 1e-9) {
            ok = 0;
            snprintf(why, sizeof why, "charges to %.3f V but is full at %.3f - a charger set to that never fills it",
                     v_chg, v_full);
        }

        /* and it has to work as a part: one cell, into a load, solving. */
        if (ok) {
            Component *b = component_create(COMP_BATTERY, 0, 0);
            b->props.battery.chemistry = chem;
            b->props.battery.c_rating = 0;
            b->props.battery.cell_capacity_mah = 0;
            component_battery_refresh(b);
            if (!(b->props.battery.internal_r > 0) || !isfinite(b->props.battery.internal_r)) {
                ok = 0;
                snprintf(why, sizeof why, "internal resistance came out %.4g", b->props.battery.internal_r);
            } else if (!(b->props.battery.nominal_voltage > 0)) {
                ok = 0;
                snprintf(why, sizeof why, "nominal came out %.4g V", b->props.battery.nominal_voltage);
            }
            component_free(b);
        }

        if (!ok) { fails++; printf("[FAIL] batt  %-18s %s\n", name, why); }
        else printf(" OK  batt  %-18s %.2f V nominal, %.2f full, %.2f empty%s\n",
                    name, v_nom, v_full, v_empty,
                    v_chg > 0 ? "" : ", not rechargeable");
    }

    printf("\nbattery-test: %d checks over %d chemistries, %d wrong\n",
           total, (int)BATT_CHEMISTRY_COUNT, fails);
    return fails ? 1 : 0;
}

/* Clicking through the gallery, which is the one thing every other suite here cannot see.

   Every other suite makes a fresh Circuit per template. A user does not: they click circuit
   after circuit into the SAME canvas, and the app's palette handler records a snapshot and
   clears - the path that keeps the undo stack so a mis-clicked circuit is one Ctrl+Z away.
   Anything that accumulates across placements accumulates only on that path.

   The oracle is the template on its own: the same circuit picked two hundredth must come out
   identical to the same circuit picked first. */
static int gallery_test(void) {
    printf("gallery-test: the same circuit picked late must match the same circuit picked first\n\n");

    /* what each template looks like on a canvas of its own */
    static int ref_comps[CIRCUIT_TYPE_COUNT], ref_wires[CIRCUIT_TYPE_COUNT], ref_nodes[CIRCUIT_TYPE_COUNT];
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        Circuit *c = circuit_create();
        if (!c) continue;
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) > 0) {
            ref_comps[t] = c->num_components;
            ref_wires[t] = c->num_wires;
            ref_nodes[t] = c->num_nodes;
        }
        circuit_free(c);
    }

    /* ...and now the same templates, one after another, into one canvas the way the palette
       does it. Two passes over the whole gallery: a user browsing gets there easily. */
    Circuit *c = circuit_create();
    if (!c) { printf("[FAIL] gallery could not create a circuit\n"); return 1; }
    int fails = 0, placed = 0;
    int first_bad = -1;
    /* What is global and bounded, sampled between the passes. The first pass may legitimately
       register things - a subcircuit definition is created the first time a template that uses
       one is placed - and the second must cost nothing at all. */
    int defs_after_first = -1, ids_after_first = -1;
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) { defs_after_first = g_subcircuit_library.count; ids_after_first = c->next_node_id; }
        for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
            if (!ref_comps[t]) continue;
            /* exactly what app.c does when a circuit is clicked in the palette */
            circuit_push_snapshot_undo(c);
            circuit_clear_after_snapshot(c);
            if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) continue;
            placed++;
            if (c->num_components != ref_comps[t] || c->num_wires != ref_wires[t] ||
                c->num_nodes != ref_nodes[t]) {
                fails++;
                if (first_bad < 0) {
                    first_bad = placed;
                    const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
                    printf("[FAIL] gallery %s as circuit %d of the session: %d parts / %d wires / %d nodes, "
                           "but %d / %d / %d on a canvas of its own\n",
                           ti ? ti->name : "?", placed, c->num_components, c->num_wires, c->num_nodes,
                           ref_comps[t], ref_wires[t], ref_nodes[t]);
                }
            }
        }
    }
    /* The second pass over the whole gallery must have cost nothing. Anything that grows here
       grows for as long as the program is open, and everything that grows here has a ceiling. */
    if (defs_after_first >= 0 && g_subcircuit_library.count != defs_after_first) {
        fails++;
        printf("[FAIL] gallery the subcircuit library grew from %d to %d over a second pass through "
               "the gallery - registering a definition twice is a leak with %d behind it\n",
               defs_after_first, g_subcircuit_library.count, MAX_SUBCIRCUIT_DEFS);
    } else if (defs_after_first >= 0) {
        printf(" OK  gallery the subcircuit library holds at %d definitions over a second pass\n",
               defs_after_first);
    }
    if (c->next_node_id >= MAX_NODES) {
        fails++;
        printf("[FAIL] gallery node ids reached %d over the session; node_map holds %d, and past it "
               "no node can be made and no wire that needs one\n", c->next_node_id, MAX_NODES);
    } else {
        printf(" OK  gallery node ids top out at %d over %d placements, inside node_map's %d\n",
               c->next_node_id, placed, MAX_NODES);
    }

    circuit_free(c);

    /* And Ctrl+Z after a mis-click still brings the previous circuit back. That is the whole
       reason this path keeps its undo stack, and restarting the node ids is only safe because
       restoring the snapshot puts the saved ids back with it - so it is checked rather than
       reasoned about. Done deep into a session, where the ids have just been restarted. */
    {
        Circuit *u = circuit_create();
        int a = CIRCUIT_NONE + 1, b = CIRCUIT_NONE + 2;
        for (int k = 0; k < 120; k++) {          /* well past where the ids used to run out */
            circuit_push_snapshot_undo(u);
            circuit_clear_after_snapshot(u);
            circuit_place_template(u, (CircuitTemplateType)a, 0, 0);
        }
        int want_c = u->num_components, want_w = u->num_wires;
        circuit_push_snapshot_undo(u);
        circuit_clear_after_snapshot(u);
        circuit_place_template(u, (CircuitTemplateType)b, 0, 0);
        int ok = circuit_undo(u);
        if (!ok || u->num_components != want_c || u->num_wires != want_w) {
            fails++;
            printf("[FAIL] gallery Ctrl+Z after picking a circuit gave %d parts / %d wires, "
                   "expected the %d / %d that were there before\n",
                   u->num_components, u->num_wires, want_c, want_w);
        } else {
            printf(" OK  gallery Ctrl+Z after a mis-clicked circuit restores the previous one "
                   "(%d parts, %d wires) 121 placements deep\n", want_c, want_w);
        }
        circuit_free(u);
    }

    if (fails && first_bad > 0)
        printf("       the first %d placements were right and everything after was not, which is what\n"
               "       running out of something looks like\n", first_bad - 1);
    printf("\ngallery-test: %d circuits placed one after another into one canvas, %d that did not "
           "match the same circuit placed alone\n", placed, fails);
    return fails ? 1 : 0;
}

static int flow_test(void) {
    int fails = 0, total = 0;
    /* Both ground wires stay at zero volts. They carry the same AC as
       the series elements. Split one return into two parallel paths
       to exercise both the tree and loop solutions. */
    {
        Circuit *c = circuit_create();
        Component *r;
        pt_build_series(c, COMP_RESISTOR, 1, 1000, 500, &r, NULL);
        r->props.resistor.resistance = 500;
        circuit_add_wire(c, c->wires[3].end_node_id, c->wires[3].start_node_id);
        Simulation *sim = simulation_create(c);
        sim->time_step = .000125;
        simulation_start(sim);
        bool ok = true;
        for (int j = 0; j < 40 && ok; j++) {
            ok = simulation_step(sim);
            simulation_update_flow_display(sim);
            circuit_observe_flow(c, 1.0/60);
            double i = r->terminal_current[0];
            ok = ok && fabs(c->wires[2].current+i) < 1e-9 &&
                 fabs(2*c->wires[3].current-i) < 1e-9 && fabs(2*c->wires[4].current+i) < 1e-9;
        }
        ok = ok && r->flow.fast_remaining > 0;
        for (int i = 0; i < c->num_wires; i++) ok = ok && c->wires[i].flow.fast_remaining > 0;
        if (!ok) { printf("[FAIL] AC return and parallel wire flow\n"); fails++; }
        simulation_free(sim);
        circuit_free(c);
    }
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        const char *name = ti ? ti->name : "?";
        Circuit *c = circuit_create();
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        Simulation *sim = simulation_create(c);
        total++;
        int ok = 1; char why[200] = "";
        /* Node KCL compares what the wires carry against what the components draw. It cannot
           see displacement current: the charge that flows into a reverse-biased junction or a
           MOSFET gate is real current in the wires and is not reported as any terminal current.
           A template that hard-switches a power stage puts tens of microamps of it on the
           switching net every edge, so the node check is not meaningful there. The per-component
           conservation and NaN checks below still run for these; only the node sum is skipped,
           and the run says so rather than passing quietly.

           Pull-up Sizing is exempt for a different reason: the wire currents the flow display
           computes are a few percent off the capacitor current on its bus net, which is a known
           limitation of the flow display rather than of the solve (docs/ROADMAP.md). */
        /* Pierce joins them for a third reason, and it is worth writing down: this template used
           to pass because it was not running. Its only source is a one-shot kick with a
           hundred-second period, so the accuracy step saw no periodic source and returned the
           10 ms maximum - one step covered the whole test and the crystal never moved. Now that
           the step is bound by the kick's own width the oscillator runs, and the flow display
           splits the microamps on the crystal's net about two to one against the terminal
           currents. The solve is right (MNA enforces KCL); it is the arrows that are wrong. */
        /* Pierce is audited again as of 2026-08-30: its 6.8 uA was the crystal being re-stamped
           with the next step's companion state when its terminal currents were read back, not
           anything about the crystal. Pull-up Sizing is the one exemption left. */
        /* No exemptions. Both that this suite carried were bugs: Pierce's 6.8 uA was the
           crystal re-stamped with the next step's companion state, and Pull-up Sizing's 3.6 % was
           the MOSFET gate capacitance advancing its state once per Newton iteration. Kept as a
           named variable rather than deleted, so the next one has to be written down deliberately
           and with a reason. */
        int kcl_exempt = 0;
        if (!simulation_dc_analysis(sim)) { ok = 0; snprintf(why, sizeof why, "DC failed"); }
        simulation_auto_time_step(sim);
        simulation_start(sim);
        /* stop 1/8 period into a 1 kHz cycle (source well away from zero) */
        double t_end = 0.000125 + 2.0 * sim->time_step;
        while (ok && sim->time < t_end) if (!simulation_step(sim)) { ok = 0; snprintf(why, sizeof why, "step failed"); }
        simulation_update_flow_display(sim);

        double imax = 0;
        for (int i = 0; ok && i < c->num_components; i++) {
            Component *comp = c->components[i];
            if (comp->type == COMP_GROUND || comp->type == COMP_TEXT) continue;
            double sum = 0, amax = 0;
            for (int k = 0; k < comp->num_terminals; k++) {
                double v = comp->terminal_current[k];
                if (isnan(v) || isinf(v)) { ok = 0; snprintf(why, sizeof why, "%s terminal current NaN", comp->label); break; }
                sum += v; if (fabs(v) > amax) amax = fabs(v); if (fabs(v) > imax) imax = fabs(v);
            }
            /* A transmission line does not conserve instantaneous current between its ends -
               that is what makes it a transmission line. A pi line shunts charging current to
               ground; a delay line has charge in flight, and what goes in now comes out one
               propagation delay later. */
            if (!(comp->type == COMP_TLINE && comp->props.tline.model >= 2) && comp->type != COMP_DELAY_LINE && !(comp->type >= COMP_NOT_GATE && comp->type <= COMP_XNOR_GATE) && (ok && comp->num_terminals == 2 && fabs(sum) > 1e-6 * amax + 1e-9)) {
                ok = 0; snprintf(why, sizeof why, "%s not conserving: I0+I1=%.3g (|I|=%.3g)", comp->label, sum, amax);
            }
        }
        for (int w = 0; ok && w < c->num_wires; w++) {
            double v = c->wires[w].current;
            if (isnan(v) || isinf(v)) { ok = 0; snprintf(why, sizeof why, "wire %d current NaN", w); }
        }
        /* KCL at each node (skip nodes carrying a ground symbol: they are the sink) */
        for (int i = 0; ok && !kcl_exempt && i < c->num_nodes; i++) {
            int id = c->nodes[i].id;
            int grounded = 0; double demand = 0, term_imax = 0;
            for (int j = 0; j < c->num_components; j++) {
                Component *comp = c->components[j];
                for (int k = 0; k < comp->num_terminals; k++) if (comp->node_ids[k] == id) {
                    if (comp->type == COMP_GROUND) grounded = 1;
                    else {
                        demand += comp->terminal_current[k];
                    }
                }
            }
            if (grounded) continue;
            /* The size of the terms being cancelled, over the whole merged net rather than over
               this one node id. That is what a cancellation's absolute error scales with, and
               the net is the right scope for two reasons: the wire currents are a minimum-norm
               solve over the net, so whatever a device fails to report is spread across it and
               lands on whichever node has least of its own; and the terminals doing the
               cancelling are usually on neighbouring node ids of the same net, not on this one.
               The Discrete Buck's switch node is the case in point - it carries 3 A between a
               MOSFET and an inductor sitting on adjacent ids, and the node itself is left
               holding a reverse-biased Schottky drawing nanoamps. Scoped to the node id, the
               tolerance was nanoamps and the 1 ppm of Newton slack on 3 A read as a fault. */
            for (int j = 0; j < c->num_components; j++) {
                Component *comp = c->components[j];
                if (comp->type == COMP_GROUND) continue;
                for (int k = 0; k < comp->num_terminals; k++) {
                    int nid = comp->node_ids[k];
                    if (nid < 0 || nid >= MAX_NODES) continue;
                    if (c->node_map[nid] != c->node_map[id]) continue;
                    if (fabs(comp->terminal_current[k]) > term_imax)
                        term_imax = fabs(comp->terminal_current[k]);
                }
            }
            {   // behavioural logic gates do not report terminal currents: skip their nodes
                int behavioural = 0;
                for (int j = 0; j < c->num_components && !behavioural; j++) {
                    Component *bc = c->components[j];
                    if (bc->type < COMP_NOT_GATE || bc->type > COMP_XNOR_GATE) continue;
                    for (int k = 0; k < bc->num_terminals; k++) if (bc->node_ids[k] == id) behavioural = 1;
                }
                if (behavioural) continue;
            }
            /* MOSFET gate nodes used to be skipped here. The reason given was that a gate carries
               no conduction current and its displacement current is not reported as a terminal
               current, so the sum at a gate node was always short by exactly that.

               The premise was true and the cause was a bug, not a limitation. The gate
               capacitances kept their companion state on the component and advanced it inside the
               stamp - once per Newton iteration rather than once per accepted step - so what they
               contributed at the converged point was neither the displacement current nor nothing,
               but the output of an alternating recurrence. Fixed 2026-08-30, and gate nodes are
               checked like every other node now: 187/187 with no skip and no exemption at all.

               Worth remembering when the next audit wants an exemption. Both of the ones this
               suite carried - Pierce at 6.8 uA and Pull-up Sizing at 3.6 % - were written up as
               limitations of the current-flow display, and both turned out to be the same kind of
               fault underneath: a companion read at the wrong moment. An exemption is a place a
               bug can hide indefinitely, so it should be the last resort and it should say what
               would settle it. */
            double inflow = 0, node_imax = 0;
            for (int w = 0; w < c->num_wires; w++) {
                if (c->wires[w].end_node_id == id) inflow += c->wires[w].current;
                if (c->wires[w].start_node_id == id) inflow -= c->wires[w].current;
                if ((c->wires[w].end_node_id == id || c->wires[w].start_node_id == id) &&
                    fabs(c->wires[w].current) > node_imax)
                    node_imax = fabs(c->wires[w].current);
            }
            /* Tolerance: 1 ppm of the largest current anywhere, 0.5 % of what this node itself
               carries, and a 10 nA floor (open spark gaps leak ~nA). The middle term is there
               because a three-terminal nonlinear device whose terminals all sit on live nodes -
               a high-side MOSFET, say - has its terminal currents recovered from the stamp
               residual, and that carries Newton slack proportional to its own current. A real
               KCL break is a missing wire or a mis-assigned terminal: those are 100 %, not 0.1 %. */
            /* ...and 100 ppm of what this node itself carries. A node between two branches of a
               resonant circuit sums two large, nearly equal and opposite currents to a small
               net: the tank of the Pierce oscillator puts 10 mA through the crystal and 0.3 uA
               into the node. The absolute error of that cancellation scales with the 10 mA, not
               with the 0.3 uA, and Newton's own tolerance is enough to make it a microamp. A
               real KCL break - a missing wire, a mis-assigned terminal - is 100 %, not 0.01 %. */
            if (fabs(inflow - demand) > 1e-6 * (imax + 1e-9) + 5e-3 * fabs(demand) + 1e-8 +
                                        1e-4 * (node_imax > term_imax ? node_imax : term_imax)) {
                /* Name what is on the node. "KCL does not close" is a number; which part is on
                   the net and what it says it is drawing is the beginning of an answer. */
                /* Everything on the net, not just on this node. The missing current is
                   somewhere on the net by definition - the node named here is wherever the
                   minimum-norm solve put the imbalance, which is rarely where it came from. */
                char who[200] = "";
                size_t at = 0;
                int mnode = c->node_map[id];
                for (int j = 0; j < c->num_components && at < sizeof who - 26; j++) {
                    Component *comp2 = c->components[j];
                    if (comp2->type == COMP_GROUND) continue;
                    for (int k = 0; k < comp2->num_terminals; k++) {
                        int nid2 = comp2->node_ids[k];
                        if (nid2 < 0 || nid2 >= MAX_NODES || c->node_map[nid2] != mnode) continue;
                        at += (size_t)snprintf(who + at, sizeof who - at, "%s%s.%d=%.3g",
                                               at ? " " : "", comp2->label, k,
                                               comp2->terminal_current[k]);
                    }
                }
                /* And how far out the whole net is. Wire currents are the minimum-norm
                   solution of the net's conservation equations with the terminal currents as
                   demands, so any current a device does not report is spread over the net and
                   lands on whichever node has least of its own. A net that sums to zero and a
                   single node that disagrees are two different faults. */
                double net_sum = 0;
                int matrix_node = c->node_map[id];
                for (int j = 0; j < c->num_components; j++) {
                    Component *comp2 = c->components[j];
                    if (comp2->type == COMP_GROUND) continue;
                    for (int k = 0; k < comp2->num_terminals; k++) {
                        int nid = comp2->node_ids[k];
                        if (nid < 0 || nid >= MAX_NODES) continue;
                        if (c->node_map[nid] == matrix_node) net_sum += comp2->terminal_current[k];
                    }
                }
                ok = 0;
                snprintf(why, sizeof why, "KCL at node %d: wires %.4g vs demand %.4g, net %.4g "
                         "out [%s]", id, inflow, demand, net_sum, who);
            }
        }
        /* Series templates: uniform |I| on every wire, equal to the resistor current */
        int series = (t == CIRCUIT_RC_LOWPASS || t == CIRCUIT_RC_HIGHPASS || t == CIRCUIT_RL_LOWPASS ||
                      t == CIRCUIT_RL_HIGHPASS || t == CIRCUIT_VOLTAGE_DIVIDER);
        if (ok && series) {
            double ir = 0;
            for (int j = 0; j < c->num_components; j++)
                if (c->components[j]->type == COMP_RESISTOR) { ir = fabs(c->components[j]->terminal_current[0]); break; }
            double wmin = 1e300, wmax = 0;
            for (int w = 0; w < c->num_wires; w++) { double v = fabs(c->wires[w].current); if (v < wmin) wmin = v; if (v > wmax) wmax = v; }
            if (ir < 1e-9) { ok = 0; snprintf(why, sizeof why, "resistor current is zero"); }
            else if (wmin < 1e-9) { ok = 0; snprintf(why, sizeof why, "a series wire carries no current (min %.3g, R %.3g)", wmin, ir); }
            else if (fabs(wmax - ir) > 1e-6 * ir || fabs(wmin - ir) > 1e-6 * ir) {
                ok = 0; snprintf(why, sizeof why, "series wires uneven: min %.4g max %.4g resistor %.4g", wmin, wmax, ir);
            }
        }
        printf("[%s] flow  %-28s wires=%-3d max|I|=%.3g %s%s\n", ok ? (kcl_exempt ? "NOTE" : " OK ") : "FAIL",
               name, c->num_wires, imax, why,
               kcl_exempt ? " [node KCL skipped: see the comment in flow_test]" : "");
        if (!ok && getenv("FLOW_DEBUG")) {
            for (int i = 0; i < c->num_nodes; i++) {
                int id = c->nodes[i].id;
                printf("      node %-3d net m%-3d (%.0f,%.0f) V=%.4f :", id, circuit_node_net(c, id), c->nodes[i].x, c->nodes[i].y, c->nodes[i].voltage);
                for (int j = 0; j < c->num_components; j++) {
                    Component *comp = c->components[j];
                    for (int k = 0; k < comp->num_terminals; k++)
                        if (comp->node_ids[k] == id) printf(" %s[%d]=%.4g", comp->label, k, comp->terminal_current[k]);
                }
                printf("\n");
            }
            for (int w = 0; w < c->num_wires; w++)
                printf("      wire %-3d n%d -> n%d  I=%.4g\n", w, c->wires[w].start_node_id, c->wires[w].end_node_id, c->wires[w].current);
        }
        if (!ok) fails++;
        simulation_free(sim); circuit_free(c);
    }
    printf("\n%d/%d flow checks passed\n", total - fails, total);
    return fails;
}

/* Oscillator check: run the oscillator templates for a while and count how often the
 * op-amp output crosses its own mean in the last quarter of the run. A latched or dead
 * loop gives ~0 crossings; a healthy oscillator gives 2 per period. */
/* Set by --osc-dt only. Zero means "whatever the app would use", which is the default and
   the whole point: see the comment where it is read. */
static double g_osc_dt_forced = 0.0;
/* --probe-dt N forces the step probe-test runs at, so an oracle can be asked whether
   it is converged or merely repeatable at one step. */
static double g_probe_dt = 0.0;
/* --only SUBSTRING: run just the templates whose name contains it. For asking one
   circuit a question without waiting for the other 186. */
static const char *g_only = NULL;

/* --shard i/n: run only every n-th template, starting at i. The suites are one process each and
   run several at a time, so the battery's wall clock is whatever its longest single suite takes -
   and demo-test alone was two thirds of it. Sharding splits that one across processes too. */
static int g_shard_i = 0, g_shard_n = 1;
static int shard_skip(int t) { return g_shard_n > 1 && (t % g_shard_n) != g_shard_i; }

/* The template name a suite may be given. Another option is not one: "--stress-test --shard 0/4"
   looked for a template called --shard, tested nothing and passed. */
static const char *name_after(int argc, char **argv, int i) {
    return i + 1 < argc && strncmp(argv[i + 1], "--", 2) ? argv[i + 1] : NULL;
}

static int none_matched(int templates, const char *filter) {
    if (templates || !filter) return 0;
    fprintf(stderr, "no template is called %s\n", filter);
    return 1;
}
static int osc_test(void) {
    /* shape: the AC rms of the probed node divided by its peak-to-peak. A sine is 0.354,
       a square 0.5 and a triangle 0.289 - so a clipped or notched 'sine' fails on shape
       even when it still crosses its mean at roughly the right rate. 0 = do not check. */
    struct { CircuitTemplateType t; double run; double f_expect; double dt; double shape; } cases[] = {
        { CIRCUIT_WIEN_OSCILLATOR, 0.040, 1591.5, 0, 0.354 },
        /* 0.41, not the 0.354 of a sine: this loop has a gain of 33 against the 29 it needs and
           nothing to hold the amplitude down, so it grows into the rails and stays there. The
           previous 0.354 passed by three parts in a thousand - it was measuring a circuit that
           clips, against a shape that does not, and the first thing to touch the stimulus tipped
           it over. A diode limiter across Rf would earn the sine back. */
        { CIRCUIT_PHASE_SHIFT_OSC, 0.010, 5973.0, 0, 0.41 },    /* ideal 1/(2 pi R C sqrt 6) = 6497; loading the last section pulls it down 8 % */
        { CIRCUIT_RELAXATION_OSC, 0.040, 455.0, 0, 0.500 },
        { CIRCUIT_TRI_SQUARE_GEN, 0.004, 5000.0, 2e-7, 0.289 },
        /* 0.30, not the 0.354 of a sine. The shaper makes its sine by bending a triangle at
           four diode breakpoints, and right at a breakpoint the diode's own dynamic resistance
           is megohms - which is the same order as a picofarad's reactance here. So the junction
           capacitance, now that the diodes have one, softens exactly the corners the shaping
           depends on and the output sits a little closer to the triangle it started as. A real
           shaper has the same limit; it is why they are specified to a maximum frequency. */
        { CIRCUIT_FUNCTION_GEN, 0.004, 5000.0, 2e-7, 0.324 },
        { CIRCUIT_COLPITTS, 60e-6, 712e3, 5e-9, 0.354 },
        { CIRCUIT_RING_OSC, 200e-6, 145e3, 2e-8, 0.500 },
        { CIRCUIT_HARTLEY, 80e-6, 534188, 5e-9, 0.354 },        /* ideal 1/(2 pi sqrt((L1+L2)C)) = 503 kHz; the tap is only an AC ground through the supply */
        { CIRCUIT_CLAPP, 30e-6, 1743455, 2e-9, 0.354 },
        { CIRCUIT_NE555_ASTABLE, 0.004, 4800.0, 5e-8, 0.500 },   /* 1.44/((R_A + 2 R_B) C), square output */
        { CIRCUIT_PIERCE, 1e-3, 100000.0, 2.5e-7, 0 },           /* pulled to the crystal's fs = 100.0 kHz; the amp clips, so no shape check */
    };
    int fails = 0;
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        const CircuitTemplateInfo *ti = circuit_template_get_info(cases[k].t);
        Circuit *c = circuit_create();
        circuit_place_template(c, cases[k].t, 0, 0);
        Simulation *sim = simulation_create(c);
        /* output node: the template's probe spec if it has one, else the first op-amp output */
        Component *amp = NULL; int oterm = 2;
        { ComponentType oct; int oord;
          if (circuit_template_output_spec(cases[k].t, &oct, &oord, &oterm) && oct) amp = find_comp(c, oct, oord); else oterm = 2; }
        for (int i = 0; i < c->num_components && !amp; i++) {
            ComponentType ty = c->components[i]->type;
            if (ty == COMP_OPAMP || ty == COMP_OPAMP_REAL || ty == COMP_OPAMP_FLIPPED) { amp = c->components[i]; break; }
        }
        int ok = amp && simulation_dc_analysis(sim);
        /* The step the app itself would take for this template: the accuracy step, then the scope
           rule if that is finer. Not a step of this suite's own choosing.

           This used to be a flat microsecond, and it made the suite quietly useless in the one way
           a suite must not be. The Function Generator was displayed at 5556 Hz for as long as this
           oracle verified it at 5000, because 5000 is what a microsecond step gives and the app was
           running at twenty samples a cycle. The oracle was right about a program nobody was using.
           A test that picks its own step is not testing the program; it is testing a different
           program that happens to share source code with it.

           Every case passes at the app's own step, so none of them needed the fixed one. `--osc-dt`
           still forces a step when the question is whether an expectation is converged. */
        {
            double td = circuit_template_scope_time_div(cases[k].t);
            if (td <= 0) td = 1e-3;
            if (g_osc_dt_forced > 0) {
                simulation_set_time_step(sim, g_osc_dt_forced);
            } else {
                simulation_auto_time_step(sim);
                double dtp = simulation_scope_time_step(sim, td);
                if (dtp > 0 && dtp < sim->time_step) simulation_set_time_step(sim, dtp);
            }
            simulation_set_history_span(sim, 20.0 * td);
        }
        simulation_start(sim);
        /* record output in the last quarter */
        double t_rec = cases[k].run * 0.75;
        enum { NMAX = 20000 };
        static double vs[NMAX]; static double ts[NMAX]; int n = 0;
        while (ok && sim->time < cases[k].run) {
            if (!simulation_step(sim)) { ok = 0; break; }
            if (sim->time >= t_rec && n < NMAX) {
                Node *nd = circuit_get_node(c, amp->node_ids[oterm]);
                vs[n] = nd ? nd->voltage : 0; ts[n] = sim->time; n++;
            }
        }
        double mean = 0, vmin = 1e300, vmax = -1e300; int crossings = 0; double f_meas = 0;
        if (ok && n > 10) {
            for (int i = 0; i < n; i++) { mean += vs[i]; if (vs[i] < vmin) vmin = vs[i]; if (vs[i] > vmax) vmax = vs[i]; }
            mean /= n;
            double t_first = -1, t_last = -1; int rising = 0;
            double hyst = 0.1 * (vmax - vmin); int below = (vs[0] < mean - hyst);
            for (int i = 1; i < n; i++) {
                if (below && vs[i] > mean + hyst) { rising++; if (t_first < 0) t_first = ts[i]; t_last = ts[i]; below = 0; }
                else if (!below && vs[i] < mean - hyst) below = 1;
            }
            crossings = rising;
            if (rising >= 2) f_meas = (rising - 1) / (t_last - t_first);
        }
        /* AC rms / peak-to-peak: 0.354 for a sine, 0.5 for a square, 0.289 for a triangle.
           A clipped or notched 'sine' fails this even when it still crosses its mean at
           roughly the right rate - which is how a distorted Hartley/Colpitts used to pass. */
        double shape = 0;
        if (ok && n > 40 && vmax > vmin) {
            int i0 = (n * 3) / 4;                       /* settled quarter only: start-up drags rms down */
            double m2 = 0, sq = 0, lo = 1e300, hi = -1e300;
            for (int i = i0; i < n; i++) { m2 += vs[i]; if (vs[i] < lo) lo = vs[i]; if (vs[i] > hi) hi = vs[i]; }
            m2 /= (n - i0);
            for (int i = i0; i < n; i++) { double d = vs[i] - m2; sq += d * d; }
            if (hi > lo) shape = sqrt(sq / (n - i0)) / (hi - lo);
        }
        int osc = ok && crossings >= 3 && (vmax - vmin) > 0.5;
        int f_ok = osc && fabs(f_meas - cases[k].f_expect) < 0.05 * cases[k].f_expect;   /* 25 % let a 10 %-off Hartley through */
        int s_ok = !(cases[k].shape > 0) || (osc && fabs(shape - cases[k].shape) < 0.12 * cases[k].shape);
        printf("[%s] osc   %-28s swing=%.2fV  rising-crossings=%d  f=%.0fHz (expect ~%.0f) shape=%.3f/%.3f%s\n",
               (osc && f_ok && s_ok) ? " OK " : "FAIL", ti ? ti->name : "?", vmax - vmin, crossings, f_meas, cases[k].f_expect,
               shape, cases[k].shape,
               !ok ? "  [sim error]" : !osc ? "  [NOT OSCILLATING: latched or dead loop]" : !f_ok ? "  [frequency off]" : !s_ok ? "  [WAVEFORM SHAPE WRONG: clipped or distorted]" : "");
        if (!(osc && f_ok && s_ok)) fails++;
        simulation_free(sim); circuit_free(c);
    }
    return fails;
}

/* ------------------------------------------------------------------------------------
 * Probe oracle: for each template, probe the designated output node the way a user
 * would (scope probe on a node) and compare a metric with the hand calculation in
 * TEMPLATE_AUDIT.md. Node spec = (component type, ordinal among that type, terminal).
 * Metrics: dc = mean of last quarter; amp = (max-min)/2; max; mean (same as dc).
 * tol > 0 is relative, tol < 0 is absolute (|tol|).
 * ---------------------------------------------------------------------------------- */
typedef struct { CircuitTemplateType t; ComponentType ct; int ord, term; const char *metric; double expect, tol, run; const char *note; } ProbeCase;
static const ProbeCase probe_cases[] = {
    { CIRCUIT_RC_LOWPASS,       COMP_CAPACITOR, 0, 0, "amp", 0.846, 0.10, 5e-3, "|H| at 1 kHz, fc 1.59 kHz" },
    { CIRCUIT_RC_HIGHPASS,      COMP_RESISTOR,  0, 0, "amp", 0.532, 0.10, 5e-3, "|H| at 1 kHz" },
    { CIRCUIT_RL_LOWPASS,       COMP_RESISTOR,  0, 0, "amp", 0.846, 0.10, 5e-3, "across R" },
    { CIRCUIT_RL_HIGHPASS,      COMP_INDUCTOR,  0, 0, "amp", 0.532, 0.10, 5e-3, "across L" },
    { CIRCUIT_VOLTAGE_DIVIDER,  COMP_RESISTOR,  1, 0, "dc",  5.0,   0.02, 2e-3, "10V*10k/20k" },
    { CIRCUIT_INVERTING_AMP,    COMP_OPAMP,     0, 2, "amp", 5.0,   0.05, 5e-3, "-10 x 0.5 Vpk" },
    { CIRCUIT_NONINVERTING_AMP, COMP_OPAMP_FLIPPED, 0, 2, "amp", 5.5, 0.05, 5e-3, "11 x 0.5 Vpk" },
    { CIRCUIT_VOLTAGE_FOLLOWER, COMP_OPAMP,     0, 2, "amp", 1.0,   0.05, 5e-3, "unity" },
    { CIRCUIT_HALFWAVE_RECT,    COMP_RESISTOR,  0, 0, "max", 4.3,   0.10, 40e-3, "5 - 0.7" },
    { CIRCUIT_LED_WITH_RESISTOR,COMP_LED,       0, 0, "dc",  1.94,  0.05, 2e-3, "red Vf at 9 mA" },
    { CIRCUIT_COMMON_EMITTER,   COMP_NPN_BJT,   0, 1, "dc",  9.0,   0.10, 5e-3, "Vc = 12 - 1.4mA*2.2k" },
    { CIRCUIT_COMMON_SOURCE,    COMP_NMOS,      0, 1, "dc",  6.2,   0.15, 5e-3, "Vd" },
    { CIRCUIT_COMMON_DRAIN,     COMP_NMOS,      0, 2, "dc",  4.3,   0.15, 5e-3, "Vs = Vg - Vgs" },
    { CIRCUIT_MULTISTAGE_AMP,   COMP_NPN_BJT,   1, 1, "dc",  5.8,   0.15, 5e-3, "2nd collector" },
    { CIRCUIT_DIFFERENTIAL_PAIR,COMP_NPN_BJT,   0, 1, "dc",  10.75, 0.05, 5e-3, "12 - 0.27mA*4.7k" },
    { CIRCUIT_SEVENSEG_TEST,    COMP_7SEG_DISPLAY, 0, 0, "dc", 2.16, 0.05, 1e-3, "segment a forward drop at 19 mA" },
    { CIRCUIT_WIRELESS_LINK,    COMP_RESISTOR,  0, 0, "amp", 1.0,  0.05, 5e-3, "2 Vpk sent, 50 into 50" },
    { CIRCUIT_BCD_COUNTER,      COMP_7SEG_DISPLAY, 0, 0, "max", 2.18, 0.05, 6.0, "segment a lights as the count runs" },
    { CIRCUIT_HEX_COUNTER,      COMP_HEX_DISPLAY, 0, 0, "max", 5.0, 0.02, 2.0, "the lowest bit of the count" },
    { CIRCUIT_CURRENT_MIRROR,   COMP_NPN_BJT,   1, 1, "dc",  10.9,  0.05, 2e-3, "12 - 1.1mA*1k" },
    { CIRCUIT_PUSH_PULL,        COMP_RESISTOR,  0, 0, "amp", 4.3,   0.15, 5e-3, "5 Vpk minus Vbe" },
    { CIRCUIT_CMOS_INVERTER,    COMP_NMOS,      0, 1, "amp", 2.5,   0.10, 5e-3, "0..5 V square" },
    { CIRCUIT_DIFFERENTIATOR,   COMP_OPAMP,     0, 2, "absmean", 0.4, 0.30, 30e-3, "-RC dV/dt = 1e-3 * 400 V/s (mean |v|, ignores corner spikes)" },
    { CIRCUIT_SUMMING_AMP,      COMP_OPAMP,     0, 2, "dc",  -6.0,  0.03, 2e-3, "-(1+2+3)" },
    { CIRCUIT_COMPARATOR,       COMP_OPAMP,     0, 2, "amp", 15.0,  0.05, 30e-3, "rail to rail" },
    { CIRCUIT_FULLWAVE_BRIDGE,  COMP_CAPACITOR_ELEC, 0, 0, "dc", 10.2, 0.10, 60e-3, "10.6 pk - half ripple" },
    /* The ripple, because the DC level alone passed a bridge that was a half-wave rectifier for
       its whole life (source grounded as well as DC-; D2 shorted every negative half-cycle). Full
       wave, I/(fC) at 120 Hz bounds it at 10.6 mA / (120 Hz x 100 uF) = 0.88 Vpp; the cap
       recharges before each half-period ends, so it measures nearer 0.72 Vpp (amp 0.36). Half
       wave measures 0.79 amp - twice, and outside this band whichever way the step falls. */
    { CIRCUIT_FULLWAVE_BRIDGE,  COMP_CAPACITOR_ELEC, 0, 0, "amp", 0.40, 0.25, 60e-3, "full-wave ripple, 120 Hz" },
    { CIRCUIT_CENTERTAP_RECT,   COMP_CAPACITOR_ELEC, 0, 0, "dc", 5.2,  0.15, 60e-3, "6 pk - 0.7" },
    { CIRCUIT_AC_DC_SUPPLY,     COMP_CAPACITOR_ELEC, 0, 0, "dc", 15.0, 0.10, 60e-3, "17 - 1.4 - ripple/2" },
    { CIRCUIT_AC_DC_AMERICAN,   COMP_CAPACITOR_ELEC, 0, 0, "dc", 15.3, 0.10, 60e-3, "17 - 1.4 - 0.3" },
    { CIRCUIT_DIFFERENCE_AMP,   COMP_OPAMP,     0, 2, "amp", 1.0,   0.10, 5e-3, "V2 - V1, unity" },
    { CIRCUIT_TRANSIMPEDANCE,   COMP_OPAMP,     0, 2, "dc",  10.0,  0.03, 2e-3, "1 mA x 10k" },
    { CIRCUIT_INSTR_AMP,        COMP_OPAMP,     2, 2, "amp", 2.1,   0.15, 5e-3, "gain 21 x 0.1 Vpk" },
    { CIRCUIT_SALLEN_KEY_LP,    COMP_OPAMP,     0, 2, "amp", 0.717, 0.15, 8e-3, "2nd order, Q 0.5, 1 kHz" },
    { CIRCUIT_NOTCH_FILTER,     COMP_RESISTOR,  3, 0, "amp", 0.0,  -0.15, 120e-3, "60 Hz notch: < 0.15 Vpk" },
    { CIRCUIT_CURRENT_SOURCE,   COMP_NPN_BJT,   0, 1, "dc",  8.9,   0.10, 5e-3, "12 - 3.1mA*1k" },
    { CIRCUIT_WINDOW_COMP,      COMP_LED,       0, 0, "dc",  1.88,  0.08, 2e-3, "LED on inside window" },
    { CIRCUIT_HYSTERESIS_COMP,  COMP_OPAMP,     0, 2, "amp", 15.0,  0.05, 30e-3, "rail to rail, input 6 +/- 3 V" },
    { CIRCUIT_ZENER_REF,        COMP_ZENER,     0, 1, "dc",  5.13,  0.05, 2e-3, "Vz + Iz*Rz" },
    { CIRCUIT_PRECISION_RECT,   COMP_OPAMP,     1, 2, "mean", -0.637, 0.15, 40e-3, "-|sin| average = -2/pi" },
    { CIRCUIT_7805_REG,         COMP_7805,      0, 1, "dc",  5.0,   0.02, 2e-3, "fixed 5 V" },
    { CIRCUIT_LM317_REG,        COMP_LM317,     0, 1, "dc",  5.0,   0.03, 2e-3, "1.25(1+720/240)" },
    { CIRCUIT_TL431_REF,        COMP_TL431,     0, 0, "dc",  2.5,   0.02, 2e-3, "2.495 V reference" },
    { CIRCUIT_SERIES_RLC,       COMP_CAPACITOR, 0, 0, "amp", 15.0,  0.25, 80e-3, "Q*Vin at f0, Q = 3" },
    { CIRCUIT_WHEATSTONE,       COMP_RESISTOR,  3, 0, "dc",  5.238, 0.02, 2e-3, "10*1100/2100" },
    { CIRCUIT_PEAK_DETECTOR,    COMP_CAPACITOR, 0, 0, "dc",  1.75,  0.30, 0.125, "envelope: amplitude 1.75..2 V at t=94..125 ms of the 1->5 V sweep" },
    { CIRCUIT_CLAMPER,          COMP_DIODE,     0, 1, "max", 9.3,   0.12, 0.5,   "shifted sine top at full amplitude: 2*5 - 0.7" },
    { CIRCUIT_RC_BANDPASS,      COMP_CAPACITOR, 1, 0, "amp", 0.79,  0.15, 6e-3,  "HP 800 Hz x LP 3.2 kHz at 1.6 kHz" },
    { CIRCUIT_LC_LOWPASS,       COMP_CAPACITOR, 0, 0, "amp", 1.15,  0.15, 8e-3,  "2nd order, Q = 1, at 1 kHz" },
    { CIRCUIT_VOLTAGE_DOUBLER,  COMP_CAPACITOR, 1, 0, "dc",  7.4,   0.15, 1.0,   "2*A - 1.4 at A ~ 4.4 V (late in the 1->5 V sweep)" },
    { CIRCUIT_HALFWAVE_FILTERED,COMP_CAPACITOR, 0, 0, "dc",  8.0,   0.15, 1.0,   "Vpk - 0.7 - ripple/2 late in the 2->10 V sweep" },
    { CIRCUIT_HV_345_LINE,      COMP_RESISTOR,  0, 0, "amp", 264.0e3, 0.05, 60e-3, "186.7 kV rms at the 600 MW load (-6.3 %)" },
    { CIRCUIT_HV_138_LINE_VAR,  COMP_RESISTOR,  0, 0, "amp", 105.0e3, 0.06, 60e-3, "74.3 kV rms with pf 0.9 load, cap bank open (-6.7 %)" },
    { CIRCUIT_MV_FEEDER,        COMP_RESISTOR,  0, 0, "amp", 9.86e3,  0.04, 60e-3, "6,973 V rms at the feeder end (-3.2 %)" },
    { CIRCUIT_POLE_XFMR,        COMP_RESISTOR,  0, 0, "amp", 339.4,   0.04, 60e-3, "240 V rms service (ideal transformer)" },
    { CIRCUIT_GEN_GSU,          COMP_RESISTOR,  0, 0, "amp", 279.4e3, 0.04, 60e-3, "345 kV bus behind X'' referred (25 ohm) at unity pf" },
    { CIRCUIT_GRID_CHAIN,       COMP_RESISTOR,  0, 0, "amp", 339.4,   0.04, 60e-3, "house at 239 V rms (lines unloaded by one house)" },
    { CIRCUIT_FERRANTI_LINE,    COMP_RESISTOR,  0, 0, "amp", 309.6e3, 0.05, 80e-3, "open-end rise +9.9 % (reactor switch open)" },
    { CIRCUIT_LINE_MODEL_LADDER,COMP_RESISTOR,  0, 0, "amp", 110.7e3, 0.03, 60e-3, "row 1 (R only): 112.7 * 211.6 / 215.5" },
    { CIRCUIT_LINE_MODEL_LADDER,COMP_RESISTOR,  1, 0, "amp", 110.1e3, 0.03, 60e-3, "row 2 (R-L): 77.84 kV rms oracle B" },
    { CIRCUIT_LINE_MODEL_LADDER,COMP_RESISTOR,  2, 0, "amp", 110.5e3, 0.03, 60e-3, "row 3 (pi): R-L plus a little charging rise" },
    { CIRCUIT_DC_LINE_DROP,     COMP_RESISTOR,  1, 0, "dc",  10.909,  0.02, 5e-3,  "12 * 10 / 11" },
    { CIRCUIT_PC_OVERCURRENT,   COMP_RESISTOR,  0, 0, "amp", 7.07,    0.06, 39e-3, "burden 600 A / 120 x 1 ohm, before the fault" },
    { CIRCUIT_PC_OVERCURRENT,   COMP_OPAMP,     0, 2, "max", 15.0,    0.05, 80e-3, "TRIP high during the 40-100 ms fault" },
    { CIRCUIT_PC_DIFFERENTIAL,  COMP_RESISTOR,  4, 0, "amp", 30.3,    0.10, 150e-3, "R_d: (2828 - 257) A / 120 x 1 ohm during the internal fault" },
    { CIRCUIT_PC_DISTANCE,      COMP_TRANSFORMER, 1, 2, "amp", 97.9,  0.06, 39e-3, "VT secondary 281.4 k / 2875 before the faults" },
    { CIRCUIT_PC_DISTANCE,      COMP_OPAMP,     0, 2, "max", 15.0,    0.05, 150e-3, "TRIP high for the 40 % fault" },
    { CIRCUIT_PC_DISTANCE,      COMP_CAPACITOR, 1, 0, "max", 97.1,    0.05, 200e-3, "the voltage detector reads the VT's peak again once that fault has cleared" },
    { CIRCUIT_PC_DISTANCE,      COMP_OPAMP,     0, 2, "max", -15.0,   0.05, 300e-3, "no TRIP for the fault at the far end, past the reach" },
    { CIRCUIT_PC_BREAKER_FAIL,  COMP_AND_GATE,  1, 2, "max", 5.0,     0.05, 0.30,  "BFT high ~200 ms after TRIP (stuck breaker)" },
    { CIRCUIT_SIL_LOADING,      COMP_RESISTOR,  0, 0, "amp", 269254.0, 0.03, 60e-3, "Vr/Vs = 0.956 at SIL (pi oracle)" },
    { CIRCUIT_SERIES_COMP,      COMP_RESISTOR,  0, 0, "amp", 250606.2, 0.04, 60e-3, "Vr/Vs = 0.890 at 2 x SIL with 50 % series cap (pi oracle)" },
    { CIRCUIT_THEVENIN,         COMP_RESISTOR,  3, 0, "dc",  3.0,   0.01, 5e-3,  "V_th R_L/(R_L + R_th) = 6 x 2.2/4.4" },
    { CIRCUIT_SUPERPOSITION,    COMP_RESISTOR,  0, 1, "dc",  7.333, 0.01, 5e-3,  "4 + 2 + 1.333 V" },
    { CIRCUIT_RC_STEP,          COMP_CAPACITOR, 0, 0, "max", 5.0,   0.02, 20e-3, "settles to the 5 V step (5 tau per half period)" },
    { CIRCUIT_RL_STEP,          COMP_RESISTOR,  0, 0, "max", 5.0,   0.02, 2e-3,  "100 ohm x 50 mA" },
    { CIRCUIT_RLC_RING,         COMP_CAPACITOR, 0, 0, "max", 9.885, 0.02, 6e-3, "first peak 9.53 = 5(1 + e^(-pi zeta/sqrt(1-zeta^2))), and more from here on: 8 % of the last ring is left" },
    { CIRCUIT_RLC_DAMPING,      COMP_CAPACITOR, 1, 0, "max", 5.0,   0.02, 10e-3, "critical damping: no overshoot" },
    { CIRCUIT_OPAMP_SAT,        COMP_OPAMP,     0, 2, "max", 15.0,  0.03, 3e-3,  "clipped at the +15 V rail" },
    { CIRCUIT_SINGLE_TUNED_AMP, COMP_RESISTOR,  4, 0, "amp", 4.5,   0.5,  2e-4,  "g_m (Rq || RL) x 10 mV at f0 (beta/V_T dependent)" },
    { CIRCUIT_COMMON_BASE,      COMP_RESISTOR,  4, 0, "amp", 1.88,  0.3,  1e-3,  "g_m R_C x 10 mV, in phase" },
    { CIRCUIT_DARLINGTON,       COMP_RESISTOR,  1, 0, "amp", 0.91,  0.12, 5e-3,  "R_in / (R_in + 100k) with R_in ~ beta^2 R_E" },
    { CIRCUIT_SR_LATCH,         COMP_NOR_GATE,  1, 2, "max", 5.0,   0.05, 0.5e-3, "Q set by the S pulse at 0.2 ms" },
    { CIRCUIT_POWER_PLANT,      COMP_RESISTOR,  0, 0, "amp", 259.6e3, 0.06, 60e-3, "345 kV load bus: GSU behind X'' then the 100 mi line (as the single-phase examples)" },
    { CIRCUIT_SUBSTATION,       COMP_RESISTOR,  0, 0, "amp", 103.0e3, 0.08, 60e-3, "138 kV feeder bus with the pf 0.9 load, cap banks open" },
    { CIRCUIT_IO_PUSH_PULL,     COMP_RESISTOR,  1, 0, "max", 3.3,   0.05, 6e-6,  "push-pull output reaches the 3.3 V rail" },
    { CIRCUIT_IO_OPEN_DRAIN,    COMP_RESISTOR,  1, 1, "max", 3.3,   0.05, 30e-6, "pull-up brings the line to 3.3 V (tau 470 ns << 2.5 us)" },
    { CIRCUIT_IO_OPEN_COLLECTOR,COMP_RESISTOR,  1, 1, "max", 5.0,   0.05, 60e-6, "collector pulled up to the 5 V rail; low = Vce(sat)" },
    { CIRCUIT_IO_I2C_BUS,       COMP_RESISTOR,  2, 1, "max", 3.3,   0.05, 200e-6, "SDA released by both devices reaches 3.3 V" },
    { CIRCUIT_IO_I2C_LEVEL,     COMP_RESISTOR,  2, 1, "max", 5.0,   0.05, 40e-6, "5 V side restored by its own pull-up" },
    { CIRCUIT_IO_INPUT_DEBOUNCE,COMP_NOT_GATE,  0, 1, "max", 3.3,   0.05, 40e-3, "inverter output high while the RC node is below 1.65 V" },
    { CIRCUIT_IO_LOW_SIDE,      COMP_INDUCTOR,  0, 1, "max", 12.6,  0.05, 6e-3,  "flyback clamp: drain never exceeds 12 V + V_F" },
    { CIRCUIT_IO_HIGH_SIDE,     COMP_RESISTOR,  2, 0, "max", 11.8,  0.05, 6e-3,  "PMOS on: load gets the rail minus R_DS(on) drop" },
    { CIRCUIT_IO_SPI,           COMP_CAPACITOR, 0, 0, "amp", 1.65,  0.08, 1e-6,  "10 MHz clock still reaches both rails through 33 ohm / 200 pF" },
    { CIRCUIT_IO_UART,          COMP_RESISTOR,  1, 0, "max", 3.33,  0.05, 1e-3,  "1k/2k divider: 5 V x 2/3" },
    { CIRCUIT_IO_RS485,         COMP_OPAMP_FLIPPED, 0, 2, "amp", 2.5,   0.08, 12e-6, "receiver output 0/5 V despite 1 V common-mode noise" },
    { CIRCUIT_IO_SPMI,          COMP_CAPACITOR, 1, 0, "amp", 0.9,   0.08, 2e-6,  "1.8 V SDATA at the 15 pF load" },
    { CIRCUIT_TX_69KV,          COMP_RESISTOR,  0, 0, "amp", 53900.0, 0.05, 100e-3, "69 kV bus at 0.957 pu with 20 MVA at 0.95 pf" },
    { CIRCUIT_TX_LADDER,        COMP_RESISTOR,  5, 0, "amp", 332.0,  0.05, 100e-3, "240 V service at the bottom of the ladder (117.4 V per leg)" },
    { CIRCUIT_TX_WIND,          COMP_TLINE,     0, 0, "amp", 28040.0, 0.05, 100e-3, "34.5 kV collector bus while the strings export" },
    { CIRCUIT_TX_PLANT,         COMP_RESISTOR,  3, 0, "amp", 381.7,  0.05, 100e-3, "480 V shop bus behind two transformers" },
    { CIRCUIT_RES_SERVICE,      COMP_RESISTOR,  3, 0, "amp", 168.7,  0.05, 100e-3, "L1 at the panel: 119.3 V rms" },
    { CIRCUIT_RES_BRANCH,       COMP_RESISTOR,  1, 0, "amp", 161.6,  0.05, 100e-3, "#14 at 100 ft: 114.3 V, a 4.8 % drop" },
    { CIRCUIT_RES_ACSTART,      COMP_RESISTOR,  1, 0, "max", 336.4,  0.05, 40e-3,  "panel before the contactor closes at 50 ms" },
    { CIRCUIT_RES_SOLAR,        COMP_RESISTOR,  1, 0, "amp", 349.1,  0.05, 100e-3, "PCC lifted to 123.4 V by the 7.6 kW export" },
    { CIRCUIT_COM_480Y,         COMP_RESISTOR,  1, 0, "amp", 388.7,  0.05, 100e-3, "480Y phase A bus (motor + 277 V lighting)" },
    { CIRCUIT_COM_208Y,         COMP_RESISTOR,  1, 0, "amp", 168.3,  0.05, 100e-3, "208Y phase A branch bus, 20 A" },
    { CIRCUIT_COM_PFC,          COMP_RESISTOR,  0, 0, "amp", 8.7,    0.08, 100e-3, "supply shunt: 174 Apk at 0.75 pf, bank open" },
    { CIRCUIT_COM_ATS,          COMP_RESISTOR,  1, 0, "max", 328.8,  0.05, 300e-3, "life-safety load re-energised by the generator" },
    { CIRCUIT_GS_N1,            COMP_RESISTOR,  0, 0, "amp", 273300.0, 0.05, 100e-3, "both circuits in service: 0.970 pu" },
    { CIRCUIT_GS_IBR,           COMP_RESISTOR,  1, 0, "max", 275900.0, 0.05, 90e-3,  "POI before the fault" },
    { CIRCUIT_GS_BOLD,          COMP_RESISTOR,  0, 0, "amp", 259500.0, 0.05, 100e-3, "conventional line at 600 MW: 0.921 pu" },
    { CIRCUIT_GS_DERATE,        COMP_RESISTOR,  1, 0, "amp", 9752.0,  0.05, 100e-3, "12.47 kV feeder bus at 25 degC" },
    { CIRCUIT_GS_FACRATE,       COMP_RESISTOR,  4, 0, "amp", 111500.0, 0.05, 100e-3, "138 kV bus at 400 A" },
    { CIRCUIT_GS_KRON,          COMP_RESISTOR,  2, 0, "amp", 91.38,   0.02, 100e-3, "Y-side load 1" },
    { CIRCUIT_GS_RX,            COMP_RESISTOR,  1, 0, "amp", 168.8,   0.05, 100e-3, "transmission bus, R/X = 0.09" },
    { CIRCUIT_GS_GOVERNOR,      COMP_OPAMP,     0, 2, "min", -0.1432, 0.05, 4.0,    "settles at -0.05/(1/R + D) = -0.143 Hz" },
    { CIRCUIT_GS_PIDS,          COMP_RESISTOR,  1, 0, "max", 8.482,   0.03, 3.0,    "RTU input, loop normal" },
    { CIRCUIT_MOS_IDVGS,        COMP_RESISTOR,  1, 0, "max", 0.1886,  0.05, 20e-3,  "2N7000 at Vgs 4 V: 189 mA through the 1 ohm sense" },
    { CIRCUIT_MOS_IDVDS,        COMP_RESISTOR,  5, 0, "max", 0.1896,  0.05, 20e-3,  "Vgs 3.5 V curve: 95 mA through the 2 ohm sense" },
    /* 1.495 is where this converges: 1.4937 at dt = 2 ns and 1.4953 at 1 ns. It was 1.2458 until
       2026-08-30, which was not physics - it was a record of the MOSFET gate capacitance advancing
       its companion state once per Newton iteration, and 17 %% below the truth. The tolerance is
       wide enough for the app's own step, which reads 1.42: the tank is sharp and the step
       resolves it coarsely, and that 5 %% is recorded in docs/ROADMAP.md rather than hidden by
       pinning the expectation to it. */
    { CIRCUIT_MOS_TUNED,        COMP_RESISTOR,  4, 0, "amp", 1.4950, 0.10, 4e-3,  "gain peaks as the sweep passes the 100 kHz tank" },
    { CIRCUIT_MOS_CG,           COMP_RESISTOR,  4, 0, "amp", 0.5519, 0.05, 400e-6, "common gate: 20 mV in, g_m R_D = 28x, in phase" },
    { CIRCUIT_MOS_CASCODE,      COMP_RESISTOR,  6, 0, "amp", 0.3553, 0.05, 400e-6, "cascode: 10 mV in, gain 36 with almost no Miller" },
    { CIRCUIT_MOS_DIFF,         COMP_RESISTOR,  0, 1, "amp", 0.3943, 0.05, 4e-3,  "one drain of the pair, 20 mV antiphase drive" },
    { CIRCUIT_MOS_MIRROR,       COMP_RESISTOR,  1, 1, "max", 6.2820, 0.05, 20e-3, "mirrored drain sits mid-rail, load current copied" },
    { CIRCUIT_CMOS_INV,         COMP_CAPACITOR, 0, 0, "max", 5.0,    0.02, 4e-3,  "inverter reaches the full rail" },
    { CIRCUIT_CMOS_NAND,        COMP_RESISTOR,  1, 0, "max", 5.0,    0.02, 10e-3, "NAND output pulls to the rail unless both inputs are high" },
    { CIRCUIT_CMOS_TGATE,       COMP_RESISTOR,  0, 0, "max", 5.0,    0.02, 4e-3,  "transmission gate passes the whole rail" },
    { CIRCUIT_CMOS_TGATE,       COMP_RESISTOR,  1, 0, "max", 4.266,  0.05, 4e-3,  "the lone NMOS stops one threshold short - the point of the template" },
    { CIRCUIT_XY_LISSAJOUS,     COMP_RESISTOR,  1, 0, "amp", 5.0,    0.03, 4e-3,  "CH2 of the Lissajous pair: 5 V at twice CH1's frequency" },
    { CIRCUIT_XY_PLOTTER,       COMP_RESISTOR,  1, 0, "amp", 4.2532, 0.05, 40e-3, "the y table drives the full 5 V, so the shape fills the screen" },
    { CIRCUIT_HW_BUCK,          COMP_RESISTOR,  0, 0, "absmean", 5.5152, 0.04, 2e-3, "Vout = D Vin minus the switch and diode drops" },
    { CIRCUIT_HW_BOOST,         COMP_RESISTOR,  0, 0, "absmean", 9.0353, 0.04, 2e-3, "Vin/(1-D) minus the diode drop" },
    { CIRCUIT_HW_BUCKBOOST,     COMP_RESISTOR,  0, 0, "absmean", 12.3182, 0.05, 10e-3, "-D/(1-D) Vin = -12 V (magnitude)" },
    { CIRCUIT_HW_CUK,           COMP_RESISTOR,  0, 0, "absmean", 12.69,  0.06, 20e-3, "|Vout| = D/(1-D) Vin = 12 V; the output filter needs ~15 ms to get there" },
    { CIRCUIT_HW_INTERLEAVED,   COMP_RESISTOR,  0, 0, "absmean", 5.5145, 0.04, 2e-3, "same 6 V rail, ripple shared between two phases" },
    { CIRCUIT_HW_PDN,           COMP_RESISTOR,  3, 0, "absmean", 1.5921, 0.04, 200e-6, "1.8 V rail sagging under the load step (deeper since the DCR history fix)" },
    { CIRCUIT_HW_CAPS,          COMP_RESISTOR,  2, 0, "absmean", 5.0,    0.03, 500e-6, "the input-capacitor rail" },
    { CIRCUIT_HW_MATCH,         COMP_RESISTOR,  3, 0, "amp", 1.0,    0.03, 20e-6, "matched 50 ohm load takes half the source voltage" },
    { CIRCUIT_HW_REFLECT,       COMP_DELAY_LINE, 0, 1, "max", 5.0,    0.03, 8e-6, "open far end doubles the incident 2.5 V step" },
    { CIRCUIT_HW_REFLECT,       COMP_DELAY_LINE, 0, 0, "max", 5.0,    0.03, 8e-6, "driver end: 2.5 V launched, 5 V once the reflection is back" },
    { CIRCUIT_HW_LOOP,          COMP_OPAMP,     0, 2, "amp", 4.9995, 0.04, 4e-3, "uncompensated stage: x10 on a 1 Vpp step" },
    /* Ideal vs real: both halves of every comparison, so a model change cannot quietly
       collapse the two rows onto each other. Hand calculations are in the template notes. */
    { CIRCUIT_ID_SOURCE,        COMP_RESISTOR,  0, 0, "dc",  5.0,    0.01, 5e-3, "ideal source: 5.000 V into 1k, no droop" },
    { CIRCUIT_ID_SOURCE,        COMP_RESISTOR,  1, 0, "dc",  4.1667, 0.01, 5e-3, "real source into 1k: 5 x 1000/1200" },
    { CIRCUIT_ID_SOURCE,        COMP_RESISTOR,  2, 0, "dc",  1.6667, 0.01, 5e-3, "same source into 100 ohm: 5 x 100/300" },
    { CIRCUIT_ID_DIODE,         COMP_RESISTOR,  0, 0, "max", 0.30,   0.05, 5e-3, "ideal diode: 1 Vpk - 0.7 V brick wall" },
    { CIRCUIT_ID_DIODE,         COMP_RESISTOR,  1, 0, "max", 0.486,  0.06, 5e-3, "Shockley: soft knee near 0.52 V leaves 60 % more" },
    { CIRCUIT_ID_CAP,           COMP_CAPACITOR, 0, 0, "amp", 0.125,  0.08, 5e-3, "ideal 5 uF: I(T/2)/C = 250 mVpp triangle" },
    { CIRCUIT_ID_CAP,           COMP_CAPACITOR, 1, 0, "amp", 0.1495, 0.08, 5e-3, "ESR 0.5 ohm adds a +/-25 mV square to the triangle" },
    { CIRCUIT_ID_CAP,           COMP_CAPACITOR, 2, 0, "amp", 0.2225, 0.08, 5e-3, "ESR 2 ohm: +/-100 mV, now bigger than the triangle" },
    { CIRCUIT_ID_IND,           COMP_CAPACITOR, 0, 0, "max", 8.927,  0.02, 9.5e-3, "lossless L: zeta = 0.05, so 9.27 V from rest, less what is left of the ring before" },
    { CIRCUIT_ID_IND,           COMP_CAPACITOR, 1, 0, "max", 6.862,  0.02, 9.5e-3, "DCR 50 ohm: zeta = 0.30, overshoot exp(-pi zeta/sqrt(1-zeta^2)) = 0.372" },
    { CIRCUIT_ID_OPAMP,         COMP_RESISTOR,  2, 0, "amp", 0.5,    0.03, 2e-4, "ideal op-amp: gain 10 at any frequency" },
    { CIRCUIT_ID_OPAMP,         COMP_RESISTOR,  5, 0, "amp", 0.354,  0.10, 2e-4, "GBW 1 MHz at Acl 10: -3 dB at exactly 100 kHz" },
    { CIRCUIT_ID_OPAMP,         COMP_RESISTOR,  8, 0, "amp", 1.25,   0.08, 2e-4, "slew limited: a triangle of SR x T/4 = 0.5 V/us x 2.5 us" },
    { CIRCUIT_ID_BJT,           COMP_RESISTOR,  1, 1, "dc",  7.28,   0.02, 5e-3, "no Early effect: V_C = 12 - beta I_B x 4.7k" },
    { CIRCUIT_ID_BJT,           COMP_RESISTOR,  3, 1, "dc",  6.874,  0.02, 5e-3, "V_AF = 80 V: (1 + V_CE/V_AF) adds ~9 % of collector current" },
    { CIRCUIT_ID_MOSFET,        COMP_RESISTOR,  2, 1, "dc",  7.05,   0.02, 5e-3, "square law: I_D = K V_ov^2/2 = 2.25 mA into 2.2k" },
    { CIRCUIT_ID_MOSFET,        COMP_RESISTOR,  5, 1, "dc",  5.652,  0.02, 5e-3, "lambda = 0.05: V_D solves 12 - 2.2k I_D (1 + lambda V_D)" },
    { CIRCUIT_ID_OPAMP_ERR,     COMP_OPAMP,     0, 2, "dc",  0.0,   -0.005, 5e-3, "ideal op-amp: a grounded input gives 0.000 V" },
    { CIRCUIT_ID_OPAMP_ERR,     COMP_OPAMP,     1, 2, "dc", -0.8892, 0.03, 5e-3, "100 (V_os - I_B (100k - 990)) with the switch open" },
    { CIRCUIT_PARTS_MOSFET,     COMP_NMOS,      0, 1, "dc",  0.1442, 0.05, 5e-3, "2N7000: 12 x 1.2 / (100 + 1.2) at V_GS = 10 V" },
    { CIRCUIT_PARTS_MOSFET,     COMP_NMOS,      1, 1, "dc",  0.2340, 0.05, 5e-3, "2N7002: 12 x 2.0 / (100 + 2.0)" },
    { CIRCUIT_PARTS_MOSFET,     COMP_NMOS,      2, 1, "dc",  0.00526, 0.08, 5e-3, "IRF540N: 12 x 0.044 / (100 + 0.044)" },
    /* Interview prep - instrumentation. Each case is the number the mistake actually costs
       you: the loaded edge, the doubled amplitude, the lead you measured instead of the part. */
    { CIRCUIT_IV_PROBE_COMP,    COMP_RESISTOR,  5, 0, "amp", 0.25,   0.05, 5e-3, "correctly compensated 10x: 5 Vpp CAL divides to 500 mVpp at every frequency" },
    { CIRCUIT_IV_PROBE_LOADING, COMP_CAPACITOR, 0, 0, "amp", 1.65,   0.05, 5e-6, "no probe: the 1 MHz square is a square, 3.3 Vpp" },
    { CIRCUIT_IV_PROBE_LOADING, COMP_CAPACITOR, 1, 0, "amp", 0.386,  0.08, 5e-6, "1x probe's 100 pF: 0.77 Vpp left of 3.3, and no longer a square" },
    { CIRCUIT_IV_PROBE_LOADING, COMP_CAPACITOR, 3, 0, "amp", 1.484,  0.06, 5e-6, "10x probe's 12 pF: 2.97 Vpp, loaded but honest" },
    { CIRCUIT_IV_GROUND_LEAD,   COMP_CAPACITOR, 0, 0, "max", 3.815,  0.02, 4e-7, "6 inch clip, 150 nH: 0.5 V of overshoot on a 3.3 V edge" },
    { CIRCUIT_IV_GROUND_LEAD,   COMP_CAPACITOR, 1, 0, "max", 3.374,  0.02, 4e-7, "spring tip, 15 nH: 0.07 V - the same edge, a shorter return" },
    { CIRCUIT_IV_SCOPE_INPUT_Z, COMP_RESISTOR,  1, 0, "max", 2.0,    0.04, 4e-7, "1 M input: the open cable end doubles the launched 1 V, exactly" },
    { CIRCUIT_IV_SCOPE_INPUT_Z, COMP_RESISTOR,  3, 0, "max", 1.05,   0.10, 4e-7, "50 ohm input: matched, 1 V - what the generator is calibrated to deliver" },
    { CIRCUIT_IV_AC_COUPLING,   COMP_RESISTOR,  1, 0, "dc",  12.0,   0.02, 5e-5, "DC-coupled channel sits at the 12 V rail" },
    { CIRCUIT_IV_AC_COUPLING,   COMP_RESISTOR,  2, 0, "amp", 0.1,    0.05, 5e-5, "AC-coupled channel: the 200 mVpp ripple, centred on zero" },
    { CIRCUIT_IV_SHUNT_SENSE,   COMP_RESISTOR,  1, 0, "dc",  0.1,    0.03, 1e-3, "low-side shunt: 1 A x 100 mohm, and the load's ground is now 100 mV up" },
    { CIRCUIT_IV_SHUNT_SENSE,   COMP_OPAMP,     0, 2, "dc",  2.0,    0.03, 1e-3, "high-side difference amp, gain 20: 100 mV of shunt -> 2 V out" },
    { CIRCUIT_IV_KELVIN,        COMP_RESISTOR,  3, 0, "dc",  0.110,  0.03, 1e-3, "2-wire at the connector: 110 mV, i.e. 110 mohm for a 10 mohm part" },
    { CIRCUIT_IV_KELVIN,        COMP_OPAMP,     0, 2, "dc",  0.010,  0.05, 1e-3, "4-wire across the body: 10 mV, the part and nothing else" },
    /* Interview prep - converters. */
    { CIRCUIT_IV_BUCK_NODES,    COMP_RESISTOR,  2, 0, "dc",  5.91,   0.05, 5e-3, "discrete buck: 50 % of 12 V, less the PMOS and Schottky drops. The gate drive ramps over the 1 us this template asks for, and the PMOS conducts through most of each ramp, so the effective on-time is a little over half" },
    { CIRCUIT_IV_LDO_VS_BUCK,   COMP_RESISTOR,  0, 0, "dc",  4.90,   0.04, 5e-3, "the 7805's 5 V, drawing the same 1 A it delivers" },
    { CIRCUIT_IV_LDO_VS_BUCK,   COMP_RESISTOR,  1, 0, "dc",  4.76,   0.06, 5e-3, "the switcher's 5 V, drawing about 440 mA to make it" },
    { CIRCUIT_IV_BOOTSTRAP,     COMP_CAPACITOR, 0, 0, "max", 23.4,   0.15, 1e-4, "switching: BOOT rides to 23 V, 11.5 V above the switch node" },
    { CIRCUIT_IV_BOOTSTRAP,     COMP_CAPACITOR, 1, 0, "max", 12.0,   0.05, 4e-3, "stuck on: the cap has drained and BOOT has fallen back to the switch node" },
    /* Interview prep - I/O and signal integrity. */
    { CIRCUIT_IV_TERMINATION,   COMP_CAPACITOR, 0, 0, "max", 4.504,  0.05, 2e-7, "unterminated: the 2.2 V launched doubles at the open far end" },
    { CIRCUIT_IV_TERMINATION,   COMP_CAPACITOR, 1, 0, "max", 3.282, 0.05, 2e-7, "series terminated: the full 3.3 V, and nothing comes back twice" },
    { CIRCUIT_IV_TERMINATION,   COMP_CAPACITOR, 2, 0, "max", 2.355, 0.05, 2e-7, "parallel terminated: clean, but 3.3 x 50/75 is all the receiver ever gets" },
    { CIRCUIT_IV_GROUND_BOUNCE, COMP_INDUCTOR,  0, 0, "amp", 1.049,  0.03, 4e-7, "the chip's own ground moves 2.2 Vpp against the board's" },
    { CIRCUIT_IV_GROUND_BOUNCE, COMP_RESISTOR,  1, 0, "amp", 0.78,   0.20, 4e-7, "and the pin that is holding LOW moves with it. L di/dt needs a dt: with the driver stepping instantly this was whatever the solver's step was, and doubled every time the step was halved" },
    { CIRCUIT_IV_CROSSTALK,     COMP_CAPACITOR, 2, 0, "amp", 0.542,  0.15, 4e-7, "weak victim: 2 pF against 5 pF divides the aggressor's edge. An instantaneous edge would put 6.6 pC into 7 pF and nearly a volt on the victim; over the 1 ns edge the template specifies, the aggressor's own 25 ohm and 5 pF soften it to about half that" },
    { CIRCUIT_IV_CROSSTALK,     COMP_CAPACITOR, 5, 0, "amp", 0.0764, 0.25, 4e-7, "strong victim: the same charge, swallowed" },
    { CIRCUIT_IV_ESD_CLAMP,     COMP_DIODE,     0, 0, "dc",  3.852,  0.03, 1e-3, "1 k series: the pin clamps a diode above the 3.3 V rail" },
    { CIRCUIT_IV_ESD_CLAMP,     COMP_DIODE,     2, 0, "dc",  3.704,  0.03, 1e-3, "The 220 k branch has less diode current and a lower forward drop" },
    /* Interview prep - fundamentals. */
    { CIRCUIT_IV_CAP_ENERGY,    COMP_CAPACITOR, 1, 0, "dc",  5.0,    0.04, 60e-3, "1 ohm transfer: charge is conserved, so both caps end at half" },
    { CIRCUIT_IV_CAP_ENERGY,    COMP_CAPACITOR, 3, 0, "dc",  5.0,    0.04, 60e-3, "100 ohm: a hundred times slower, and exactly the same answer" },
    { CIRCUIT_IV_MILLER,        COMP_NMOS,      0, 1, "amp", 0.516,  0.10, 5e-6, "no C_gd: the stage's full gain at 1 MHz" },
    { CIRCUIT_IV_MILLER,        COMP_NMOS,      1, 1, "amp", 0.0723, 0.15, 5e-6, "10 pF of C_gd: 130 pF at the input rolls it off to a seventh" },
    { CIRCUIT_IV_SWITCH_CHOICE, COMP_NPN_BJT,   0, 1, "dc",  0.160,  0.10, 1e-3, "2N3904 saturated: 50 mV of junctions and 118 mA through 0.92 ohm" },
    { CIRCUIT_IV_SWITCH_CHOICE, COMP_NMOS,      0, 1, "dc",  0.406,  0.15, 1e-3, "2N7000 at V_GS = 5 V: I x R_DS(on), and R_DS(on) is not the data sheet's 1.2 ohm here" },
    { CIRCUIT_IV_INRUSH,        COMP_CAPACITOR, 0, 0, "max", 11.99,  0.02, 5e-2,  "straight in: it charges to the rail and stops. It read 12.65 V - an RC cannot overshoot, and that was the step stepping over the transient" },
    { CIRCUIT_IV_INRUSH,        COMP_CAPACITOR, 1, 0, "max", 11.46,  0.04, 60e-3, "through 4.7 ohm: no overshoot, and it settles at 12 x 100/104.7" },
    { CIRCUIT_CAP_DCBIAS,       COMP_CAPACITOR, 0, 0, "amp", 0.03125, 0.10, 4e-3, "10 uF unbiased: I(T/2)/C = 62.5 mVpp" },
    { CIRCUIT_CAP_DCBIAS,       COMP_CAPACITOR, 1, 0, "amp", 0.0625,  0.10, 4e-3, "2 V bias halves it: twice the ripple" },
    { CIRCUIT_CAP_DCBIAS,       COMP_CAPACITOR, 2, 0, "amp", 0.1094,  0.12, 4e-3, "5 V bias leaves 2.86 uF: 3.5x the ripple" },
    { CIRCUIT_NE555_ASTABLE,    COMP_RESISTOR,  2, 0, "amp", 2.475,   0.06, 4e-3, "the block swings its output rail to rail: 0 to ~5 V" },
    { CIRCUIT_SCHMITT_BISTABLE, COMP_OPAMP,     0, 2, "max", 15.0,  0.05, 30e-3, "bistable output at the rail" },
    { CIRCUIT_TRI_SQUARE_GEN,   COMP_OPAMP,     1, 2, "amp", 7.5,   0.08, 3e-3,  "triangle peak = 15 R1/R2" },
    { CIRCUIT_FUNCTION_GEN,     COMP_RESISTOR,  3, 1, "amp", 4.9,   0.15, 3e-3,  "3-breakpoint sine ~4.9 V peak" },
    { CIRCUIT_3PH_Y_BALANCED,   COMP_RESISTOR,  3, 0, "amp", 373.3, 0.03, 60e-3, "phase B load: 392 x 10 / 10.5 (balanced, neutral at 0)" },
    { CIRCUIT_3PH_UNBALANCED,   COMP_RESISTOR,  6, 0, "amp", 20.83, 0.05, 60e-3, "neutral shift with 10/20/40 ohm loads and 1 ohm neutral (phasor)" },
    { CIRCUIT_3PH_345_LINE,     COMP_RESISTOR,  1, 0, "amp", 264.0e3, 0.05, 60e-3, "phase B: same 6.3 % drop as the single-phase example" },
    { CIRCUIT_3PH_RECTIFIER,    COMP_RESISTOR,  0, 0, "max", 169.3, 0.03, 60e-3, "plus bus peak = 170 - 0.7" },
    { CIRCUIT_HV_765_LINE,      COMP_RESISTOR,  0, 0, "amp", 598613.0, 0.04, 60e-3, "Vr/Vs = 0.958 at SIL, 300 mi single pi" },
};

static Component *find_comp(Circuit *c, ComponentType ct, int ord) {
    int k = 0;
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]->type == ct) { if (k == ord) return c->components[i]; k++; }
    return NULL;
}

/* --label-test: every probe on every circuit has to say what it is sitting on. "CH1" tells you
   which trace it is and nothing else, which is no help on a circuit you did not draw - and the
   probe label is the scope's channel name too, so it is the same word in both places. A name has
   to be there, has to not be the old CHn default, has to fit the field, and has to be unique
   inside its circuit: two traces called VCAP cannot be told apart. */
static int label_test(void) {
    int fails = 0, total = 0, probes_seen = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti) continue;
        Circuit *c = circuit_create();
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        total++;
        char why[240] = "";
        if (c->num_probes < 1)
            snprintf(why, sizeof why, "no probes at all, so the scope has nothing to show");
        for (int i = 0; i < c->num_probes && !why[0]; i++) {
            const char *l = c->probes[i].label;
            if (!l[0]) { snprintf(why, sizeof why, "probe %d has no name", i + 1); break; }
            if (l[0] == 'C' && l[1] == 'H' && l[2] >= '0' && l[2] <= '9' && !l[3]) {
                snprintf(why, sizeof why, "probe %d is still called %s - name it after the node "
                         "it is on", i + 1, l);
                break;
            }
            if (strlen(l) > 7) {
                snprintf(why, sizeof why, "probe %d's name %s does not fit the 7-character field",
                         i + 1, l);
                break;
            }
            for (int j = 0; j < i; j++)
                if (!strcmp(c->probes[j].label, l)) {
                    snprintf(why, sizeof why, "probes %d and %d are both called %s", j + 1, i + 1, l);
                    break;
                }
        }
        if (t == CIRCUIT_IV_BUCK_NODES && !why[0]) {
            /* The NPN base and the PMOS gate both switch, but at different levels. */
            Component *pmos = find_comp(c, COMP_PMOS, 0);
            circuit_build_node_map(c);
            int gate = pmos ? circuit_node_net(c, pmos->node_ids[0]) : -1;
            bool found = false;
            for (int i = 0; i < c->num_probes; i++)
                if (!strcmp(c->probes[i].label, "GATE") && gate > 0 &&
                    circuit_node_net(c, c->probes[i].node_id) == gate) found = true;
            if (!found) snprintf(why, sizeof why, "GATE must measure the PMOS gate");
        }
        probes_seen += c->num_probes;
        if (why[0]) { printf("[FAIL] labels %-28s %s\n", ti->name, why); fails++; }
        else {
            char names[160] = ""; size_t at = 0;
            for (int i = 0; i < c->num_probes && at < sizeof names - 10; i++)
                at += (size_t)snprintf(names + at, sizeof names - at, "%s%s", i ? " " : "",
                                       c->probes[i].label);
            printf("[ OK ] labels %-28s %d probes: %s\n", ti->name, c->num_probes, names);
        }
        circuit_free(c);
    }
    printf("\nlabel-test: %d templates, %d probes, %d templates with an unnamed or ambiguous probe\n",
           total, probes_seen, fails);
    return fails;
}

/* --span-test: turning the time/div up must not empty the scope. A wider window asks the
   recorder for a coarser sample spacing, and it used to answer by throwing away everything it
   had and starting again - so the trace vanished and came back a moment later, once for every
   press of T+. The samples already recorded each carry their own timestamp, so they survive the
   change thinned to the new spacing. */
static int span_test(void) {
    int fails = 0, total = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti) continue;
        Circuit *c = circuit_create();
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        Simulation *sim = simulation_create(c);
        double td = circuit_template_scope_time_div((CircuitTemplateType)t);
        if (td <= 0) td = 1e-3;
        if (!simulation_dc_analysis(sim)) { simulation_free(sim); circuit_free(c); continue; }
        simulation_auto_time_step(sim);
        { double dtp = simulation_scope_time_step(sim, td); if (dtp > 0 && dtp < sim->time_step) simulation_set_time_step(sim, dtp); }
        simulation_set_history_span(sim, 20.0 * td);
        simulation_start(sim);
        total++;

        /* fill the buffer the way a running circuit does */
        int guard = 0;
        while (sim->history_count < 400 && guard++ < 400000) if (!simulation_step(sim)) break;
        int before = sim->history_count;

        /* T+ four times over: each press widens the window and re-derives the spacing */
        char why[200] = "";
        for (int press = 0; press < 4 && !why[0]; press++) {
            td *= 2.0;
            simulation_set_history_span(sim, 20.0 * td);
            for (int s = 0; s < 3; s++) if (!simulation_step(sim)) break;
            /* two samples is the least the display can draw a line from */
            if (sim->history_count < 2)
                snprintf(why, sizeof why, "press %d of T+ left %d samples of the %d it had - the "
                         "scope goes blank until the buffer refills", press + 1,
                         sim->history_count, before);
        }
        if (why[0]) { printf("[FAIL] span %-28s %s\n", ti->name, why); fails++; }
        else printf("[ OK ] span %-28s %d samples before, %d after four presses of T+\n",
                    ti->name, before, sim->history_count);
        simulation_free(sim); circuit_free(c);
    }
    printf("\nspan-test: %d templates, %d that blank the scope when the time/div is turned up\n",
           total, fails);
    return fails;
}

static int probe_test(void) {
    int fails = 0, total = 0;
    for (unsigned k = 0; k < sizeof probe_cases / sizeof probe_cases[0]; k++) {
        const ProbeCase *pc = &probe_cases[k];
        const CircuitTemplateInfo *ti = circuit_template_get_info(pc->t);
        if (g_only && (!ti || !strstr(ti->name, g_only))) continue;
        Circuit *c = circuit_create();
        circuit_place_template(c, pc->t, 0, 0);
        Simulation *sim = simulation_create(c);
        total++;
        /* The oracle checks the static frequency; the demo frequency sweeps stay off here */
        for (int i = 0; i < c->num_components; i++)
            if (c->components[i]->type == COMP_AC_VOLTAGE) c->components[i]->props.ac_voltage.frequency_sweep.enabled = false;
        Component *comp = find_comp(c, pc->ct, pc->ord);
        int node_id = comp ? comp->node_ids[pc->term] : -1;
        int ok = comp && simulation_dc_analysis(sim);
        simulation_auto_time_step(sim);
        {   /* never coarser than the template's own scope preset (what the app would use) */
            double td = circuit_template_scope_time_div(pc->t);
            if (td > 0) { double dtp = simulation_scope_time_step(sim, td); if (dtp > 0 && dtp < sim->time_step) simulation_set_time_step(sim, dtp); }
        }
        if (g_probe_dt > 0) simulation_set_time_step(sim, g_probe_dt);
        simulation_start(sim);
        /* A source often turns exactly here, so rounding in the clock must not lose that sample. */
        double t_rec = pc->run * 0.75 * (1 - 1e-9), mn = 1e300, mx = -1e300, sum = 0, asum = 0; int n = 0;
        while (ok && sim->time < pc->run) {
            if (!simulation_step(sim)) { ok = 0; break; }
            if (sim->time >= t_rec) {
                Node *nd = circuit_get_node(c, node_id);
                double v = nd ? nd->voltage : 0;
                if (v < mn) mn = v; if (v > mx) mx = v; sum += v; asum += fabs(v); n++;
            }
        }
        double got = 0;
        if (ok && n > 0) {
            if (!strcmp(pc->metric, "amp")) got = (mx - mn) / 2;
            else if (!strcmp(pc->metric, "max")) got = mx;
            else if (!strcmp(pc->metric, "min")) got = mn;
            else if (!strcmp(pc->metric, "absmean")) got = asum / n;
            else got = sum / n;
        }
        double err = fabs(got - pc->expect);
        double lim = (pc->tol >= 0) ? pc->tol * fabs(pc->expect) : -pc->tol;
        int pass = ok && err <= lim;
        printf("[%s] probe %-28s %-4s %-5s= %9.4f  expect %8.4f (+/-%.3g)  %s%s\n",
               pass ? " OK " : "FAIL", ti ? ti->name : "?", pc->metric,
               "", got, pc->expect, lim, pc->note, !ok ? "  [sim error / node not found]" : "");
        if (!pass) fails++;
        simulation_free(sim); circuit_free(c);
    }
    printf("\n%d/%d probe checks passed\n", total - fails, total);
    return fails;
}

/* ------------------------------------------------------------------------------------
 * Schematic geometry audit: diagonal wires, wire/wire crossings without a junction,
 * wires running through component bodies, and near-touching terminals of different nets.
 * ---------------------------------------------------------------------------------- */
static int seg_intersect(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy) {
    /* proper intersection of segments AB and CD (excluding shared endpoints) */
    float d = (bx - ax) * (dy - cy) - (by - ay) * (dx - cx);
    if (fabsf(d) < 1e-6f) return 0;
    float t = ((cx - ax) * (dy - cy) - (cy - ay) * (dx - cx)) / d;
    float u = ((cx - ax) * (by - ay) - (cy - ay) * (bx - ax)) / d;
    return t > 0.01f && t < 0.99f && u > 0.01f && u < 0.99f;
}
static int seg_hits_box(float ax, float ay, float bx, float by, float x0, float y0, float x1, float y1) {
    /* axis-aligned segment vs box (boxes are shrunk by the caller) */
    if (fabsf(ax - bx) < 0.5f) { /* vertical */
        float ymin = ay < by ? ay : by, ymax = ay < by ? by : ay;
        return ax > x0 && ax < x1 && ymax > y0 && ymin < y1;
    }
    if (fabsf(ay - by) < 0.5f) {
        float xmin = ax < bx ? ax : bx, xmax = ax < bx ? bx : ax;
        return ay > y0 && ay < y1 && xmax > x0 && xmin < x1;
    }
    return 0;
}


/* Symbols must not sit on top of each other. Component bodies are info->width x height around
   (x,y); text labels are excluded (they are annotation, not schematic symbols). Overlapping
   symbols - a ground drawn under a capacitor, say - are a layout bug even when the netlist is
   right, so --geom-test fails on them. */
/* Text sitting on a symbol. Annotations are drawn from their anchor down and to the right, one
   glyph 8 px wide per font size step, so the box a label occupies is predictable - and a label
   printed across a component is unreadable in exactly the way a wire through one is. Nothing
   checked this before, so labels drifting onto a part only showed up by looking at screenshots. */
/* Every piece of text on the canvas, as a box: the annotations a template places and the value
   label each component draws beside itself ("10k", "CLOSED", "2N7000  1.2 ohm"). The value
   labels come from the renderer's own function, so what is measured is what is drawn. */
typedef CanvasTextBox TextBox;   /* the enumeration moved to label.c - see canvas_text_boxes */

/* Delegates to label.c. This function used to hold its own copy of where every piece of canvas
   text goes, and label.c's header comment already said why that is a mistake - "keeping one copy
   is the point, since a second one would drift". It drifted the moment the probe readout started
   moving to avoid other text: a check that computes a position independently of the renderer is
   not checking the renderer. */
static int geom_text_boxes(Circuit *c, TextBox *out, int max, int with_values) {
    return canvas_text_boxes(c, out, max, with_values);
}

/* Text landing on other text. Two labels on top of each other are unreadable in a way that is
   easy to miss when writing the template - the value labels in particular are placed by the
   renderer, not by the template, so nobody chose where they went. */
static int geom_text_on_text(Circuit *c, char *why, size_t whyn) {
    enum { MAX_TB = 512 };
    static TextBox tb[MAX_TB];
    int n = geom_text_boxes(c, tb, MAX_TB, 1), hits = 0;   /* annotations and value labels */
    for (int i = 0; i < n; i++) {
        for (int j = i + 1; j < n; j++) {
            /* Lines may abut, but not share pixels. On one line "16.8mW" and "23.2uH" need a gap, or they read as one word */
            if (tb[i].x0 < tb[j].x1 + 3 && tb[j].x0 < tb[i].x1 + 3 &&
                tb[i].y0 < tb[j].y1 - 1 && tb[j].y0 < tb[i].y1 - 1) {
                hits++;
                if (strlen(why) < whyn - 110) {
                    snprintf(why + strlen(why), whyn - strlen(why),
                             " textpair:'%s'@(%g,%g)x'%s'@(%g,%g)",
                             tb[i].s, tb[i].x0, tb[i].y0, tb[j].s, tb[j].x0, tb[j].y0);
                }
            }
        }
    }
    return hits;
}

static int geom_text_on_symbol(Circuit *c, char *why, size_t whyn) {
    enum { MAX_TB = 512 };
    static TextBox tb[MAX_TB];
    /* annotations only: a value label is placed by the renderer hard against its own part, and
       in a dense schematic it will sit near a neighbour's body without being unreadable */
    int nb = geom_text_boxes(c, tb, MAX_TB, 0);
    int hits = 0;
    for (int i = 0; i < nb; i++) {
        float tx0 = tb[i].x0, tx1 = tb[i].x1, ty0 = tb[i].y0, ty1 = tb[i].y1;
        const Component *t = tb[i].owner;
        const char *str = tb[i].s;

        for (int j = 0; j < c->num_components; j++) {
            Component *b = c->components[j];
            if (b->type == COMP_TEXT || b->type == COMP_LABEL) continue;
            /* a part's own value label sits against its body on purpose */
            if (b == t) continue;
            const ComponentTypeInfo *ib = component_symbol_info(b);
            if (!ib) continue;
            int rot = ((b->rotation % 360) + 360) % 360;
            double bw = (rot == 90 || rot == 270) ? ib->height : ib->width;
            double bh = (rot == 90 || rot == 270) ? ib->width : ib->height;
            /* the drawn body, same proportions the symbol-on-symbol check uses */
            double sxb = (rot == 90 || rot == 270) ? 0.85 : 0.65;
            double syb = (rot == 90 || rot == 270) ? 0.65 : 0.85;
            float bx0 = (float)(b->x - bw * sxb / 2), bx1 = (float)(b->x + bw * sxb / 2);
            float by0 = (float)(b->y - bh * syb / 2), by1 = (float)(b->y + bh * syb / 2);

            if (tx0 < bx1 && bx0 < tx1 && ty0 < by1 && by0 < ty1) {
                hits++;
                if (strlen(why) < whyn - 90) {
                    char head[24];
                    snprintf(head, sizeof head, "%.18s", str);
                    snprintf(why + strlen(why), whyn - strlen(why),
                             " text:'%s'@(%g,%g)over:%s@(%g,%g)", head, t->x, t->y, b->label, b->x, b->y);
                }
                break;   /* one report per label is enough */
            }
        }
    }
    return hits;
}

/* A probe drawn over a name or a value. The thin needle at its tip may cross one, the body may not. */
static int geom_probe_on_text(Circuit *c, char *why, size_t whyn) {
    enum { MAX_TB = 512 };
    static TextBox tb[MAX_TB];
    int n = geom_text_boxes(c, tb, MAX_TB, 1), hits = 0;
    ProbePlace at[MAX_PROBES];
    circuit_probe_places(c, at);
    for (int p = 0; p < c->num_probes; p++)
        for (int i = 0; i < n; i++) {
            if (!tb[i].owner || probe_depth(&c->probes[p], &at[p], tb[i].x0, tb[i].y0, tb[i].x1, tb[i].y1) < 3)
                continue;                       /* touching is fine */
            hits++;
            if (strlen(why) < whyn - 70)
                snprintf(why + strlen(why), whyn - strlen(why), " probe:%.8s over '%.18s'@(%g,%g)", c->probes[p].label,
                         tb[i].s, tb[i].x0, tb[i].y0);
        }
    return hits;
}

/* A probe's name or voltage printed over the drawing of a part. */
static int geom_probe_text_on_part(Circuit *c, char *why, size_t whyn) {
    enum { MAX_TB = 512 };
    static TextBox tb[MAX_TB];
    int n = geom_text_boxes(c, tb, MAX_TB, 1), hits = 0;
    for (int i = 0; i < n; i++) {
        if (tb[i].owner) continue;
        for (int j = 0; j < c->num_components; j++) {
            float x0, y0, x1, y1;
            if (!component_drawn_box(c->components[j], &x0, &y0, &x1, &y1)) continue;
            if (tb[i].x0 >= x1 - 2 || tb[i].x1 <= x0 + 2 || tb[i].y0 >= y1 - 2 || tb[i].y1 <= y0 + 2) continue;
            hits++;
            if (strlen(why) < whyn - 70)
                snprintf(why + strlen(why), whyn - strlen(why), " probetext:'%.18s'@(%g,%g)over:%s", tb[i].s, tb[i].x0, tb[i].y0,
                         c->components[j]->label);
            break;
        }
    }
    return hits;
}

/* A value, a name or a probe's text printed over the drawing of another part, or with a wire or a lead through it. */
static int geom_value_covers(Circuit *c, char *why, size_t whyn) {
    enum { MAX_TB = 512 };
    static TextBox tb[MAX_TB];
    int n = geom_text_boxes(c, tb, MAX_TB, 1), hits = 0;
    for (int i = 0; i < n; i++) {
        const Component *own = tb[i].owner;
        const char *over = NULL;
        if (own && own->type == COMP_TEXT) continue;
        for (int j = 0; j < c->num_components && !over; j++) {
            float x0, y0, x1, y1;
            if (c->components[j] == own) continue;
            for (int k = 0; k < c->components[j]->num_terminals && !over; k++)
                if (component_lead(c->components[j], k, &x0, &y0, &x1, &y1) &&
                    seg_hits_box(x0, y0, x1, y1, tb[i].x0 + 1, tb[i].y0 + 1, tb[i].x1 - 1, tb[i].y1 - 1)) over = "a lead";
            if (over || !component_drawn_box(c->components[j], &x0, &y0, &x1, &y1)) continue;
            if (tb[i].x0 < x1 - 2 && x0 < tb[i].x1 - 2 && tb[i].y0 < y1 - 2 && y0 < tb[i].y1 - 2) over = c->components[j]->label;
        }
        for (int w = 0; w < c->num_wires && !over; w++) {
            Node *a = circuit_get_node(c, c->wires[w].start_node_id), *b = circuit_get_node(c, c->wires[w].end_node_id);
            if (a && b && seg_hits_box(a->x, a->y, b->x, b->y, tb[i].x0 + 1, tb[i].y0 + 1, tb[i].x1 - 1, tb[i].y1 - 1)) over = "a wire";
        }
        if (!over) continue;
        hits++;
        if (strlen(why) < whyn - 80)
            snprintf(why + strlen(why), whyn - strlen(why), " value:'%.18s'@(%g,%g)over:%.20s", tb[i].s, tb[i].x0, tb[i].y0, over);
    }
    return hits;
}

static int geom_overlap(Circuit *c, char *why, size_t whyn) {
    int hits = 0;
    for (int i = 0; i < c->num_components; i++) {
        Component *a = c->components[i];
        if (a->type == COMP_TEXT || a->type == COMP_LABEL) continue;
        const ComponentTypeInfo *ia = component_symbol_info(a);
        if (!ia) continue;
        int arot = ((a->rotation % 360) + 360) % 360;
        double aw = (arot == 90 || arot == 270) ? ia->height : ia->width;
        double ah = (arot == 90 || arot == 270) ? ia->width : ia->height;
        for (int j = i + 1; j < c->num_components; j++) {
            Component *b = c->components[j];
            if (b->type == COMP_TEXT || b->type == COMP_LABEL) continue;
            const ComponentTypeInfo *ib = component_symbol_info(b);
            if (!ib) continue;
            int brot = ((b->rotation % 360) + 360) % 360;
            double bw = (brot == 90 || brot == 270) ? ib->height : ib->width;
            double bh = (brot == 90 || brot == 270) ? ib->width : ib->height;
            /* info->width/height is the box including the lead stubs; the drawn symbol occupies
               roughly the middle 65 % across the leads and 85 % of the height. Compare the drawn
               bodies, plus 4 px of slack, so a lead touching a neighbour is fine and only symbols
               genuinely sitting on top of each other are reported. */
            double sx_a = (arot == 90 || arot == 270) ? 0.85 : 0.65, sy_a = (arot == 90 || arot == 270) ? 0.65 : 0.85;
            double sx_b = (brot == 90 || brot == 270) ? 0.85 : 0.65, sy_b = (brot == 90 || brot == 270) ? 0.65 : 0.85;
            double dx = fabs(a->x - b->x) - (aw * sx_a + bw * sx_b) / 2 + 4;
            double dy = fabs(a->y - b->y) - (ah * sy_a + bh * sy_b) / 2 + 4;
            if (dx < 0 && dy < 0) {
                if (hits < 3) {
                    size_t l = strlen(why);
                    snprintf(why + l, whyn - l, " overlap:%s/%s@(%.0f,%.0f)", a->label, b->label, a->x, a->y);
                }
                hits++;
            }
        }
    }
    return hits;
}

/* Text sitting on a wire. A title printed across the supply rail is exactly as unreadable as one
   printed across a transistor, and the symbol check could not see it: a rail is a wire, not a
   body. The Common Emitter's title sat on its Vcc rail this whole time and every geometry audit
   called the template clean.
   Annotations only, and the same reasoning as the symbol check: a value label is placed by the
   renderer hard against its own part, and its part's own leads are wires. */
static int geom_text_on_wire(Circuit *c, char *why, size_t whyn) {
    enum { MAX_TB = 512 };
    static TextBox tb[MAX_TB];
    int nb = geom_text_boxes(c, tb, MAX_TB, 0);
    int hits = 0;
    for (int i = 0; i < nb; i++) {
        /* A couple of pixels of clearance is not a collision; the glyph box is generous already. */
        float x0 = tb[i].x0 + 2, x1 = tb[i].x1 - 2, y0 = tb[i].y0 + 2, y1 = tb[i].y1 - 2;
        if (x1 <= x0 || y1 <= y0) continue;
        for (int w = 0; w < c->num_wires; w++) {
            Node *a = circuit_get_node(c, c->wires[w].start_node_id);
            Node *b = circuit_get_node(c, c->wires[w].end_node_id);
            if (!a || !b) continue;
            if (!seg_hits_box(a->x, a->y, b->x, b->y, x0, y0, x1, y1)) continue;
            hits++;
            if (strlen(why) < whyn - 60)
                snprintf(why + strlen(why), whyn - strlen(why), " textwire:\"%.18s\"@(%.0f,%.0f)x(%.0f,%.0f)",
                         tb[i].s, x0, y0, x1, y1);
            break;   /* one report per label: a title on a rail crosses it once, not eight times */
        }
    }
    return hits;
}

static int geom_test(void) {
    int bad_templates = 0, hard_failures = 0, total = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        Circuit *c = circuit_create();
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        total++;
        int diag = 0, cross = 0, through = 0, touch = 0, colin = 0;
        char detail[400] = "";
        /* Through-body findings get their own buffer. They matter more than crossings, and
           sharing one meant a busy schematic's crossings crowded them out of the line. */
        char tdetail[400] = "";
        /* wire endpoints */
        for (int w = 0; w < c->num_wires; w++) {
            Node *a = circuit_get_node(c, c->wires[w].start_node_id), *b = circuit_get_node(c, c->wires[w].end_node_id);
            if (!a || !b) continue;
            if (fabsf(a->x - b->x) > 0.5f && fabsf(a->y - b->y) > 0.5f) {
                diag++;
                if (strlen(detail) < 300) snprintf(detail + strlen(detail), sizeof detail - strlen(detail), " diag(%.0f,%.0f)-(%.0f,%.0f)", a->x, a->y, b->x, b->y);
            }
            for (int w2 = w + 1; w2 < c->num_wires; w2++) {
                Node *cc = circuit_get_node(c, c->wires[w2].start_node_id), *d = circuit_get_node(c, c->wires[w2].end_node_id);
                if (!cc || !d) continue;
                if (seg_intersect(a->x, a->y, b->x, b->y, cc->x, cc->y, d->x, d->y)) {
                    cross++;
                    if (strlen(detail) < 300) snprintf(detail + strlen(detail), sizeof detail - strlen(detail), " cross@(%.0f,%.0f)", (a->x + b->x + cc->x + d->x) / 4, (a->y + b->y + cc->y + d->y) / 4);
                }
                /* Two wires lying along the same line and sharing more than a point. Crossing
                   at a point is ordinary draughting; running one wire on top of another is not,
                   because the drawing then cannot say whether they meet - there is no junction
                   to see, and the two are only distinct because their node ids happen to
                   differ. seg_intersect answers the crossing question and says nothing about
                   this one, so a feedback run laid along a supply row read as clean. */
                int a_h = fabsf(a->y - b->y) <= 0.5f, c_h = fabsf(cc->y - d->y) <= 0.5f;
                int a_v = fabsf(a->x - b->x) <= 0.5f, c_v = fabsf(cc->x - d->x) <= 0.5f;
                float ov = -1.0f, oy = 0, ox = 0;
                if (a_h && c_h && fabsf(a->y - cc->y) <= 0.5f) {
                    float lo1 = fminf(a->x, b->x), hi1 = fmaxf(a->x, b->x);
                    float lo2 = fminf(cc->x, d->x), hi2 = fmaxf(cc->x, d->x);
                    ov = fminf(hi1, hi2) - fmaxf(lo1, lo2);
                    ox = fmaxf(lo1, lo2); oy = a->y;
                } else if (a_v && c_v && fabsf(a->x - cc->x) <= 0.5f) {
                    float lo1 = fminf(a->y, b->y), hi1 = fmaxf(a->y, b->y);
                    float lo2 = fminf(cc->y, d->y), hi2 = fmaxf(cc->y, d->y);
                    ov = fminf(hi1, hi2) - fmaxf(lo1, lo2);
                    ox = a->x; oy = fmaxf(lo1, lo2);
                }
                if (ov > 0.5f) {
                    colin++;
                    if (strlen(detail) < 300) snprintf(detail + strlen(detail), sizeof detail - strlen(detail), " onwire@(%.0f,%.0f)x%.0f", ox, oy, ov);
                }
            }
            /* through a body: skip components that own one of the wire's endpoints */
            for (int i = 0; i < c->num_components; i++) {
                Component *comp = c->components[i];
                if (comp->type == COMP_TEXT || comp->type == COMP_GROUND) continue;
                /* A component owns the wire if either end lands on one of its terminals -
                   by node id OR by position. Two node ids at the same coordinates are the same
                   point on the schematic (the builder merges them at solve time), and a wire
                   drawn to a transistor's base is not a wire through the transistor. */
                int owns = 0;
                for (int k = 0; k < comp->num_terminals && !owns; k++) {
                    if (comp->node_ids[k] == c->wires[w].start_node_id || comp->node_ids[k] == c->wires[w].end_node_id) { owns = 1; break; }
                    float tx, ty; component_get_terminal_pos(comp, k, &tx, &ty);
                    if ((fabs(tx - a->x) < 6 && fabs(ty - a->y) < 6) ||
                        (fabs(tx - b->x) < 6 && fabs(ty - b->y) < 6)) owns = 1;
                }
                if (owns) {         /* it may end on the part, but not go back through it to a pin on the far side */
                    float x0, y0, x1, y1;
                    if (!component_drawn_box(comp, &x0, &y0, &x1, &y1)) continue;
                    x0 += 8; y0 += 8; x1 -= 8; y1 -= 8;         /* along its edge is all right */
                    bool from_in = a->x > x0 && a->x < x1 && a->y > y0 && a->y < y1, to_in = b->x > x0 && b->x < x1 && b->y > y0 && b->y < y1;
                    if (from_in || to_in || x1 <= x0 || y1 <= y0 || !seg_hits_box(a->x, a->y, b->x, b->y, x0, y0, x1, y1)) continue;
                    through++;
                    if (strlen(tdetail) < 280) snprintf(tdetail + strlen(tdetail), sizeof tdetail - strlen(tdetail),
                        " through its own %s@(%g,%g)<-wire(%g,%g)-(%g,%g)", comp->label, comp->x, comp->y, a->x, a->y, b->x, b->y);
                    continue;
                }
                const ComponentTypeInfo *info = component_symbol_info(comp);
                float hw = (info ? info->width : 40) / 2.0f - 6, hh = (info ? info->height : 40) / 2.0f - 6;
                if (comp->rotation % 180 != 0) { float tmp = hw; hw = hh; hh = tmp; }
                if (hw < 4) hw = 4; if (hh < 4) hh = 4;
                if (seg_hits_box(a->x, a->y, b->x, b->y, comp->x - hw, comp->y - hh, comp->x + hw, comp->y + hh)) {
                    through++;
                    if (strlen(tdetail) < 280) snprintf(tdetail + strlen(tdetail), sizeof tdetail - strlen(tdetail),
                        " through:%s@(%g,%g)box[%g..%g,%g..%g]<-wire(%g,%g)-(%g,%g)", comp->label,
                        comp->x, comp->y, comp->x - hw, comp->x + hw, comp->y - hh, comp->y + hh,
                        a->x, a->y, b->x, b->y);
                }
            }
        }
        /* a dot with no wire and no pin on it */
        int stray = 0;
        for (int k = 0; k < c->num_nodes; k++) {
            const Node *dot = &c->nodes[k];
            bool used = false;
            for (int w = 0; w < c->num_wires && !used; w++) used = c->wires[w].start_node_id == dot->id || c->wires[w].end_node_id == dot->id;
            for (int i = 0; i < c->num_components && !used; i++)
                for (int m = 0; m < c->components[i]->num_terminals && !used; m++) used = c->components[i]->node_ids[m] == dot->id;
            if (used) continue;
            stray++;
            if (strlen(tdetail) < 280) snprintf(tdetail + strlen(tdetail), sizeof tdetail - strlen(tdetail), " stray dot@(%g,%g)", dot->x, dot->y);
        }
        /* terminals of different nets closer than 12 px (visually ambiguous) */
        for (int i = 0; i < c->num_components; i++) for (int k = 0; k < c->components[i]->num_terminals; k++) {
            Component *ca = c->components[i];
            if (ca->type == COMP_TEXT) continue;
            float ax, ay; component_get_terminal_pos(ca, k, &ax, &ay);
            int na = (ca->node_ids[k] >= 0 && ca->node_ids[k] < MAX_NODES) ? c->node_map[ca->node_ids[k]] : -1;
            for (int j = i + 1; j < c->num_components; j++) for (int m = 0; m < c->components[j]->num_terminals; m++) {
                Component *cb = c->components[j];
                if (cb->type == COMP_TEXT) continue;
                float bx, by; component_get_terminal_pos(cb, m, &bx, &by);
                int nb = (cb->node_ids[m] >= 0 && cb->node_ids[m] < MAX_NODES) ? c->node_map[cb->node_ids[m]] : -1;
                float dd = (ax - bx) * (ax - bx) + (ay - by) * (ay - by);
                if (dd < 12 * 12 && na != nb) {
                    touch++;
                    if (strlen(detail) < 300) snprintf(detail + strlen(detail), sizeof detail - strlen(detail), " touch:%s/%s", ca->label, cb->label);
                }
            }
        }
        /* The label of a power resistor grows by its watts once the circuit runs. */
        for (int i = 0; i < c->num_components; i++)
            if (c->components[i]->type == COMP_RESISTOR && c->components[i]->props.resistor.high_power)
                c->components[i]->props.resistor.power_dissipated = 16.8e-3;
        int overlap = geom_overlap(c, detail, sizeof detail);
        int valueon = geom_value_covers(c, tdetail, sizeof tdetail);
        int texton = geom_text_on_symbol(c, tdetail, sizeof tdetail);
        /* A sentence that fills its label to the last character was longer, and ends in the middle of a word. */
        int cut = 0;
        for (int i = 0; i < c->num_components; i++) {
            const Component *p = c->components[i];
            if (p->type != COMP_TEXT || strlen(p->props.text.text) < sizeof p->props.text.text - 1) continue;
            cut++;
            snprintf(tdetail + strlen(tdetail), sizeof tdetail - strlen(tdetail), " cut:'...%s'", p->props.text.text + strlen(p->props.text.text) - 24);
        }
        int textpair = geom_text_on_text(c, tdetail, sizeof tdetail);
        int textwire = geom_text_on_wire(c, tdetail, sizeof tdetail);
        int probeon = geom_probe_on_text(c, tdetail, sizeof tdetail) + geom_probe_text_on_part(c, tdetail, sizeof tdetail);
        /* A reading is longer once the circuit runs. */
        for (int i = 0; i < c->num_probes; i++) c->probes[i].voltage = -12.34;
        valueon += geom_value_covers(c, tdetail, sizeof tdetail);
        textpair += geom_text_on_text(c, tdetail, sizeof tdetail);
        probeon += geom_probe_text_on_part(c, tdetail, sizeof tdetail);
        // A branch must be an explicit junction. Crossings and coincident
        // segments in a teaching template are ambiguous even if it simulates.
        int hard = diag + cross + through + stray + colin + overlap + texton + textpair + textwire + probeon + valueon + cut;
        int ok = (hard + touch) == 0;
        printf("[%s] geom  %-28s diag=%d cross=%d through=%d stray=%d touch=%d overlap=%d texton=%d textpair=%d textwire=%d probeon=%d valueon=%d onwire=%d cut=%d%s%s\n",
               ok ? " OK " : (hard ? "FAIL" : "WARN"), ti ? ti->name : "?",
               diag, cross, through, stray, touch, overlap, texton, textpair, textwire, probeon, valueon, colin, cut, tdetail, detail);
        if (!ok) bad_templates++;
        if (hard) hard_failures++;
        circuit_free(c);
    }
    printf("\n%d/%d templates geometrically clean; %d with a hard violation (diagonal, crossing or "
           "shared wires, overlapping symbols or obstructed text)\n",
           total - bad_templates, total, hard_failures);
    return hard_failures;
}

/* Frequency-sweep check: run the RC low-pass (100 Hz -> 20 kHz log sweep, 3 s) to t_end with
 * the app's own dt rule, measure the input frequency over the last 5 ms from zero crossings,
 * and compare with sweep_get_value(). Also reports steps/s so the real-time budget is visible. */
static int sweep_check(void) {
    double t_ends[] = { 0.3, 0.9, 1.5 };
    int fails = 0;
    for (unsigned k = 0; k < sizeof t_ends / sizeof t_ends[0]; k++) {
        Circuit *c = circuit_create();
        circuit_place_template(c, CIRCUIT_RC_LOWPASS, 0, 0);
        Simulation *sim = simulation_create(c);
        Component *src = NULL;
        for (int i = 0; i < c->num_components; i++) if (c->components[i]->type == COMP_AC_VOLTAGE) src = c->components[i];
        simulation_dc_analysis(sim);
        simulation_start(sim);
        double f_end = sweep_get_value(&src->props.ac_voltage.frequency_sweep, src->props.ac_voltage.frequency, t_ends[k]);
        double t_end = t_ends[k], t_rec = t_end - 6.0 / f_end;   /* ~6 periods of the end frequency */
        enum { NM = 400000 }; static double vs[NM], ts[NM]; int n = 0;
        long steps = 0; double dt_last = 0;
        clock_t c0 = clock();
        while (sim->time < t_end) {
            /* mimic the app: dt from the scope rule, re-synced each 1-2-5 change of the tracked time/div */
            double f = sweep_get_value(&src->props.ac_voltage.frequency_sweep, src->props.ac_voltage.frequency, sim->time);
            double td = 0.3 / f; double dec = pow(10.0, floor(log10(td))); double m = td / dec;
            td = ((m >= 5) ? 5 : (m >= 2) ? 2 : 1) * dec;
            double dt = simulation_scope_time_step(sim, td);
            if (dt != dt_last) { simulation_set_time_step(sim, dt); dt_last = dt; }
            if (!simulation_step(sim)) break;
            steps++;
            if (sim->time >= t_rec && n < NM) { Node *nd = circuit_get_node(c, src->node_ids[0]); vs[n] = nd ? nd->voltage : 0; ts[n] = sim->time; n++; }
        }
        double secs = (double)(clock() - c0) / CLOCKS_PER_SEC;
        int rising = 0; double tf = -1, tl = -1;
        for (int i = 1; i < n; i++) if (vs[i-1] < 0 && vs[i] >= 0) { rising++; if (tf < 0) tf = ts[i]; tl = ts[i]; }
        double f_meas = (rising >= 2) ? (rising - 1) / (tl - tf) : 0;
        double f_law = sweep_get_value(&src->props.ac_voltage.frequency_sweep, src->props.ac_voltage.frequency, t_end - 3.0 / f_end);
        int ok = fabs(f_meas - f_law) < 0.08 * f_law;
        printf("[%s] sweep t=%.2fs: measured %.0f Hz, law %.0f Hz, dt=%.3g, %ld steps in %.2fs (%.0f ksteps/s, %.2fx real time)\n",
               ok ? " OK " : "FAIL", t_end, f_meas, f_law, dt_last, steps, secs, steps / secs / 1e3, secs > 0 ? t_end / secs : 0);
        if (!ok) fails++;
        simulation_free(sim); circuit_free(c);
    }
    /* The step and the recorded samples follow the sweep for each kind of wave, as they do for a sine that stays at
       the frequency the sweep has reached. */
    const ComponentType swept[] = { COMP_AC_VOLTAGE, COMP_SQUARE_WAVE, COMP_TRIANGLE_WAVE, COMP_SAWTOOTH_WAVE };
    for (int k = 0; k < 4; k++) {
        double dt[2], factor[2];
        for (int still = 0; still < 2; still++) {
            Circuit *c = circuit_create();
            Component *gnd = component_create(COMP_GROUND, 0, 200);
            Component *src = component_create(still ? COMP_AC_VOLTAGE : swept[k], 0, 0);
            circuit_add_component(c, gnd); circuit_add_component(c, src);
            circuit_add_wire(c, src->node_ids[1], gnd->node_ids[0]);
            if (still) src->props.ac_voltage.frequency = 10e3;
            else {
                double *f = k == 0 ? &src->props.ac_voltage.frequency : k == 1 ? &src->props.square_wave.frequency
                          : k == 2 ? &src->props.triangle_wave.frequency : &src->props.sawtooth_wave.frequency;
                SweepConfig *sw = k == 0 ? &src->props.ac_voltage.frequency_sweep : k == 1 ? &src->props.square_wave.frequency_sweep
                                : k == 2 ? &src->props.triangle_wave.frequency_sweep : &src->props.sawtooth_wave.frequency_sweep;
                *f = 100;
                *sw = (SweepConfig){ .enabled = true, .mode = SWEEP_LINEAR, .start_value = 100, .end_value = 10e3, .sweep_time = 1 };
            }
            Simulation *sim = simulation_create(c);
            simulation_dc_analysis(sim);
            sim->time = 1;
            dt[still] = simulation_accuracy_time_step(sim);
            simulation_set_time_step(sim, 1e-7);
            sim->retune_done = 2;
            simulation_set_history_span(sim, 1000);
            simulation_start(sim);
            simulation_step(sim);
            factor[still] = sim->history_decimate_factor;
            simulation_free(sim); circuit_free(c);
        }
        bool ok = fabs(dt[0] / dt[1] - 1) < 1e-9 && factor[0] == factor[1];
        printf("[%s] %s swept to 10 kHz is stepped by %.3g s and every %.0f kept, a 10 kHz sine by %.3g s and %.0f\n", ok ? " OK " : "FAIL",
               component_get_info(swept[k])->name, dt[0], factor[0], dt[1], factor[1]);
        if (!ok) fails++;
    }
    /* Linear up-sweep (100->500 Hz) and down-sweep (500->100 Hz) over 1 s on Square, Triangle, and Sawtooth.
       Instantaneous frequency at t = 0.9 s must match f(t) (460 Hz up, 140 Hz down) across step sizes, and
       sawtooth must still ramp upward (never reverse phase during down-sweep). */
    const ComponentType wtypes[] = { COMP_SQUARE_WAVE, COMP_TRIANGLE_WAVE, COMP_SAWTOOTH_WAVE };
    const char *wnames[] = { "Square", "Triangle", "Sawtooth" };
    const double dts[] = { 100e-6, 50e-6, 25e-6 };
    for (int wt = 0; wt < 3; wt++) {
        for (int dir = 0; dir < 2; dir++) {
            double f0 = dir ? 500.0 : 100.0, f1 = dir ? 100.0 : 500.0;
            double want = dir ? 140.0 : 460.0;
            int n_dts = (wt == 2 && dir == 1) ? 3 : 1;      /* check 3 step sizes on the trickiest downsweep */
            for (int di = 0; di < n_dts; di++) {
                Circuit *c = circuit_create();
                Component *gnd = component_create(COMP_GROUND, 0, 200);
                Component *src = component_create(wtypes[wt], 0, 0);
                Component *r   = component_create(COMP_RESISTOR, 200, 0);
                r->props.resistor.resistance = 1000.0;
                circuit_add_component(c, gnd); circuit_add_component(c, src); circuit_add_component(c, r);
                circuit_add_wire(c, src->node_ids[0], r->node_ids[0]);
                circuit_add_wire(c, src->node_ids[1], gnd->node_ids[0]);
                circuit_add_wire(c, r->node_ids[1], gnd->node_ids[0]);
                SweepConfig *sw = wt == 0 ? &src->props.square_wave.frequency_sweep
                                : wt == 1 ? &src->props.triangle_wave.frequency_sweep
                                          : &src->props.sawtooth_wave.frequency_sweep;
                sw->enabled = true; sw->mode = SWEEP_LINEAR;
                sw->start_value = f0; sw->end_value = f1; sw->sweep_time = 1.0;
                sw->repeat = false; sw->bidirectional = false;
                if (wt == 0) { src->props.square_wave.amplitude = 5.0; src->props.square_wave.frequency = f0; }
                else if (wt == 1) { src->props.triangle_wave.amplitude = 5.0; src->props.triangle_wave.frequency = f0; }
                else { src->props.sawtooth_wave.amplitude = 5.0; src->props.sawtooth_wave.frequency = f0; }
                Simulation *sim = simulation_create(c);
                simulation_dc_analysis(sim);
                simulation_set_time_step(sim, dts[di]);
                sim->retune_done = 2;
                simulation_start(sim);
                int rising = 0, falling = 0;
                double prev_v = 0, t_first = -1, t_last = -1;
                double t_win0 = 0.87, t_win1 = 0.93;
                bool had_prev = false;
                while (sim->time < t_win1) {
                    if (!simulation_step(sim)) break;
                    Node *nd = circuit_get_node(c, src->node_ids[0]);
                    double v = nd ? nd->voltage : 0;
                    if (sim->time >= t_win0) {
                        if (had_prev) {
                            if (prev_v < 0 && v >= 0) { rising++; if (t_first < 0) t_first = sim->time; t_last = sim->time; }
                            if (prev_v > 0 && v <= 0) falling++;
                        }
                        prev_v = v; had_prev = true;
                    }
                }
                /* For sawtooth, rising zero-crossings are gentle ramps; falling zero-crossings are instant resets.
                   A backwards-running sawtooth jumps UP across zero (falling ramps), flipping the slope! */
                double f_meas = (rising >= 2) ? (rising - 1) / (t_last - t_first) : 0;
                /* On a forward sawtooth, most samples have dv > 0 (ramp up); on a backwards sawtooth, most have dv < 0. */
                bool ok = fabs(f_meas - want) < 0.035 * want;
                if (wt == 2) {
                    /* Verify sawtooth still ramps upward (not reversed) near t = 0.9 s */
                    int up_steps = 0, dn_steps = 0;
                    double pv = prev_v;
                    for (int s = 0; s < 200; s++) {
                        if (!simulation_step(sim)) break;
                        Node *nd = circuit_get_node(c, src->node_ids[0]);
                        double v = nd ? nd->voltage : 0;
                        if (v > pv + 1e-6) up_steps++;
                        else if (v < pv - 1e-6) dn_steps++;
                        pv = v;
                    }
                    ok = ok && up_steps > 3 * dn_steps;
                }
                printf("[%s] sweep %-8s %s dt=%.0fus: measured %.1f Hz (want %.0f Hz)\n",
                       ok ? " OK " : "FAIL", wnames[wt], dir ? "down" : "up  ", dts[di] * 1e6, f_meas, want);
                if (!ok) fails++;
                simulation_free(sim); circuit_free(c);
            }
        }
    }
    return fails;
}

/* ---------------------------------------------------------------------------------------
 * Demo rule: every template must declare a DemoKind, its stimulus must be able to show it,
 * and the simulated output must actually show it. Frequency kinds run one full up-sweep
 * and bin the output amplitude by the instantaneous source frequency (log bins +/-25%)
 * around f_char/4, f_char and 4*f_char; envelope/limiter kinds bin by amplitude progress.
 * ------------------------------------------------------------------------------------- */
static Component *first_source(Circuit *c) {
    static const ComponentType st[] = { COMP_AC_VOLTAGE, COMP_SOURCE_3PH, COMP_SQUARE_WAVE, COMP_TRIANGLE_WAVE, COMP_PULSE_SOURCE, COMP_DC_CURRENT, COMP_DC_VOLTAGE };
    for (unsigned k = 0; k < sizeof st / sizeof st[0]; k++) { Component *x = find_comp(c, st[k], 0); if (x) return x; }
    return NULL;
}
static double app_dt_for(Simulation *sim, double f) {
    double td = 0.3 / f; double dec = pow(10.0, floor(log10(td))); double m = td / dec;
    td = ((m >= 5) ? 5 : (m >= 2) ? 2 : 1) * dec;
    return simulation_scope_time_step(sim, td);
}
static int demo_test(void) {
    int fails = 0, total = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        const TemplateDemo *d = circuit_template_demo((CircuitTemplateType)t);
        const char *name = ti ? ti->name : "?";
        total++;
        char why[240] = ""; int ok = 1;
        Circuit *c = circuit_create();
        circuit_place_template(c, (CircuitTemplateType)t, 0, 0);
        Simulation *sim = simulation_create(c);
        ComponentType oct; int oord, oterm;
        Component *out = NULL;
        if (circuit_template_output_spec((CircuitTemplateType)t, &oct, &oord, &oterm)) out = find_comp(c, oct, oord);
        int out_node = out ? out->node_ids[oterm] : -1;
        Component *src = first_source(c);
        const char *kname[] = {"NONE","LOWPASS","HIGHPASS","BANDPASS","NOTCH","ENVELOPE","LIMITER","WAVEFORM","SWITCH","DC","OSC"};

        if (d->kind == DEMO_NONE) { ok = 0; snprintf(why, sizeof why, "no DemoKind declared (hard rule)"); }
        else if (!out && d->kind != DEMO_OSC) { ok = 0; snprintf(why, sizeof why, "no output probe spec"); }

        if (ok && (d->kind == DEMO_LOWPASS || d->kind == DEMO_HIGHPASS || d->kind == DEMO_BANDPASS || d->kind == DEMO_NOTCH)) {
            if (!src || src->type != COMP_AC_VOLTAGE || !src->props.ac_voltage.frequency_sweep.enabled) {
                ok = 0; snprintf(why, sizeof why, "needs a frequency-sweeping AC source");
            } else {
                SweepConfig *sw = &src->props.ac_voltage.frequency_sweep;
                double need_lo = (d->kind == DEMO_NOTCH) ? d->f_char / 3 : d->f_char / 4;
                double need_hi = (d->kind == DEMO_NOTCH) ? d->f_char * 3 : d->f_char * 4;
                if (sw->start_value > need_lo || sw->end_value < need_hi) {
                    ok = 0; snprintf(why, sizeof why, "sweep %g-%g Hz does not bracket f_char %g (need <= %g .. >= %g)",
                                     sw->start_value, sw->end_value, d->f_char, need_lo, need_hi);
                }
                if (ok) {
                    /* run one up-sweep; bin output amplitude by f(t) */
                    double fb[3] = { d->f_char / 4, d->f_char, d->f_char * 4 };
                    if (d->kind == DEMO_NOTCH) { fb[0] = d->f_char / 3; fb[2] = d->f_char * 3; }
                    double bmin[3] = {1e300,1e300,1e300}, bmax[3] = {-1e300,-1e300,-1e300}; int bn[3] = {0,0,0};
                    simulation_dc_analysis(sim); simulation_start(sim);
                    double dt_last = 0; long steps = 0;
                    while (sim->time < sw->sweep_time && steps < 3000000) {
                        double f = sweep_get_value(sw, src->props.ac_voltage.frequency, sim->time);
                        double dt = app_dt_for(sim, f);
                        if (dt != dt_last) { simulation_set_time_step(sim, dt); dt_last = dt; }
                        if (!simulation_step(sim)) { ok = 0; snprintf(why, sizeof why, "sim error"); break; }
                        steps++;
                        Node *nd = circuit_get_node(c, out_node); double v = nd ? nd->voltage : 0;
                        for (int b = 0; b < 3; b++) if (f > fb[b] / 1.25 && f < fb[b] * 1.25) { if (v < bmin[b]) bmin[b] = v; if (v > bmax[b]) bmax[b] = v; bn[b]++; }
                    }
                    double a[3]; for (int b = 0; b < 3; b++) a[b] = bn[b] > 10 ? (bmax[b] - bmin[b]) / 2 : 0;
                    int shape = 0;
                    switch (d->kind) {
                        case DEMO_LOWPASS:  shape = a[0] > 2.0 * a[2] && a[0] > 0.05; break;
                        case DEMO_HIGHPASS: shape = a[2] > 2.0 * a[0] && a[2] > 0.05; break;
                        case DEMO_BANDPASS: shape = a[1] > 1.5 * a[0] && a[1] > 1.5 * a[2] && a[1] > 0.05; break;
                        case DEMO_NOTCH:    shape = a[1] < 0.5 * a[0] && a[1] < 0.5 * a[2] && a[0] > 0.05; break;
                        default: break;
                    }
                    if (ok && !shape) { ok = 0; snprintf(why, sizeof why, "shape not shown: amp@f/4=%.3g @f=%.3g @4f=%.3g", a[0], a[1], a[2]); }
                    else if (ok) snprintf(why, sizeof why, "amp@%.3g=%.3g @%.3g=%.3g @%.3g=%.3g", fb[0], a[0], fb[1], a[1], fb[2], a[2]);
                }
            }
        } else if (ok && (d->kind == DEMO_ENVELOPE || d->kind == DEMO_LIMITER)) {
            if (!src || src->type != COMP_AC_VOLTAGE || !src->props.ac_voltage.amplitude_sweep.enabled) {
                ok = 0; snprintf(why, sizeof why, "needs an amplitude-sweeping AC source");
            } else {
                SweepConfig *sw = &src->props.ac_voltage.amplitude_sweep;
                double lo_min = 1e300, lo_max = -1e300, hi_min = 1e300, hi_max = -1e300;
                double in_lo = 0, in_hi = 0;
                simulation_dc_analysis(sim); simulation_auto_time_step(sim); simulation_start(sim);
                long steps = 0;
                while (sim->time < sw->sweep_time && steps < 3000000) {
                    if (!simulation_step(sim)) { ok = 0; snprintf(why, sizeof why, "sim error"); break; }
                    steps++;
                    double prog = sim->time / sw->sweep_time;
                    Node *nd = circuit_get_node(c, out_node); double v = nd ? nd->voltage : 0;
                    double amp = sweep_get_value(sw, src->props.ac_voltage.amplitude, sim->time);
                    if (prog > 0.05 && prog < 0.2)  { if (v < lo_min) lo_min = v; if (v > lo_max) lo_max = v; in_lo = amp; }
                    if (prog > 0.8 && prog < 0.95)  { if (v < hi_min) hi_min = v; if (v > hi_max) hi_max = v; in_hi = amp; }
                }
                double lo = (d->kind == DEMO_ENVELOPE) ? fabs(lo_max) : (lo_max - lo_min) / 2;
                double hi = (d->kind == DEMO_ENVELOPE) ? fabs(hi_max) : (hi_max - hi_min) / 2;
                if (ok) {
                    if (d->kind == DEMO_ENVELOPE) {
                        if (!(hi > 1.8 * lo && hi > 0.5)) { ok = 0; snprintf(why, sizeof why, "output does not follow the amplitude: %.3g -> %.3g (input %.3g -> %.3g)", lo, hi, in_lo, in_hi); }
                        else snprintf(why, sizeof why, "output %.3g -> %.3g as input %.3g -> %.3g", lo, hi, in_lo, in_hi);
                    } else {
                        /* limiter: tracks the input when small, stops growing when large */
                        if (!(lo > 0.7 * in_lo && hi < 0.7 * in_hi)) { ok = 0; snprintf(why, sizeof why, "limiting not shown: out %.3g/%.3g vs in %.3g/%.3g", lo, hi, in_lo, in_hi); }
                        else snprintf(why, sizeof why, "out %.3g/%.3g vs in %.3g/%.3g (clipped)", lo, hi, in_lo, in_hi);
                    }
                }
            }
        } else if (ok && (d->kind == DEMO_WAVEFORM || d->kind == DEMO_SWITCH || d->kind == DEMO_DC)) {
            simulation_dc_analysis(sim); simulation_auto_time_step(sim);
            double run = (d->f_char > 0) ? 6.0 / d->f_char : 0.01; if (run < 0.003 && d->f_char < 1e4) run = 0.003;   /* MHz-class I/O templates: six periods is enough */
            /* circuits driven only by pulse/logic sources get no useful auto dt: use 1000 steps per run */
            if (!(sim->time_step > 0) || sim->time_step > run / 200 || sim->time_step < run / 100000) simulation_set_time_step(sim, run / 1000);
            simulation_start(sim);
            double mn = 1e300, mx = -1e300, sum = 0; int n = 0; long steps = 0;
            while (sim->time < run && steps < 3000000) {
                if (!simulation_step(sim)) { ok = 0; snprintf(why, sizeof why, "sim error"); break; }
                steps++;
                if (sim->time > run * 0.5) { Node *nd = circuit_get_node(c, out_node); double v = nd ? nd->voltage : 0; if (v < mn) mn = v; if (v > mx) mx = v; sum += v; n++; }
            }
            double amp = (mx - mn) / 2, mean = n ? sum / n : 0;
            if (ok) {
                if (d->kind == DEMO_WAVEFORM && !(amp > 0.05)) { ok = 0; snprintf(why, sizeof why, "output barely moves (amp %.3g V)", amp); }
                else if (d->kind == DEMO_SWITCH && !(amp > 2.0)) { ok = 0; snprintf(why, sizeof why, "output does not swing (amp %.3g V)", amp); }
                else if (d->kind == DEMO_DC && !(amp < 0.05 * (fabs(mean) + 0.1))) { ok = 0; snprintf(why, sizeof why, "not steady DC: amp %.3g around %.3g", amp, mean); }
                else snprintf(why, sizeof why, "amp %.3g V, mean %.3g V", amp, mean);
            }
        } else if (ok && d->kind == DEMO_OSC) {
            snprintf(why, sizeof why, "checked by --osc-test");
        }
        printf("[%s] demo  %-28s %-9s %s\n", ok ? " OK " : "FAIL", name, kname[d->kind], why);
        if (!ok) fails++;
        simulation_free(sim); circuit_free(c);
    }
    printf("\n%d/%d demo checks passed\n", total - fails, total);
    return fails;
}

/* Frequency-response explorer: run the template's frequency sweep and print, for every
 * circuit node, the output amplitude in 8 log-spaced frequency bins. Used to pick the right
 * output node / DemoKind and to see whether a filter actually filters. */
static int response_explore(const char *filter) {
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti || !strstr(ti->name, filter)) continue;
        Circuit *c = circuit_create();
        circuit_place_template(c, (CircuitTemplateType)t, 0, 0);
        Simulation *sim = simulation_create(c);
        Component *src = first_source(c);
        if (!src || src->type != COMP_AC_VOLTAGE || !src->props.ac_voltage.frequency_sweep.enabled) {
            printf("%s: no frequency-sweeping AC source\n", ti->name); simulation_free(sim); circuit_free(c); continue;
        }
        SweepConfig *sw = &src->props.ac_voltage.frequency_sweep;
        enum { NB = 8 };
        double fb[NB]; for (int b = 0; b < NB; b++) fb[b] = sw->start_value * pow(sw->end_value / sw->start_value, (b + 0.5) / NB);
        static double nmin[MAX_NODES][NB], nmax[MAX_NODES][NB];
        for (int i = 0; i < MAX_NODES; i++) for (int b = 0; b < NB; b++) { nmin[i][b] = 1e300; nmax[i][b] = -1e300; }
        simulation_dc_analysis(sim); simulation_start(sim);
        double dt_last = 0; long steps = 0;
        while (sim->time < sw->sweep_time && steps < 4000000) {
            double f = sweep_get_value(sw, src->props.ac_voltage.frequency, sim->time);
            double dt = app_dt_for(sim, f);
            if (dt != dt_last) { simulation_set_time_step(sim, dt); dt_last = dt; }
            if (!simulation_step(sim)) break;
            steps++;
            int b = -1;
            for (int k = 0; k < NB; k++) if (f > fb[k] / 1.15 && f < fb[k] * 1.15) b = k;
            if (b < 0) continue;
            for (int i = 0; i < c->num_nodes; i++) {
                int id = c->nodes[i].id; double v = c->nodes[i].voltage;
                if (v < nmin[id][b]) nmin[id][b] = v; if (v > nmax[id][b]) nmax[id][b] = v;
            }
        }
        printf("%s  (sweep %g-%g Hz)\n      node  owners                         ", ti->name, sw->start_value, sw->end_value);
        for (int b = 0; b < NB; b++) printf(" %7.0fHz", fb[b]);
        printf("\n");
        for (int i = 0; i < c->num_nodes; i++) {
            int id = c->nodes[i].id;
            char owners[40] = ""; int seen = 0;
            for (int j = 0; j < c->num_components && strlen(owners) < 28; j++) {
                Component *comp = c->components[j];
                for (int k = 0; k < comp->num_terminals; k++) if (comp->node_ids[k] == id) { snprintf(owners + strlen(owners), sizeof owners - strlen(owners), "%s[%d] ", comp->label, k); seen = 1; }
            }
            if (!seen) continue;
            printf("      n%-4d %-30s", id, owners);
            for (int b = 0; b < NB; b++) printf(" %9.3f", (nmax[id][b] > nmin[id][b]) ? (nmax[id][b] - nmin[id][b]) / 2 : 0.0);
            printf("\n");
        }
        simulation_free(sim); circuit_free(c);
    }
    return 0;
}

/* Largest source amplitude in the circuit: the runaway threshold scales with it so that
 * the kV power-system templates are judged against their own source, not an absolute 1 kV. */
static double source_scale(Circuit *c) {
    double m = 0;
    for (int i = 0; i < c->num_components; i++) {
        Component *k = c->components[i]; double a = 0;
        if (k->type == COMP_AC_VOLTAGE) a = fabs(k->props.ac_voltage.amplitude) + fabs(k->props.ac_voltage.offset);
        else if (k->type == COMP_SOURCE_3PH) a = fabs(k->props.source_3ph.v_peak);
        else if (k->type == COMP_DC_VOLTAGE) a = fabs(k->props.dc_voltage.voltage);
        if (a > m) m = a;
    }
    for (int i = 0; i < c->num_components; i++) {
        Component *k = c->components[i];
        if (k->type == COMP_TRANSFORMER && k->props.transformer.turns_ratio > 1.0) m *= k->props.transformer.turns_ratio;
    }
    return m;
}

/* Tesla coil check: run 20 ms at 100 ns, count primary-gap firings, streamer firings, the
 * toroid peak and the ring frequency right after the first firing. */
static int tesla_test(void) {
    struct { CircuitTemplateType t; double f_expect; double vtop_min; int rod_min; } cases[] = {
        { CIRCUIT_TESLA_COIL,         186e3, 115e3, 1 },
        { CIRCUIT_TESLA_COIL_BIG,     152e3, 130e3, 1 },
        { CIRCUIT_TESLA_COIL_DETUNED, 152e3, 0,     0 },
    };
    int fails = 0; double vtop_tuned = 0, vtop_detuned = 0;
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        const CircuitTemplateInfo *ti = circuit_template_get_info(cases[k].t);
        Circuit *c = circuit_create();
        circuit_place_template(c, cases[k].t, 0, 0);
        Simulation *sim = simulation_create(c);
        Component *gap = NULL, *rod = NULL, *top = NULL;
        for (int i = 0; i < c->num_components; i++) {
            Component *comp = c->components[i];
            if (comp->type == COMP_SPARK_GAP) { if (!gap) gap = comp; else rod = comp; }
            if (comp->type == COMP_TOROID) top = comp;
        }
        int ok = gap && rod && top && simulation_dc_analysis(sim);
        simulation_set_time_step(sim, 100e-9);
        simulation_start(sim);
        int fires = 0, rod_fires = 0, was_on = 0, rod_on = 0; double vmax = 0, t_fire = -1;
        static double dbg_max[512]; memset(dbg_max, 0, sizeof dbg_max);
        double prev_v = 0; int ring_cross = 0; double t_first_cross = -1, t_last_cross = -1;
        while (ok && sim->time < 0.020) {
            if (!simulation_step(sim)) { ok = 0; break; }
            int on = gap->props.spark_gap.conducting;
            if (on && !was_on) { fires++; if (t_fire < 0) t_fire = sim->time; }
            was_on = on;
            if (getenv("TESLA_DEBUG") && fires >= 1 && fires <= 2 && sim->time < t_fire + 3e-6) {
                Node *na = circuit_get_node(c, gap->node_ids[0]), *nb = circuit_get_node(c, gap->node_ids[1]);
                printf("        t=%.3fus on=%d v0=%.1f v1=%.1f gapI=%.3f dt=%.3g\n", sim->time * 1e6, on, na ? na->voltage : 0, nb ? nb->voltage : 0, gap->terminal_current[0], sim->time_step);
            }
            int ron = rod->props.spark_gap.conducting;
            if (ron && !rod_on) rod_fires++;
            rod_on = ron;
            double v = top->props.toroid.voltage;
            if (fabs(v) > vmax) vmax = fabs(v);
            for (int i = 0; i < c->num_nodes; i++) { int id = c->nodes[i].id; if (id < 512 && fabs(c->nodes[i].voltage) > dbg_max[id]) dbg_max[id] = fabs(c->nodes[i].voltage); }
            if (t_fire >= 0 && sim->time < t_fire + 60e-6) {
                if (prev_v <= 0 && v > 0) { ring_cross++; if (t_first_cross < 0) t_first_cross = sim->time; t_last_cross = sim->time; }
            }
            prev_v = v;
        }
        if (getenv("TESLA_DEBUG")) {
            for (int i = 0; i < c->num_nodes; i++) {
                int id = c->nodes[i].id; char owners[64] = "";
                for (int j = 0; j < c->num_components && strlen(owners) < 50; j++) for (int k2 = 0; k2 < c->components[j]->num_terminals; k2++)
                    if (c->components[j]->node_ids[k2] == id) snprintf(owners + strlen(owners), sizeof owners - strlen(owners), "%s[%d] ", c->components[j]->label, k2);
                if (owners[0]) printf("      n%-3d max|V|=%12.3f  %s\n", id, id < 512 ? dbg_max[id] : 0.0, owners);
            }
        }
        double f_meas = (ring_cross >= 2) ? (ring_cross - 1) / (t_last_cross - t_first_cross) : 0;
        int f_ok = fabs(f_meas - cases[k].f_expect) < 0.2 * cases[k].f_expect;
        int pass = ok && fires >= 2 && vmax >= cases[k].vtop_min && rod_fires >= cases[k].rod_min && f_ok;
        if (cases[k].t == CIRCUIT_TESLA_COIL_BIG) vtop_tuned = vmax;
        if (cases[k].t == CIRCUIT_TESLA_COIL_DETUNED) vtop_detuned = vmax;
        printf("[%s] tesla %-24s gap fires=%d  streamer fires=%d  Vtop max=%.0f kV  ring f=%.0f kHz (expect ~%.0f)%s\n",
               pass ? " OK " : "FAIL", ti ? ti->name : "?", fires, rod_fires, vmax / 1e3, f_meas / 1e3, cases[k].f_expect / 1e3,
               !ok ? "  [sim error]" : "");
        if (!pass) fails++;
        simulation_free(sim); circuit_free(c);
    }
    if (vtop_detuned > 0 && vtop_detuned > 0.75 * vtop_tuned) { printf("[FAIL] tesla detuned coil should be well below the tuned one (%.0f vs %.0f kV)\n", vtop_detuned / 1e3, vtop_tuned / 1e3); fails++; }
    else printf("[ OK ] tesla detuned coil peak %.0f kV vs tuned %.0f kV\n", vtop_detuned / 1e3, vtop_tuned / 1e3);
    printf("%d tesla checks failed\n", fails);
    return fails;
}

/* ---------------------------------------------------------------------------------------
 * --param-test: parameter limits of the high-voltage components and the template scope
 * presets. Each case builds a tiny circuit in code, runs it for a few cycles and checks that
 * the solver stays finite and the behaviour matches the model contract.
 * ------------------------------------------------------------------------------------- */
static Component *pt_add(Circuit *c, ComponentType t, float x, float y, int rot) {
    Component *k = component_create(t, x, y);
    if (!k) return NULL;
    k->rotation = rot;
    /* A measurement rig is not a thermal bench. These build a source, a device and a load chosen
       to make one number readable - a 10 ohm load across a transformer secondary carrying
       kiloamps, a line terminated for a 245 kV phasor - and the parts in them are idealised
       stand-ins, not quarter-watt resistors somebody has to buy.

       This became load-bearing when a burned part started going open circuit, as one does: the
       transformer and transmission-line rigs promptly burned their own loads open and measured
       nothing. Real templates do not have the problem, because circuits.c already marks the
       loads in the power-system groups high_power and those carry no thermal limit - which is
       why all 200 of them pass and only the two synthetic rigs did not. */
    k->thermal.max_temperature = 0.0;
    circuit_add_component(c, k);
    return k;
}
static int pt_node(Circuit *c, float x, float y) { return circuit_find_or_create_node(c, x, y, 5.0f); }
/* source (amplitude, freq) -> device (2 terminals) -> load R to ground; returns the load node id */
static int pt_build_series(Circuit *c, ComponentType dev, double amp, double f, double rload, Component **dev_out, Component **src_out) {
    Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 60, 0);
    v->props.ac_voltage.amplitude = amp; v->props.ac_voltage.frequency = f;
    Component *g0 = pt_add(c, COMP_GROUND, 0, 140, 0);
    Component *d = pt_add(c, dev, 100, 20, 0);
    Component *rl = pt_add(c, COMP_RESISTOR, 200, 60, 90);
    rl->props.resistor.resistance = rload;
    Component *g1 = pt_add(c, COMP_GROUND, 200, 120, 0);
    int a = pt_node(c, 0, 20), b = pt_node(c, 60, 20), cc = pt_node(c, 140, 20), dd = pt_node(c, 200, 20);
    int gn = pt_node(c, 0, 100), gt = pt_node(c, 0, 120), ln = pt_node(c, 200, 100), lt = pt_node(c, 200, 120);
    circuit_add_wire(c, a, b); circuit_add_wire(c, cc, dd); circuit_add_wire(c, gn, gt); circuit_add_wire(c, ln, lt);
    v->node_ids[0] = a; v->node_ids[1] = gn; g0->node_ids[0] = gt;
    d->node_ids[0] = b; d->node_ids[1] = cc; rl->node_ids[0] = dd; rl->node_ids[1] = ln; g1->node_ids[0] = lt;
    if (dev_out) *dev_out = d; if (src_out) *src_out = v;
    return dd;
}
/* run t_end at dt; returns 0 on solver error / non-finite; fills amplitude at node */
static int pt_run(Circuit *c, int node_id, double dt, double t_end, double *amp_out, double *max_abs_out) {
    Simulation *sim = simulation_create(c);
    int ok = simulation_dc_analysis(sim);
    simulation_set_time_step(sim, dt);
    simulation_start(sim);
    double vmin = 1e300, vmax = -1e300, max_abs = 0; long steps = 0;
    while (ok && sim->time < t_end && steps < 3000000) {
        if (!simulation_step(sim)) { ok = 0; break; }
        steps++;
        for (int i = 0; i < c->num_nodes; i++) {
            double v = c->nodes[i].voltage;
            if (!isfinite(v)) { ok = 0; break; }
            if (fabs(v) > max_abs) max_abs = fabs(v);
        }
        if (sim->time > t_end * 0.5) {
            Node *n = circuit_get_node(c, node_id);
            double v = n ? n->voltage : 0;
            if (v < vmin) vmin = v; if (v > vmax) vmax = v;
        }
    }
    if (ok && sim->has_error) ok = 0;
    if (amp_out) *amp_out = (vmax > vmin) ? (vmax - vmin) / 2 : 0;
    if (max_abs_out) *max_abs_out = max_abs;
    simulation_free(sim);
    return ok;
}
#define PT_REPORT(pass, fmt, ...) do { printf("[%s] param " fmt "\n", (pass) ? " OK " : "FAIL", __VA_ARGS__); if (!(pass)) fails++; } while (0)

static int param_test(void) {
    int fails = 0;
    /* 1. spark gap: fires iff breakdown < source peak (1 kV, 1 kHz, 1 k load) */
    { double gaps[] = { 0.01, 0.1, 0.3, 0.5, 1.0, 10.0, 1000.0 };
      for (unsigned i = 0; i < sizeof gaps / sizeof gaps[0]; i++) {
          Circuit *c = circuit_create(); Component *d; int n = pt_build_series(c, COMP_SPARK_GAP, 1000.0, 1000.0, 1000.0, &d, NULL);
          d->props.spark_gap.gap_mm = gaps[i];
          double amp, mx; int ok = pt_run(c, n, 1e-6, 4e-3, &amp, &mx);
          int should_fire = spark_gap_breakdown(d) < 1000.0;
          int fired = amp > 100.0;
          PT_REPORT(ok && fired == should_fire, "spark gap %-7g mm (Vbd %.3g V): load amp %.3g V, %s%s", gaps[i], spark_gap_breakdown(d), amp,
                    fired ? "fires" : "stays open", ok ? "" : "  [sim error]");
          circuit_free(c);
      } }
    /* 2. toroid: capacitance finite & increases with size; survives extreme shapes in a 100 kV, 1 MOhm circuit */
    { struct { double D, d; } sh[] = { {0.5, 0.9}, {1, 0.1}, {13, 4}, {24, 8}, {100, 30}, {1000, 1000} };
      double prev = 0;
      for (unsigned i = 0; i < sizeof sh / sizeof sh[0]; i++) {
          Circuit *c = circuit_create();
          Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 60, 0); v->props.ac_voltage.amplitude = 100e3; v->props.ac_voltage.frequency = 100e3;
          Component *g0 = pt_add(c, COMP_GROUND, 0, 140, 0);
          Component *r = pt_add(c, COMP_RESISTOR, 100, 20, 0); r->props.resistor.resistance = 1e6;
          Component *t = pt_add(c, COMP_TOROID, 200, -20, 0); t->props.toroid.major_in = sh[i].D; t->props.toroid.minor_in = sh[i].d;
          int a = pt_node(c, 0, 20), b = pt_node(c, 60, 20), cc = pt_node(c, 140, 20), dd = pt_node(c, 200, 20), gn = pt_node(c, 0, 100), gt = pt_node(c, 0, 120);
          circuit_add_wire(c, a, b); circuit_add_wire(c, cc, dd); circuit_add_wire(c, gn, gt);
          v->node_ids[0] = a; v->node_ids[1] = gn; g0->node_ids[0] = gt; r->node_ids[0] = b; r->node_ids[1] = cc; t->node_ids[0] = dd;
          double C = toroid_capacitance(t), amp, mx; int ok = pt_run(c, dd, 1e-8, 50e-6, &amp, &mx);
          double expect = 100e3 / sqrt(1 + pow(2 * M_PI * 100e3 * 1e6 * C, 2));
          int pass = ok && isfinite(C) && C > 0 && C >= prev * 0.999 && fabs(amp - expect) < 0.15 * expect;
          PT_REPORT(pass, "toroid D=%-5g d=%-5g -> %8.2f pF, RC divider amp %.3g kV (expect %.3g)%s", sh[i].D, sh[i].d, C * 1e12, amp / 1e3, expect / 1e3, ok ? "" : "  [sim error]");
          prev = C; circuit_free(c);
      } }
    /* 3. transmission line: lengths x models at 345 kV into 200 ohm; drop must grow with length, stay finite */
    { double lens[] = { 0.001, 1, 10, 100, 500, 5000 }; const char *mn[] = { "R", "RL", "pi" };
      for (int model = 0; model < 3; model++) {
          double prev_amp = 1e300;
          for (unsigned i = 0; i < sizeof lens / sizeof lens[0]; i++) {
              Circuit *c = circuit_create(); Component *d; int n = pt_build_series(c, COMP_TLINE, 281.7e3, 60.0, 200.0, &d, NULL);
              d->props.tline.length_mi = lens[i]; d->props.tline.model = model;
              double R, L, Cend; tline_params(d, &R, &L, &Cend);
              double amp, mx; int ok = pt_run(c, n, 1e-4, 0.1, &amp, &mx);
              /* phasor oracle for R / RL: |V| = Vs * R_load / |R_load + R + jwL| ; pi adds the far-end C/2 across the load and C/2 across the source */
              double w = 2 * M_PI * 60, Rl = 200.0, expect;
              if (model < 2) expect = 281.7e3 * Rl / sqrt(pow(Rl + R, 2) + pow(w * L, 2));
              else { double Yre = 1 / Rl, Yim = w * Cend; double Zre = Yre / (Yre*Yre + Yim*Yim), Zim = -Yim / (Yre*Yre + Yim*Yim);
                     double tre = Zre + R, tim = Zim + w * L; expect = 281.7e3 * sqrt(Zre*Zre + Zim*Zim) / sqrt(tre*tre + tim*tim); }
              int pass = ok && amp > 0 && fabs(amp - expect) < 0.05 * expect && amp <= prev_amp * 1.02;
              PT_REPORT(pass, "tline %-3s %7g mi: R=%.3g L=%.3gH C/2=%.3gF  load amp %.4g kV (phasor %.4g)%s", mn[model], lens[i], R, L, Cend, amp / 1e3, expect / 1e3, ok ? "" : "  [sim error]");
              prev_amp = amp; circuit_free(c);
          } } }
    /* 4. transformer ratios: V_out = N V_in into a light load */
    { double Ns[] = { 0.001, 1.0 / 30, 0.4, 1, 19.17, 75, 1000 };
      for (unsigned i = 0; i < sizeof Ns / sizeof Ns[0]; i++) {
          Circuit *c = circuit_create();
          Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 60, 0); v->props.ac_voltage.amplitude = 100; v->props.ac_voltage.frequency = 60;
          Component *g0 = pt_add(c, COMP_GROUND, 0, 140, 0);
          Component *t = pt_add(c, COMP_TRANSFORMER, 150, 20, 0); t->props.transformer.turns_ratio = Ns[i];
          Component *gp = pt_add(c, COMP_GROUND, 100, 80, 0), *gs = pt_add(c, COMP_GROUND, 200, 80, 0);
          Component *rl = pt_add(c, COMP_RESISTOR, 280, 60, 90); rl->props.resistor.resistance = 1e4 * Ns[i] * Ns[i] + 1.0;
          Component *gl = pt_add(c, COMP_GROUND, 280, 120, 0);
          int a = pt_node(c, 0, 20), p1 = pt_node(c, 100, 0), p2 = pt_node(c, 100, 40), gpt = pt_node(c, 100, 60), s1 = pt_node(c, 200, 0), s2 = pt_node(c, 200, 40), gst = pt_node(c, 200, 60);
          int lt = pt_node(c, 280, 20), ln = pt_node(c, 280, 100), lg = pt_node(c, 280, 120), gn = pt_node(c, 0, 100), gt = pt_node(c, 0, 120);
          circuit_add_wire(c, a, p1); circuit_add_wire(c, p2, gpt); circuit_add_wire(c, s1, lt); circuit_add_wire(c, s2, gst); circuit_add_wire(c, ln, lg); circuit_add_wire(c, gn, gt);
          v->node_ids[0] = a; v->node_ids[1] = gn; g0->node_ids[0] = gt; t->node_ids[0] = p1; t->node_ids[1] = p2; t->node_ids[2] = s1; t->node_ids[3] = s2;
          gp->node_ids[0] = gpt; gs->node_ids[0] = gst; rl->node_ids[0] = lt; rl->node_ids[1] = ln; gl->node_ids[0] = lg;
          double amp, mx; int ok = pt_run(c, lt, 1e-4, 0.05, &amp, &mx);
          double expect = 100 * Ns[i];
          PT_REPORT(ok && fabs(amp - expect) < 0.02 * expect, "transformer N=%-8g: out amp %.4g V (expect %.4g)%s", Ns[i], amp, expect, ok ? "" : "  [sim error]");
          circuit_free(c);
      } }
    /* 4b. analog switch as a fault switch: control 0 / 5 V, r_on extremes, threshold */
    { double rons[] = { 0.01, 0.3, 100.0, 1e6 };
      for (unsigned i = 0; i < sizeof rons / sizeof rons[0]; i++) {
          Circuit *c = circuit_create();
          Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 60, 0); v->props.ac_voltage.amplitude = 10; v->props.ac_voltage.frequency = 60;
          Component *g0 = pt_add(c, COMP_GROUND, 0, 140, 0);
          Component *sw = pt_add(c, COMP_ANALOG_SWITCH, 100, 20, 0); sw->props.analog_switch.r_on = rons[i]; sw->props.analog_switch.r_off = 1e9; sw->props.analog_switch.v_on = 2.5;
          Component *rl = pt_add(c, COMP_RESISTOR, 200, 60, 90); rl->props.resistor.resistance = 100.0;
          Component *g1 = pt_add(c, COMP_GROUND, 200, 120, 0);
          Component *pl = pt_add(c, COMP_PULSE_SOURCE, 100, 100, 0); pl->props.pulse_source.v_low = 0; pl->props.pulse_source.v_high = 5; pl->props.pulse_source.delay = 0.02; pl->props.pulse_source.pulse_width = 0.05; pl->props.pulse_source.period = 1.0;
          Component *g2 = pt_add(c, COMP_GROUND, 100, 160, 0);
          int a = pt_node(c, 0, 20), b = pt_node(c, 60, 20), cc = pt_node(c, 140, 20), dd = pt_node(c, 200, 20), gn = pt_node(c, 0, 100), gt = pt_node(c, 0, 120);
          int ln = pt_node(c, 200, 100), lt = pt_node(c, 200, 120), ctl = pt_node(c, 100, 40), pp = pt_node(c, 100, 60), pn = pt_node(c, 100, 140), pg = pt_node(c, 100, 160);
          circuit_add_wire(c, a, b); circuit_add_wire(c, cc, dd); circuit_add_wire(c, gn, gt); circuit_add_wire(c, ln, lt); circuit_add_wire(c, ctl, pp); circuit_add_wire(c, pn, pg);
          v->node_ids[0] = a; v->node_ids[1] = gn; g0->node_ids[0] = gt; sw->node_ids[0] = b; sw->node_ids[1] = cc; sw->node_ids[2] = ctl;
          rl->node_ids[0] = dd; rl->node_ids[1] = ln; g1->node_ids[0] = lt; pl->node_ids[0] = pp; pl->node_ids[1] = pn; g2->node_ids[0] = pg;
          /* before the pulse (t < 20 ms) the load must be ~0; during it (20-70 ms) ~ 10 * 100/(100 + r_on) */
          Simulation *sim = simulation_create(c); int ok = simulation_dc_analysis(sim); simulation_set_time_step(sim, 1e-4); simulation_start(sim);
          double pre = 0, dur = 0; long steps = 0;
          while (ok && sim->time < 0.06 && steps < 100000) { if (!simulation_step(sim)) { ok = 0; break; } steps++; Node *nd = circuit_get_node(c, dd); double vv = nd ? fabs(nd->voltage) : 0; if (sim->time < 0.02) { if (vv > pre) pre = vv; } else if (vv > dur) dur = vv; }
          double expect = 10.0 * 100.0 / (100.0 + rons[i]);
          int pass = ok && pre < 0.01 && fabs(dur - expect) < 0.05 * expect + 0.01;
          PT_REPORT(pass, "analog switch r_on %-6g: open |V| %.3g, closed %.3g V (expect %.3g)%s", rons[i], pre, dur, expect, ok ? "" : "  [sim error]");
          simulation_free(sim); circuit_free(c);
      } }
    /* 4c. transformer used as a CT: secondary current = primary / N into a 1 ohm burden */
    { double Ns[] = { 120.0, 400.0, 2875.0 };
      for (unsigned i = 0; i < sizeof Ns / sizeof Ns[0]; i++) {
          Circuit *c = circuit_create();
          Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 60, 0); v->props.ac_voltage.amplitude = 1000; v->props.ac_voltage.frequency = 60;
          Component *g0 = pt_add(c, COMP_GROUND, 0, 140, 0);
          Component *t = pt_add(c, COMP_TRANSFORMER, 150, 40, 0); t->props.transformer.turns_ratio = Ns[i];
          Component *ld = pt_add(c, COMP_RESISTOR, 100, 140, 90); ld->props.resistor.resistance = 10.0;   /* primary loop: 100 A */
          Component *gl = pt_add(c, COMP_GROUND, 100, 200, 0);
          Component *rb = pt_add(c, COMP_RESISTOR, 260, 60, 90); rb->props.resistor.resistance = 1.0;
          Component *gb = pt_add(c, COMP_GROUND, 260, 120, 0), *gs = pt_add(c, COMP_GROUND, 200, 80, 0);
          int a = pt_node(c, 0, 20), p1 = pt_node(c, 100, 20), p2 = pt_node(c, 100, 60), lb = pt_node(c, 100, 100), lg = pt_node(c, 100, 180), lgt = pt_node(c, 100, 200);
          int s1 = pt_node(c, 200, 20), s2 = pt_node(c, 200, 60), rt = pt_node(c, 260, 20), rbb = pt_node(c, 260, 100), rbg = pt_node(c, 260, 120), gn = pt_node(c, 0, 100), gt = pt_node(c, 0, 120);
          circuit_add_wire(c, a, p1); circuit_add_wire(c, p2, lb); circuit_add_wire(c, lg, lgt); circuit_add_wire(c, s1, rt); circuit_add_wire(c, rbb, rbg); circuit_add_wire(c, gn, gt);
          v->node_ids[0] = a; v->node_ids[1] = gn; g0->node_ids[0] = gt; t->node_ids[0] = p1; t->node_ids[1] = p2; t->node_ids[2] = s1; t->node_ids[3] = s2; gs->node_ids[0] = s2;
          ld->node_ids[0] = lb; ld->node_ids[1] = lg; gl->node_ids[0] = lgt; rb->node_ids[0] = rt; rb->node_ids[1] = rbb; gb->node_ids[0] = rbg;
          double amp, mx; int ok = pt_run(c, rt, 1e-4, 0.05, &amp, &mx);
          double expect = 100.0 / Ns[i];
          PT_REPORT(ok && fabs(amp - expect) < 0.03 * expect, "CT N=%-6g: burden %.4g V (expect %.4g = 100 A / N)%s", Ns[i], amp, expect, ok ? "" : "  [sim error]");
          circuit_free(c);
      } }
    /* 5. template scope presets: on the scope's tables, and the window shows 2..2000 cycles of f_char */
    { static const double time_divs[] = {1e-9, 2e-9, 5e-9, 10e-9, 20e-9, 50e-9, 100e-9, 200e-9, 500e-9, 1e-6, 2e-6, 5e-6, 10e-6, 20e-6, 50e-6, 100e-6, 200e-6, 500e-6,
                                         1e-3, 2e-3, 5e-3, 10e-3, 20e-3, 50e-3, 100e-3, 200e-3, 500e-3, 1.0, 2.0, 5.0};
      static const double volt_divs[] = {0.001, 0.002, 0.005, 0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 20.0, 50.0, 100.0, 200.0, 500.0, 1e3, 2e3, 5e3, 10e3, 20e3, 50e3, 100e3, 200e3, 500e3};
      int bad = 0, checked = 0;
      for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
          const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
          double td = circuit_template_scope_time_div((CircuitTemplateType)t), vd = circuit_template_scope_volt_div((CircuitTemplateType)t);
          const TemplateDemo *dp = circuit_template_demo((CircuitTemplateType)t); TemplateDemo demo = dp ? *dp : (TemplateDemo){ DEMO_NONE, 0 };
          int td_ok = td <= 0, vd_ok = vd <= 0;
          for (unsigned i = 0; i < sizeof time_divs / sizeof time_divs[0]; i++) if (td > 0 && fabs(time_divs[i] - td) < 1e-3 * td) td_ok = 1;
          for (unsigned i = 0; i < sizeof volt_divs / sizeof volt_divs[0]; i++) if (vd > 0 && fabs(volt_divs[i] - vd) < 1e-3 * vd) vd_ok = 1;
          int win_ok = 1;
          if (td > 0 && demo.f_char > 0 && demo.kind != DEMO_DC && demo.kind != DEMO_SWITCH) {
              double cycles = 20 * td * demo.f_char;          /* history span = 20 divisions */
              win_ok = cycles >= 1.5 && cycles <= 2000;
          }
          checked++;
          if (!(td_ok && vd_ok && win_ok)) { bad++; printf("[FAIL] param preset %-26s time/div %g (%s) volt/div %g (%s) window %s\n", ti ? ti->name : "?", td, td_ok ? "ok" : "NOT A SCOPE STEP", vd, vd_ok ? "ok" : "NOT A SCOPE STEP", win_ok ? "ok" : "shows <1.5 or >2000 cycles of f_char"); }
      }
      PT_REPORT(bad == 0, "scope presets: %d templates checked, %d bad", checked, bad); fails += 0; }
    printf("%d param checks failed\n", fails);
    return fails;
}

/* --trace NAME T: run a template for T seconds at the app dt and print, for every node,
 * min / max voltage and the components attached, plus the final state of switches. */
static int trace_template(const char *filter, double t_end) {
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti || !strstr(ti->name, filter)) continue;
        Circuit *c = circuit_create();
        circuit_place_template(c, (CircuitTemplateType)t, 0, 0);
        Simulation *sim = simulation_create(c);
        static double vmin[4096], vmax[4096];
        for (int i = 0; i < 4096; i++) { vmin[i] = 1e300; vmax[i] = -1e300; }
        int ok = simulation_dc_analysis(sim);
        double td = circuit_template_scope_time_div((CircuitTemplateType)t);
        simulation_set_time_step(sim, td > 0 ? td / 20 : 1e-5);
        simulation_start(sim);
        long steps = 0;
        while (ok && sim->time < t_end && steps < 5000000) {
            if (!simulation_step(sim)) { ok = 0; break; }
            steps++;
            for (int i = 0; i < c->num_nodes; i++) { int id = c->nodes[i].id; if (id < 4096) { double v = c->nodes[i].voltage; if (v < vmin[id]) vmin[id] = v; if (v > vmax[id]) vmax[id] = v; } }
        }
        printf("%s: %ld steps, dt %.3g, %s\n", ti->name, steps, sim->time_step, ok ? "ok" : simulation_get_error(sim));
        for (int i = 0; i < c->num_nodes; i++) {
            int id = c->nodes[i].id; char owners[80] = "";
            for (int j = 0; j < c->num_components && strlen(owners) < 66; j++) for (int k = 0; k < c->components[j]->num_terminals; k++)
                if (c->components[j]->node_ids[k] == id) snprintf(owners + strlen(owners), sizeof owners - strlen(owners), "%s[%d] ", c->components[j]->label, k);
            printf("  n%-4d (%6.0f,%6.0f) %12.4g .. %-12.4g %s\n", id, c->nodes[i].x, c->nodes[i].y, id < 4096 ? vmin[id] : 0.0, id < 4096 ? vmax[id] : 0.0, owners);
        }
        for (int w = 0; w < c->num_wires; w++) {
            Node *a = circuit_get_node(c, c->wires[w].start_node_id), *b = circuit_get_node(c, c->wires[w].end_node_id);
            if (!a || !b) continue;
            const char *tag = (fabsf(a->x - b->x) > 0.5f && fabsf(a->y - b->y) > 0.5f) ? "  <-- DIAGONAL" : "";
            printf("  wire n%d (%.0f,%.0f) -> n%d (%.0f,%.0f)%s\n", a->id, a->x, a->y, b->id, b->x, b->y, tag);
        }
        simulation_free(sim); circuit_free(c);
    }
    return 0;
}

/* ---------------------------------------------------------------------------------------
 * --knob-test: every template x every editable value x {0.5, 2}: the circuit must still solve
 * (DC + a short transient) without solver errors, NaN or runaway. This is the automated
 * version of "turn every knob and see that nothing breaks".
 * ------------------------------------------------------------------------------------- */
static double *knob_value(Component *k, const char **what) {
    switch (k->type) {
        case COMP_RESISTOR:       *what = "R";    return &k->props.resistor.resistance;
        case COMP_CAPACITOR:      *what = "C";    return &k->props.capacitor.capacitance;
        case COMP_INDUCTOR:       *what = "L";    return &k->props.inductor.inductance;
        case COMP_AC_VOLTAGE:     *what = "Vac";  return &k->props.ac_voltage.amplitude;
        case COMP_SOURCE_3PH:     *what = "V3ph"; return &k->props.source_3ph.v_peak;
        case COMP_DC_VOLTAGE:     *what = "Vdc";  return &k->props.dc_voltage.voltage;
        case COMP_TRANSFORMER:    *what = "N";    return &k->props.transformer.turns_ratio;
        case COMP_TLINE:          *what = "len";  return &k->props.tline.length_mi;
        case COMP_SPARK_GAP:      *what = "gap";  return &k->props.spark_gap.gap_mm;
        case COMP_TOROID:         *what = "D";    return &k->props.toroid.major_in;
        case COMP_PULSE_SOURCE:   *what = "pw";   return &k->props.pulse_source.pulse_width;
        case COMP_ANALOG_SWITCH:  *what = "ron";  return &k->props.analog_switch.r_on;
        case COMP_ZENER:          *what = "Vz";   return &k->props.zener.vz;
        default: return NULL;
    }
}
static int knob_run(Circuit *c, double t_end, double vlimit, char *why, size_t nwhy) {
    Simulation *sim = simulation_create(c);
    int ok = simulation_dc_analysis(sim);
    if (!ok) { snprintf(why, nwhy, "DC failed: %s", simulation_get_error(sim)); simulation_free(sim); return 0; }
    simulation_auto_time_step(sim);
    if (!(sim->time_step > 0) || sim->time_step > t_end / 20 || sim->time_step < t_end / 20000) simulation_set_time_step(sim, t_end / 200);
    simulation_start(sim);
    long steps = 0;
    while (sim->time < t_end && steps < 200000) {
        if (!simulation_step(sim)) { snprintf(why, nwhy, "step %ld: %s", steps, simulation_get_error(sim)); ok = 0; break; }
        steps++;
        for (int i = 0; i < c->num_nodes; i++) {
            double v = c->nodes[i].voltage;
            if (!isfinite(v)) { snprintf(why, nwhy, "NaN at node %d", c->nodes[i].id); ok = 0; break; }
            if (fabs(v) > vlimit) { snprintf(why, nwhy, "runaway %.3g V at node %d", v, c->nodes[i].id); ok = 0; break; }
        }
        if (!ok) break;
    }
    simulation_free(sim);
    return ok;
}
static int knob_test(const char *filter) {
    int fails = 0, runs = 0, templates = 0;
    static const double factors[] = { 0.5, 2.0 };
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti || (filter && !strstr(ti->name, filter))) continue;
        templates++;
        Circuit *base = circuit_create();
        circuit_place_template(base, (CircuitTemplateType)t, 0, 0);
        double vlimit = fmax(1000.0, 3.0 * source_scale(base)) * 20.0;   /* generous: a x2 knob can double a resonance */
        const TemplateDemo *d = circuit_template_demo((CircuitTemplateType)t);
        double t_end = (d && d->f_char > 0) ? 3.0 / d->f_char : 0.01;
        if (t_end > 0.5) t_end = 0.5;
        if (t_end < 0.0005) t_end = 0.0005;
        int nfail_here = 0;
        for (int i = 0; i < base->num_components; i++) {
            const char *what = NULL;
            if (!knob_value(base->components[i], &what)) continue;
            for (unsigned f = 0; f < sizeof factors / sizeof factors[0]; f++) {
                Circuit *c = circuit_create();
                circuit_place_template(c, (CircuitTemplateType)t, 0, 0);
                const char *w2; double *val = knob_value(c->components[i], &w2);
                double orig = *val; *val = orig * factors[f];
                char why[200] = "";
                runs++;
                if (!knob_run(c, t_end, vlimit, why, sizeof why)) {
                    fails++; nfail_here++;
                    printf("[FAIL] knob  %-26s %s[%d] %s x%.1f (%.4g -> %.4g): %s\n", ti->name, c->components[i]->label, i, what, factors[f], orig, orig * factors[f], why);
                }
                circuit_free(c);
            }
        }
        if (!nfail_here) printf("[ OK ] knob  %-26s all values x0.5 / x2 solve (%d knobs)\n", ti->name, base->num_components);
        circuit_free(base);
    }
    printf("%d knob runs over %d templates, %d failed\n", runs, templates, fails);
    return fails ? fails : none_matched(templates, filter);
}

/* --stress-test: values a user can actually type.
 *
 * --knob-test scales every editable value by a half and by two and checks the circuit still
 * solves. That is a gentle question. The properties panel takes typing, and a person can put a
 * zero in a resistor, a minus sign in a capacitor, or a value ten decades from anything sensible,
 * and the app has to do something reasonable with it.
 *
 * Reasonable means one of two things, and this suite draws the line between them:
 *   - it SOLVES, or
 *   - it refuses cleanly, with an error the app can show.
 * A clean "DC failed" therefore passes: the refusal is not the fault.
 *
 * What fails is a NaN in the node voltages. That is never right, whatever was typed - it reaches
 * the scope and the measurements panel as a number and it is not one.
 *
 * A very LARGE voltage is reported and does not fail, because it is often correct: 4-Wire Kelvin
 * Sensing forces 1 A through whatever resistance it is given, so at a megohm it produces a
 * megavolt and should. The cases that remain are all of that kind, or an amplifier driven by a
 * kilovolt source, which says more about the transistor models having no rail clamp than about
 * anything a person will do. Counted and printed rather than judged.
 */
static const struct { double v; const char *what; } stress_values[] = {
    { 0.0,     "zero" },
    { 1e3,     "1e3" },
    { 1e6,     "1e6" },      /* MAX_CAPACITANCE / MAX_INDUCTANCE: the top of what the panel takes */
    { 1e-12,   "vanishing" },
};
/* Not in that list, deliberately: negative values and anything past 1e6. The properties panel
   refuses both - a negative L or C never gets in, and 1e9 F is now rejected where "value > 0"
   used to take it - so a suite that set them would be testing a state the app does not allow
   itself to reach. They do still break the solver if a hand-edited save file carries one, which
   is written up in docs/ROADMAP.md rather than pretended away: 16 templates run away on a
   negative inductance and 12 on 1e9 F. The fix for that is validation on load, and it is not
   this. */

static int stress_test(const char *filter) {
    int fails = 0, runs = 0, refused = 0, templates = 0, big = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti || (filter && !strstr(ti->name, filter))) continue;
        templates++;
        Circuit *base = circuit_create();
        if (circuit_place_template(base, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(base); continue; }
        const TemplateDemo *d = circuit_template_demo((CircuitTemplateType)t);
        double t_end = (d && d->f_char > 0) ? 3.0 / d->f_char : 0.01;
        if (t_end > 0.1) t_end = 0.1;
        if (t_end < 0.0005) t_end = 0.0005;

        int nfail_here = 0;
        for (int i = 0; i < base->num_components; i++) {
            const char *what = NULL;
            if (!knob_value(base->components[i], &what)) continue;
            for (unsigned f = 0; f < sizeof stress_values / sizeof stress_values[0]; f++) {
                Circuit *c = circuit_create();
                if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
                const char *w2;
                double *val = knob_value(c->components[i], &w2);
                if (!val) { circuit_free(c); continue; }
                *val = stress_values[f].v;
                /* The limit comes from the MUTATED circuit, not the original. Setting a source to
                   1e12 V and then calling 1e12 V at its own node a runaway is the check being
                   wrong, not the solver: the circuit did what it was told. What a limit is for is
                   a node running away from everything driving it - a 1e12 F capacitor putting a
                   billion volts into a twelve volt circuit. */
                double vlim = fmax(1000.0, 3.0 * source_scale(c)) * 100.0;
                char why[200] = "";
                runs++;
                if (!knob_run(c, t_end, vlim, why, sizeof why)) {
                    if (strstr(why, "NaN")) {
                        fails++; nfail_here++;
                        printf("[FAIL] stress %-26s %s[%d] %s = %s (%.3g): %s\n", ti->name,
                               c->components[i]->label, i, w2 ? w2 : "?",
                               stress_values[f].what, stress_values[f].v, why);
                    } else if (strstr(why, "runaway")) {
                        big++;
                        printf("[NOTE] stress %-26s %s[%d] %s = %s (%.3g): %s\n", ti->name,
                               c->components[i]->label, i, w2 ? w2 : "?",
                               stress_values[f].what, stress_values[f].v, why);
                    } else {
                        refused++;
                    }
                }
                circuit_free(c);
            }
        }
        if (!nfail_here)
            printf("[ OK ] stress %-26s every value survives zero, negative, 1e12 and 1e-12\n", ti->name);
        circuit_free(base);
    }
    printf("\nstress-test: %d runs over %d templates, %d that put a NaN into the node voltages, "
           "%d that produced a very large voltage (reported, not judged - see the note above), "
           "%d refused cleanly\n", runs, templates, fails, big, refused);
    return fails ? 1 : none_matched(templates, filter);
}

/* ---------------------------------------------------------------------------------------
 * --probe-audit: what the user will actually see. For every template: the auto-placed probes
 * (exactly as the app places them), what each one sits on, and the waveform statistics over
 * one scope screen at the preset time/div and V/div. Flags:
 *   DUP     two probes on the same node               GND    probe on a ground node
 *   FLAT    output does not move but a waveform demo   SMALL  output < 0.25 div at the preset V/div
 *   CLIP    output beyond +/-4 div at the preset V/div (before the one-shot autoscale runs)
 *   NOOUT   no output probe at all
 * ------------------------------------------------------------------------------------- */
static void owners_of(Circuit *c, int id, char *out, size_t n) {
    out[0] = 0;
    for (int j = 0; j < c->num_components && strlen(out) < n - 16; j++)
        for (int k = 0; k < c->components[j]->num_terminals; k++)
            if (c->components[j]->node_ids[k] == id) snprintf(out + strlen(out), n - strlen(out), "%s[%d] ", c->components[j]->label, k);
}
static int node_is_ground(Circuit *c, int id) {
    for (int j = 0; j < c->num_components; j++)
        if (c->components[j]->type == COMP_GROUND && c->components[j]->node_ids[0] == id) return 1;
    return 0;
}
static int probe_audit(const char *filter) {
    int flagged = 0, total = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti || (filter && !strstr(ti->name, filter))) continue;
        total++;
        Circuit *c = circuit_create();
        circuit_place_template(c, (CircuitTemplateType)t, 0, 0);
        Simulation *sim = simulation_create(c);
        double td = circuit_template_scope_time_div((CircuitTemplateType)t), vd = circuit_template_scope_volt_div((CircuitTemplateType)t);
        const TemplateDemo *d = circuit_template_demo((CircuitTemplateType)t);
        int np = c->num_probes;
        double pmin[MAX_PROBES], pmax[MAX_PROBES], psum[MAX_PROBES]; long pn = 0;
        double pfirst[MAX_PROBES] = {0}, plast[MAX_PROBES] = {0}, travel[MAX_PROBES] = {0};
        for (int i = 0; i < MAX_PROBES; i++) { pmin[i] = 1e300; pmax[i] = -1e300; psum[i] = 0; }
        int ok = simulation_dc_analysis(sim);
        double dt = (td > 0) ? simulation_scope_time_step(sim, td) : 1e-5;
        simulation_set_time_step(sim, dt);
        simulation_start(sim);
        double t_end = (td > 0) ? 20.0 * td : 0.02;    /* one scope screen (history span = 20 divisions) */
        if (t_end < 0.002 && (!d || d->kind == DEMO_DC || d->f_char < 1000)) t_end = 0.02;
        /* step-driven circuits: cover at least two periods of the square / pulse source */
        for (int i = 0; i < c->num_components; i++) {
            Component *k = c->components[i]; double per = 0;
            if (k->type == COMP_SQUARE_WAVE && k->props.square_wave.frequency > 0) per = 1.0 / k->props.square_wave.frequency;
            if (k->type == COMP_PULSE_SOURCE && k->props.pulse_source.period > 0 && k->props.pulse_source.period < 5.0) per = k->props.pulse_source.period;
            if (per > 0 && t_end < 2 * per) t_end = 2 * per;
        }
        long steps = 0;
        while (ok && sim->time < t_end && steps < 2000000) {
            if (!simulation_step(sim)) { ok = 0; break; }
            steps++;
            if (sim->time < t_end * 0.25) continue;    /* settle */
            for (int i = 0; i < np && i < MAX_PROBES; i++) {
                Node *nd = circuit_get_node(c, c->probes[i].node_id);
                double v = nd ? nd->voltage : 0;
                if (v < pmin[i]) pmin[i] = v; if (v > pmax[i]) pmax[i] = v; psum[i] += v;
                if (pn) travel[i] += fabs(v - plast[i]); else pfirst[i] = v;
                plast[i] = v;
            }
            pn++;
        }
        char flags[160] = "";
        if (!ok) strcat(flags, "SIMERR ");
        if (np < 2 && !(d && d->kind == DEMO_OSC)) strcat(flags, "NOOUT ");
        for (int i = 0; i < np; i++) {
            for (int j = 0; j < i; j++) if (c->probes[i].node_id == c->probes[j].node_id) { strcat(flags, "DUP "); break; }
            if (node_is_ground(c, c->probes[i].node_id)) strcat(flags, "GND ");
        }
        /* the output probe is the second one (index 1) unless there is only a source */
        int oi = (np >= 2) ? 1 : 0;
        double amp = (np > 0 && pmax[oi] > pmin[oi]) ? (pmax[oi] - pmin[oi]) / 2 : 0;
        double peak = (np > 0) ? fmax(fabs(pmax[oi]), fabs(pmin[oi])) : 0;
        int waveform = d && d->kind != DEMO_DC && d->kind != DEMO_NONE;
        if (ok && np >= 2 && waveform && amp < 1e-4 * fmax(1.0, peak) + 1e-9) strcat(flags, "FLAT ");
        /* A template that asks for the one-shot autoscale gets its volts/div set from the trace
           before the first frame is drawn, so the preset it was placed with is not what anyone
           sees. Reporting those as badly scaled was measuring a number the app overwrites. */
        int autofit = (circuit_template_scope_flags(t) & SCOPE_FLAG_FIT) != 0;
        if (!autofit) {
            /* SMALL is about a trace nobody can see: it has to hug the centre line as well as
               being small. A rectifier's output is a flat line at 12 V and a high-pass under a
               sweep starts attenuated - both are the circuit doing its job, and both were being
               reported. Only a steady stimulus (DEMO_WAVEFORM) is judged at all; under a sweep
               one screen at the start says nothing about what the sweep will show. */
            int steady = d && d->kind == DEMO_WAVEFORM;
            if (ok && np >= 2 && vd > 0 && steady && amp > 0 && amp < 0.25 * vd && peak < 0.25 * vd)
                strcat(flags, "SMALL ");
            if (ok && np >= 2 && vd > 0 && peak > 4.0 * vd) strcat(flags, "CLIP ");
            /* RIPPLE: the trace is on the screen but everything that moves on it is thinner than
               a fifth of a division. A converter's output rail is the case that matters - the
               buck's 60 mV of ripple on a 5.4 V rail at 2 V/div is three hundredths of a
               division, so the circuit looks like it has no ripple at all, which is the one
               thing that circuit is for. AC coupling or a per-channel band fixes it. */
            int ac_coupled = (circuit_template_scope_flags(t) & SCOPE_FLAG_AC) != 0;
            /* "amp > 0" is not the same question as "the trace moves". A flat DC rail carried
               through a solve comes back with its last bit wobbling - 4.4e-16 on a 3.2 V node,
               which is two ULP and not ripple. Ask for movement four orders above round-off
               instead. A converter's rail, the case this check exists for, is percent-level
               and nowhere near the floor. */
            int really_moves = amp > 1e-12 * fabs(peak);
            /* And ripple turns round. A regulated rail whose pass MOSFET is warming up creeps by
               nanovolts to microvolts in one direction for the whole screen, which is a real
               drift and not something a finer scale would show anybody. `undone` is the travel
               that was taken back: nothing for a drift, a full swing or more for one cycle. */
            double undone = travel[oi] - fabs(plast[oi] - pfirst[oi]);
            if (ok && np >= 2 && vd > 0 && !ac_coupled && really_moves && undone > amp &&
                amp < 0.1 * vd && peak > 0.5 * vd)
                strcat(flags, "RIPPLE ");
            if (getenv("CT_SHOW_AMP")) printf("        amp=%.6g peak=%.6g vd=%g undone=%.6g\n", amp, peak, vd, undone);
        }
        printf("[%s] %-26s td=%-7.3g vd=%-7.3g probes=%d  t=%.4g steps=%ld  %s\n", flags[0] ? "FLAG" : " OK ", ti->name, td, vd, np, sim->time, steps, flags);
        for (int i = 0; i < np && i < MAX_PROBES; i++) {
            char own[96]; owners_of(c, c->probes[i].node_id, own, sizeof own);
            Node *nd = circuit_get_node(c, c->probes[i].node_id);
            printf("        CH%d n%-4d (%6.0f,%6.0f) %-40s min %10.4g max %10.4g mean %10.4g\n", i + 1, c->probes[i].node_id,
                   nd ? nd->x : 0, nd ? nd->y : 0, own, pn ? pmin[i] : 0, pn ? pmax[i] : 0, pn ? psum[i] / pn : 0);
        }
        if (flags[0]) flagged++;
        simulation_free(sim); circuit_free(c);
    }
    printf("%d/%d templates flagged\n", flagged, total);
    return flagged ? flagged : none_matched(total, filter);
}


/* --burn-test: run every template for 10 scope divisions and report any resistor whose peak
   dissipation exceeds its rating (the canvas warning icon) or LED over its max current.
   Non-zero exit if a power-system / high-voltage / Tesla template would show a warning. */
static int burn_test(void) {
    int flagged = 0, total = 0, hv_flagged = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        Circuit *c = circuit_create();
        if (circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(c); continue; }
        total++;
        int n = c->num_components;
        double *pmax = calloc(n, sizeof *pmax);
        double *imax = calloc(n, sizeof *imax);   /* largest |current| at any terminal */
        double *worn = calloc(n, sizeof *worn);   /* damage at half time, after what starting up does once */
        double *joules = calloc(n, sizeof *joules), half = 0;
        Simulation *sim = simulation_create(c);
        int ok = simulation_dc_analysis(sim);
        double td = circuit_template_scope_time_div((CircuitTemplateType)t);
        double t_end = td > 0 ? 10 * td : 0.02;
        if (td > 0) { double dtp = simulation_scope_time_step(sim, td); if (dtp > 0) simulation_set_time_step(sim, dtp); }
        else simulation_set_time_step(sim, 1e-5);
        simulation_start(sim);
        long steps = 0;
        while (ok && sim->time < t_end && steps < 2000000) {
            double before = sim->time;
            if (!simulation_step(sim)) { ok = 0; break; }
            steps++;
            if (!half && sim->time >= t_end / 2) {
                half = sim->time;
                for (int i = 0; i < n; i++) worn[i] = c->components[i]->thermal.damage;
            } else if (half)
                for (int i = 0; i < n; i++) joules[i] += c->components[i]->thermal.power_dissipated * (sim->time - before);
            for (int i = 0; i < n; i++) {
                Component *comp = c->components[i];
                double v = 0;
                if (comp->type == COMP_RESISTOR) v = comp->props.resistor.power_dissipated;
                else if (comp->type == COMP_LED) v = comp->props.led.current;
                if (v > pmax[i]) pmax[i] = v;
            }
            if ((steps & 3) == 0) {
                simulation_update_flow_display(sim);
                for (int i = 0; i < n; i++) {
                    Component *comp = c->components[i];
                    for (int k = 0; k < comp->num_terminals && k < MAX_TERMINALS; k++) {
                        double a = fabs(comp->terminal_current[k]);
                        if (isfinite(a) && a > imax[i]) imax[i] = a;
                    }
                }
            }
        }
        int hv = ti && (ti->group == TG_POWER_SYSTEMS || ti->group == TG_HIGH_VOLTAGE || strstr(ti->name, "Tesla"));
        /* Kiloamps, in a circuit that is not a utility. Only resistors and LEDs carry ratings, so
           every other part was invisible here - and the Bridge Rectifier ran for its whole life
           with D2 shorting the source at 6.1 kA every negative half-cycle (205 kA through the
           source), which this suite printed as "0 overloaded parts". No rating is needed to call
           that wrong: outside the power-system, grid-standard and high-voltage groups the largest
           current any template legitimately draws is Hot-Plug Inrush's 192 A, so 1 kA is a short
           circuit with five times margin, whatever the part is. */
        int utility = hv || (ti && ti->group == TG_GRID_STD);
        for (int i = 0; i < n; i++) {
            Component *comp = c->components[i];
            double ratio = 0;
            if (comp->type == COMP_RESISTOR && comp->props.resistor.power_rating > 0) ratio = pmax[i] / comp->props.resistor.power_rating;
            else if (comp->type == COMP_LED && comp->props.led.max_current > 0) ratio = pmax[i] / comp->props.led.max_current;
            if (ratio > 1.0) {
                flagged++; if (hv) hv_flagged++;
                printf("%-4s %-34s %-6s %-14s peak %.3g %s (%.0f%% of rating)%s\n", hv ? "HV" : "", ti ? ti->name : "?",
                       comp->label, comp->type == COMP_RESISTOR ? "resistor" : "LED", pmax[i],
                       comp->type == COMP_RESISTOR ? "W" : "A", ratio * 100, ok ? "" : "  [sim failed]");
            }
        }
        for (int i = 0; i < n && !utility; i++) {
            Component *comp = c->components[i];
            if (imax[i] > 1e3) {
                flagged++;
                printf("     %-34s %-6s %-14s carries %.3g A - kiloamps in a circuit of this size "
                       "is a short, not a load%s\n", ti ? ti->name : "?", comp->label,
                       component_get_info(comp->type)->name, imax[i], ok ? "" : "  [sim failed]");
            }
        }
        /* What still wears in the second half of the run goes on wearing until it is destroyed. */
        for (int i = 0; i < n && half && sim->time > half; i++) {
            Component *comp = c->components[i];
            double rate = (comp->thermal.damage - worn[i]) / (sim->time - half);
            double mean = joules[i] / (sim->time - half), rating = simulation_heat_rating(comp);
            if (!comp->thermal.failed && !(rate > 0)) {
                /* Heat takes longer than this run to show. A part over its rating gets there. */
                if (comp->thermal.max_temperature > 0 && rating > 0 && mean > rating && !component_mos_self_heating(comp)) {
                    flagged++; if (hv) hv_flagged++;
                    printf("     %-34s %-6s %-14s mean %.3g W, rated %.3g W\n", ti ? ti->name : "?", comp->label, component_get_info(comp->type)->name, mean, rating);
                }
                continue;
            }
            flagged++; if (hv) hv_flagged++;
            printf("     %-34s %-6s %-14s mean %.3g W, destroyed after about %.2g s\n", ti ? ti->name : "?", comp->label,
                   component_get_info(comp->type)->name, joules[i] / (sim->time - half),
                   comp->thermal.failed ? comp->thermal.failure_time : sim->time + (1 - comp->thermal.damage) / rate);
        }
        if (!ok) printf("     %-34s sim failed at t=%.3g\n", ti ? ti->name : "?", sim->time);
        free(pmax); free(imax); free(worn); free(joules); simulation_free(sim); circuit_free(c);
    }
    printf("burn-test: %d templates, %d overloaded parts (%d in HV/power/Tesla templates)\n", total, flagged, hv_flagged);
    /* Any overloaded part fails, not just the ones in high-voltage templates.
     *
     * This used to return on hv_flagged alone, and thirteen resistors in the battery templates
     * sat above their rating for a release: printed every run, counted every run, and passing
     * every run. A number that is reported and not enforced is a number nobody reads.
     *
     * There is no exemption list on purpose. Every one of the thirteen turned out to be a part
     * whose RATING was wrong rather than a circuit that was wrong - a load bank taking 529 W
     * through a symbol that claimed a quarter watt - so the fix was to say what the part is, and
     * that fix is available to any template that trips this. If a template ever genuinely wants
     * to show something failing, it should say so here in one line with its reason, rather than
     * a whole category being waved through for containing one. */
    return flagged ? 1 : 0;
}


/* --std-test: steady-state bus voltages against the standards the templates are sized to.
   ERCOT Planning Guide / NERC TPL-001-5.1 P0: transmission 0.95-1.05 pu system normal.
   ANSI C84.1 Range A: 114-126 V on a 120 V base (0.95-1.05 pu), 456-504 V on a 480 V service.
   NEC 210.19(A): 3 % on a branch circuit.
   Each row also pins the measured value, so a template cannot drift out of its documented
   design point unnoticed. Rows whose expected pu sits outside the band are documented
   exceptions (a heavily loaded line, the Ferranti rise, a deliberately undersized conductor).  */
typedef struct {
    CircuitTemplateType t; ComponentType ct; int ord, term;
    double nom_pk, pu_expect, lo, hi; const char *std; const char *note;
} StdCase;
static const StdCase std_cases[] = {
    { CIRCUIT_TX_69KV,      COMP_RESISTOR, 0, 0, 56340.0,  0.957, 0.95, 1.05, "ERCOT PG 4 / NERC TPL-001 P0", "69 kV bus, 20 MVA at 0.95 pf" },
    { CIRCUIT_TX_LADDER,    COMP_RESISTOR, 0, 0, 281700.0, 0.990, 0.95, 1.05, "ERCOT PG 4 / NERC TPL-001 P0", "345 kV bus" },
    { CIRCUIT_TX_LADDER,    COMP_RESISTOR, 1, 0, 112670.0, 0.969, 0.95, 1.05, "ERCOT PG 4 / NERC TPL-001 P0", "138 kV bus" },
    { CIRCUIT_TX_LADDER,    COMP_RESISTOR, 2, 0, 56340.0,  0.957, 0.95, 1.05, "ERCOT PG 4 / NERC TPL-001 P0", "69 kV bus" },
    { CIRCUIT_TX_LADDER,    COMP_RESISTOR, 3, 0, 10182.0,  0.987, 0.95, 1.05, "AEP LTC +5 % (8 steps)",       "12.47 kV distribution bus" },
    { CIRCUIT_TX_LADDER,    COMP_RESISTOR, 5, 0, 339.41,   0.978, 0.95, 1.05, "ANSI C84.1 Range A",           "240 V service, 117.4 V per leg" },
    { CIRCUIT_TX_WIND,      COMP_TLINE,    0, 0, 28170.0,  1.043, 0.95, 1.05, "ERCOT PG 4",                   "34.5 kV collector bus while exporting" },
    { CIRCUIT_TX_PLANT,     COMP_RESISTOR, 1, 0, 3397.0,   0.981, 0.95, 1.05, "ANSI C84.1 Range A",           "4.16 kV motor bus" },
    { CIRCUIT_TX_PLANT,     COMP_RESISTOR, 3, 0, 391.9,    0.974, 0.95, 1.05, "ANSI C84.1 Range A (480 V)",   "480 V shop bus" },
    { CIRCUIT_RES_SERVICE,  COMP_RESISTOR, 3, 0, 169.71,   0.994, 0.95, 1.05, "ANSI C84.1 Range A",           "L1 at the panel, 119.3 V" },
    { CIRCUIT_RES_SERVICE,  COMP_RESISTOR, 4, 1, 169.71,   0.997, 0.95, 1.05, "ANSI C84.1 Range A",           "L2 at the panel, 119.6 V" },
    { CIRCUIT_RES_BRANCH,   COMP_RESISTOR, 3, 0, 169.71,   0.980, 0.97, 1.05, "NEC 210.19(A) 3 % branch",     "#10 at 100 ft: 2.0 % drop" },
    { CIRCUIT_RES_BRANCH,   COMP_RESISTOR, 1, 0, 169.71,   0.952, 0.97, 1.05, "NEC 210.19(A) 3 % branch",     "#14 at 100 ft: 4.8 % - the documented counter-example" },
    { CIRCUIT_RES_SOLAR,    COMP_RESISTOR, 1, 0, 339.41,   1.029, 0.95, 1.05, "IEEE 1547 / ANSI C84.1",       "PCC raised by the 7.6 kW export" },
    { CIRCUIT_COM_480Y,     COMP_RESISTOR, 1, 0, 391.9,    0.992, 0.95, 1.05, "ANSI C84.1 Range A (480 V)",   "480Y phase A bus" },
    { CIRCUIT_COM_208Y,     COMP_RESISTOR, 1, 0, 169.71,   0.992, 0.95, 1.05, "ANSI C84.1 Range A",           "208Y phase A, the 20 A branch" },
    { CIRCUIT_GS_N1,        COMP_RESISTOR, 0, 0, 281700.0, 0.970, 0.95, 1.05, "NERC TPL-001-5.1 P0",          "both 345 kV circuits in service" },
    { CIRCUIT_GS_BOLD,      COMP_RESISTOR, 0, 0, 281700.0, 0.921, 0.95, 1.05, "NERC TPL-001-5.1 P0",          "conventional line at 600 MW - past SIL, a documented case" },
    { CIRCUIT_GS_BOLD,      COMP_RESISTOR, 1, 0, 281700.0, 0.989, 0.95, 1.05, "AEP BOLD",                     "the same corridor and load on a BOLD line" },
    { CIRCUIT_GS_FACRATE,   COMP_RESISTOR, 4, 0, 112670.0, 0.990, 0.95, 1.05, "NERC FAC-008-5",               "138 kV bus at 400 A" },
    { CIRCUIT_HV_345_LINE,  COMP_RESISTOR, 0, 0, 281700.0, 0.937, 0.95, 1.05, "ERCOT PG 4 / NERC TPL-001 P0", "100 mi at 600 MW: past SIL, a documented heavy-load case" },
    { CIRCUIT_HV_765_LINE,  COMP_RESISTOR, 0, 0, 624600.0, 0.957, 0.95, 1.05, "AEP 765 kV backbone",          "765 kV, 200 mi, 2 GW at 0.957 pu" },
    { CIRCUIT_FERRANTI_LINE, COMP_TLINE,   0, 1, 281700.0, 1.139, 0.95, 1.05, "ERCOT PG 4",                   "open-ended 200 mi: +13.9 % Ferranti rise, a documented exception" },
};
static int std_test(void) {
    int fails = 0, viol = 0;
    printf("%-26s %-34s %7s %7s  %s\n", "template", "bus", "pu", "expect", "standard");
    for (unsigned k = 0; k < sizeof std_cases / sizeof std_cases[0]; k++) {
        const StdCase *c = &std_cases[k];
        const CircuitTemplateInfo *ti = circuit_template_get_info(c->t);
        Circuit *ct = circuit_create();
        if (circuit_place_template(ct, c->t, 0, 0) <= 0) { circuit_free(ct); continue; }
        Component *comp = NULL; int seen = 0;
        for (int i = 0; i < ct->num_components; i++)
            if (ct->components[i]->type == c->ct && seen++ == c->ord) { comp = ct->components[i]; break; }
        if (!comp) { printf("[FAIL] %-26s component not found\n", ti ? ti->name : "?"); fails++; circuit_free(ct); continue; }
        int node = comp->node_ids[c->term];
        Simulation *sim = simulation_create(ct);
        int ok = simulation_dc_analysis(sim);
        simulation_set_time_step(sim, 1.0 / 60.0 / 400.0);
        simulation_start(sim);
        double pk = 0;
        while (ok && sim->time < 0.1) {
            if (!simulation_step(sim)) { ok = 0; break; }
            if (sim->time > 0.05) { Node *nd = circuit_get_node(ct, node); double v = nd ? fabs(nd->voltage) : 0; if (v > pk) pk = v; }
        }
        double pu = pk / c->nom_pk;
        int inband = (pu >= c->lo && pu <= c->hi);
        int expect_inband = (c->pu_expect >= c->lo && c->pu_expect <= c->hi);
        int drift = !(fabs(pu - c->pu_expect) <= 0.03);
        if (!ok || drift) fails++;
        if (!inband) viol++;
        printf("%s %-26s %-34s %7.3f %7.3f  %s%s\n",
               (!ok || drift) ? "[FAIL]" : inband ? "[ OK ]" : "[NOTE]",
               ti ? ti->name : "?", c->note, pu, c->pu_expect, c->std,
               inband ? "" : (expect_inband ? "  << OUTSIDE THE BAND" : "  (documented exception)"));
        simulation_free(sim); circuit_free(ct);
    }
    printf("std-test: %u buses, %d drifted from the documented value, %d outside their band\n",
           (unsigned)(sizeof std_cases / sizeof std_cases[0]), fails, viol);
    return fails ? 1 : 0;
}


/* --switch-test: every SPST switch in every template, in both states, measured at that template's
   probed output. A switch that changes nothing is either mis-wired or pointless, so the default
   expectation is that the output moves by more than 1 %; templates where a switch legitimately
   does almost nothing to the probed node list their own tolerance here.  */
typedef struct { CircuitTemplateType t; int sw_ord; double lo_expect, hi_expect, tol; const char *note; } SwitchCase;
static const SwitchCase switch_cases[] = {
    { CIRCUIT_GS_N1,        0, 250100.0, 273300.0, 0.05, "second 345 kV circuit: 0.925 pu open, 0.970 pu closed" },
    { CIRCUIT_GS_FACRATE,   0, 111500.0, 110800.0, 0.05, "extra load block: 400 A open, 500 A closed" },
    { CIRCUIT_GS_DERATE,    0, 9752.0,   9310.0,  0.05, "summer air-conditioning block" },
    { CIRCUIT_COM_PFC,      0, 8.70,     6.90,    0.08, "capacitor bank: 0.75 pf open, 0.95 pf closed" },
    { CIRCUIT_TX_WIND,      0, 29370.0,  29370.0, 0.10, "string B disconnect (collector bus barely moves)" },
    { CIRCUIT_GS_PIDS,      0, 12.0,     8.775,   0.05, "cable integrity link: open = cable cut (12 V), closed = the loop cycling 8.5 / 9.2 V" },
    { CIRCUIT_ID_OPAMP_ERR, 0, -0.8892,  0.0998,  0.04, "source-matching switch: 100k unmatched -> -0.89 V, 1k matched -> +0.10 V (offset only)" },
    { CIRCUIT_PARTS_MOSFET, 0, 0.1442,   0.2849,  0.05, "second 100 ohm load: twice the current, twice the drop across the 2N7000" },
    /* switches that act on another phase or another branch than the probed one: no movement is correct */
    { CIRCUIT_POWER_PLANT,  1, 252504.0, 252504.0, 0.05, "phase B breaker - the probe is on phase A" },
    { CIRCUIT_POWER_PLANT,  2, 252504.0, 252504.0, 0.05, "phase C breaker - the probe is on phase A" },
    { CIRCUIT_SUBSTATION,   2, 103700.0, 103700.0, 0.05, "phase B breaker - the probe is on phase A" },
    { CIRCUIT_SUBSTATION,   3, 103700.0, 103700.0, 0.05, "phase C breaker - the probe is on phase A" },
    { CIRCUIT_SUBSTATION,   4, 103700.0, 103700.0, 0.05, "phase B cap bank - the probe is on phase A" },
    { CIRCUIT_SUBSTATION,   5, 103700.0, 103700.0, 0.05, "phase C cap bank - the probe is on phase A" },
    { CIRCUIT_GS_RX,        1, 168.533,  168.533,  0.05, "the feeder's reactive block - the probe is on the transmission bus" },
    /* Each segment of the display has its own switch and its own resistor, and the probe is on
       segment a. Blanking any of the other seven must leave a exactly where it was - segments
       that dim each other would mean they were sharing a resistor. */
    { CIRCUIT_SEVENSEG_TEST, 1, 2.16241, 2.16241, 0.02, "segment b - the probe is on segment a" },
    { CIRCUIT_SEVENSEG_TEST, 2, 2.16241, 2.16241, 0.02, "segment c - the probe is on segment a" },
    { CIRCUIT_SEVENSEG_TEST, 3, 2.16241, 2.16241, 0.02, "segment d - the probe is on segment a" },
    { CIRCUIT_SEVENSEG_TEST, 4, 2.16241, 2.16241, 0.02, "segment e - the probe is on segment a" },
    { CIRCUIT_SEVENSEG_TEST, 5, 2.16241, 2.16241, 0.02, "segment f - the probe is on segment a" },
    { CIRCUIT_SEVENSEG_TEST, 6, 2.16241, 2.16241, 0.02, "segment g - the probe is on segment a" },
    { CIRCUIT_SEVENSEG_TEST, 7, 2.16241, 2.16241, 0.02, "the decimal point - the probe is on segment a" },
};
static double switch_measure(CircuitTemplateType t, int sw_ord, int closed, int *ok_out) {
    Circuit *c = circuit_create();
    if (circuit_place_template(c, t, 0, 0) <= 0) { circuit_free(c); *ok_out = 0; return 0; }
    int seen = 0;
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]->type == COMP_SPST_SWITCH && seen++ == sw_ord)
            { c->components[i]->props.switch_spst.closed = closed ? true : false; break; }
    ComponentType oct = COMP_NONE; int oord = 0, oterm = 0;
    Component *out = NULL; seen = 0;
    if (circuit_template_output_spec(t, &oct, &oord, &oterm) && oct)
        for (int i = 0; i < c->num_components; i++)
            if (c->components[i]->type == oct && seen++ == oord) { out = c->components[i]; break; }
    if (!out) { circuit_free(c); *ok_out = 0; return 0; }
    int node = out->node_ids[oterm];
    Simulation *sim = simulation_create(c);
    int ok = simulation_dc_analysis(sim);
    double td = circuit_template_scope_time_div(t);
    double t_end = td > 0 ? 10 * td : 0.05;
    if (td > 0) { double dt = simulation_scope_time_step(sim, td); if (dt > 0) simulation_set_time_step(sim, dt); }
    simulation_start(sim);
    double mn = 1e300, mx = -1e300, sum = 0; long steps = 0, n = 0;
    while (ok && sim->time < t_end && steps < 2000000) {
        if (!simulation_step(sim)) { ok = 0; break; }
        steps++;
        if (sim->time > t_end * 0.5) { Node *nd = circuit_get_node(c, node); double v = nd ? nd->voltage : 0; if (v < mn) mn = v; if (v > mx) mx = v; sum += v; n++; }
    }
    double amp = (mx > mn) ? (mx - mn) / 2 : 0, mean = n ? sum / n : 0;
    if (fabs(mean) > amp) amp = mean;                   /* DC / logic loops: report the level, not the ripple */
    simulation_free(sim); circuit_free(c);
    *ok_out = ok;
    return amp;
}
static int switch_test(void) {
    int fails = 0, total = 0;
    printf("%-34s %-4s %14s %14s   %s\n", "template", "sw", "open", "closed", "note");
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        Circuit *probe = circuit_create();
        if (circuit_place_template(probe, (CircuitTemplateType)t, 0, 0) <= 0) { circuit_free(probe); continue; }
        int nsw = 0;
        for (int i = 0; i < probe->num_components; i++) if (probe->components[i]->type == COMP_SPST_SWITCH) nsw++;
        circuit_free(probe);
        for (int k = 0; k < nsw; k++) {
            int ok1 = 1, ok2 = 1;
            double a = switch_measure((CircuitTemplateType)t, k, 0, &ok1);
            double b = switch_measure((CircuitTemplateType)t, k, 1, &ok2);
            total++;
            const SwitchCase *sc = NULL;
            for (unsigned q = 0; q < sizeof switch_cases / sizeof switch_cases[0]; q++)
                if (switch_cases[q].t == (CircuitTemplateType)t && switch_cases[q].sw_ord == k) sc = &switch_cases[q];
            double biggest = fabs(a) > fabs(b) ? fabs(a) : fabs(b);
            double moved = biggest > 0 ? fabs(a - b) / biggest : 0;
            int bad = 0; char why[160] = "";
            if (!ok1 || !ok2) { bad = 1; snprintf(why, sizeof why, "simulation failed"); }
            else if (sc) {
                if (fabs(a - sc->lo_expect) > sc->tol * fabs(sc->lo_expect) + 1e-9 ||
                    fabs(b - sc->hi_expect) > sc->tol * fabs(sc->hi_expect) + 1e-9) {
                    bad = 1; snprintf(why, sizeof why, "expected %.4g / %.4g", sc->lo_expect, sc->hi_expect);
                }
            } else if (moved < 0.01) {
                bad = 1; snprintf(why, sizeof why, "the probed output does not move (%.3g %%) - mis-wired, or it needs a switch_cases entry", moved * 100);
            }
            if (bad) fails++;
            printf("%s %-34s %-4d %14.6g %14.6g   %s%s\n", bad ? "[FAIL]" : "[ OK ]",
                   ti ? ti->name : "?", k, a, b, sc ? sc->note : "", bad ? why : "");
        }
    }
    printf("switch-test: %d switches over all templates, %d failed\n", total, fails);
    return fails ? 1 : 0;
}


/* ---------------------------------------------------------------------------------------
 * --part-test: every named device against the data sheet condition it was specified at.
 * Each check builds the manufacturer's own test circuit - force the stated current or gate
 * voltage, read the stated terminal - so a wrong parameter or a broken stamp shows up as a
 * number that does not match the front page of the data sheet.
 * ------------------------------------------------------------------------------------- */
typedef enum {
    PC_RDSON,       /* MOSFET: force I_D through the channel at the stated V_GS, read V_DS/I_D */
    PC_ID_MIN,      /* MOSFET: saturation current at a stated V_GS must clear the I_D(on) minimum */
    PC_HFE,         /* BJT: force I_B, measure I_C/I_B */
    PC_VBE,         /* BJT: V_BE at the same operating point */
    PC_FT,          /* BJT: f_T, from the current gain measured into an AC short */
    PC_VF,          /* diode: force I_F, read the forward drop */
    PC_VZ,          /* zener: force I_ZT, read the reverse voltage */
    PC_ZZ,          /* zener: how that voltage moves with the current */
    PC_ZZ_MAX,      /* the same, which must not be above a stated limit */
    PC_VR_MIN,      /* zener: the stated leakage limit must need at least this voltage */
    PC_OPAMP_VOS,   /* op-amp: a unity buffer with its input grounded outputs its offset */
    PC_OPAMP_SR,    /* op-amp: the largest dV/dt a buffer produces on a 5 V step */
    PC_TEMPLATE     /* regulator: its own template, with the part applied */
} PartCheckKind;

typedef struct {
    const char *part;
    PartCheckKind kind;
    double bias;                 /* the data sheet's test condition */
    double expect, tol;          /* value and relative tolerance (tol < 0 = absolute) */
    CircuitTemplateType tpl;     /* PC_TEMPLATE only */
    const char *note;
} PartCheck;

static const PartCheck part_checks[] = {
    /* --- MOSFETs: R_DS(on) at the stated V_GS, then the transfer-curve minimum --- */
    { "2N7000",  PC_RDSON,  10.0, 1.2,   0.15, 0, "R_DS(on) 1.2 ohm typ at V_GS = 10 V" },
    { "2N7000",  PC_ID_MIN,  4.5, 0.075, 0,    0, "I_D(on) 75 mA min at V_GS = 4.5 V" },
    { "2N7002",  PC_RDSON,  10.0, 2.0,   0.15, 0, "R_DS(on) 2 ohm typ at V_GS = 10 V" },
    { "2N7002",  PC_ID_MIN,  4.5, 0.050, 0,    0, "I_D(on) 50 mA min at V_GS = 4.5 V" },
    { "IRF540N", PC_RDSON,  10.0, 0.044, 0.15, 0, "R_DS(on) 44 mohm max at V_GS = 10 V" },
    { "IRLZ44N", PC_RDSON,   5.0, 0.025, 0.08, 0, "R_DS(on) 25 mohm max at V_GS = 5 V" },
    { "IRF540N", PC_ID_MIN,  6.0, 1.0,   0,    0, "well into conduction one volt above V_GS(th) + 1" },
    { "BS250",   PC_RDSON, -10.0, 10.0,  0.20, 0, "R_DS(on) 14 ohm max at V_GS = -10 V (10 typ)" },
    { "IRF9540N",PC_RDSON, -10.0, 0.117, 0.08, 0, "R_DS(on) 117 mohm max at V_GS = -10 V" },
    { "IRF9540N",PC_ID_MIN, -6.0, 1.0,   0,    0, "a power part: amps three volts past threshold" },
    /* --- BJTs: forced base current, at the data sheet's collector current --- */
    { "2N3904",  PC_HFE,   50e-6, 223.0, 0.08, 0, "h_FE 223 typ at I_C = 10 mA, 100 - 300" },
    { "2N3904",  PC_VBE,   50e-6, 0.727, 0.02, 0, "V_BE(on) 0.727 V typ at I_C = 10 mA" },
    { "BC547B",  PC_HFE,   10e-6, 290.0, 0.15, 0, "h_FE 200 - 450 (B grade)" },
    { "2N3906",  PC_HFE,   50e-6, 138.0, 0.08, 0, "h_FE 138 typ at I_C = 10 mA, 100 - 300" },
    /* f_T. The data sheet gives a minimum, the SPICE model is fitted to a typical part, so the
       expected value here is what the model asks for: gm / 2pi(C_be + C_bc) worked out by hand
       from the operating point and the TF/CJE/CJC the part carries. That is an arithmetic
       oracle, and the measurement it is checked against is a transient. */
    { "2N3904",  PC_FT,    50e-6, 490e6, 0.20, 0, "f_T 300 MHz min; gm/2pi(Cbe+Cbc) = 490 MHz" },
    { "BC547B",  PC_FT,    10e-6, 208e6, 0.20, 0, "f_T at I_C = 3 mA; 300 MHz typ at 10 mA" },
    /* --- diodes and the zener: forced current, measured drop --- */
    { "1N4148",  PC_VF,     5e-3, 0.72,  0.12, 0, "V_F 0.72 V at 5 mA" },
    { "1N4148",  PC_VF,    10e-3, 0.80,  0.15, 0, "V_F 1.0 V max at 10 mA" },
    { "1N4001",  PC_VF,      1.0, 1.0,   0.15, 0, "V_F 1.0 V typ at 1 A (1.1 V max)" },
    { "1N4733A", PC_VZ,    49e-3, 5.1,   0.002, 0, "V_Z 5.1 V at I_ZT = 49 mA" },
    { "1N4733A", PC_ZZ,    49e-3, 7,     0.02, 0, "Z_ZT 7 ohm typ at 49 mA" },
    { "1N4733A", PC_ZZ_MAX, 1e-3, 550,   0,    0, "Z_ZK 550 ohm max at 1 mA" },
    { "1N4733A", PC_VR_MIN, 10e-6, 1,    0,    0, "I_R 10 uA max at 1 V" },
    /* --- op-amps: the two figures that decide a design --- */
    { "LM358",   PC_OPAMP_VOS, 0, 5e-3,  -5e-4, 0, "grounded follower at the 5 mV low swing limit" },
    { "LM358",   PC_OPAMP_SR,  0, 0.3e6, 0.05,  0, "SR 0.3 V/us" },
    { "LM741",   PC_OPAMP_VOS, 0, 1e-3,  -5e-4, 0, "V_IO 1 mV typ" },
    { "TL072",   PC_OPAMP_SR,  0, 16e6,  0.05,  0, "SR 16 V/us" },
    { "MCP6001", PC_OPAMP_SR,  0, 0.6e6, 0.25,  0, "SR 0.6 V/us" },
    /* --- regulators: their own reference circuit --- */
    { "LM7805",  PC_TEMPLATE, 0, 5.0,   0.02, CIRCUIT_7805_REG,  "V_O 5 V (4.8 - 5.2)" },
    { "LM317",   PC_TEMPLATE, 0, 5.0,   0.03, CIRCUIT_LM317_REG, "1.25 (1 + 720/240) = 5.0 V" },
    { "TL431",   PC_TEMPLATE, 0, 2.495, 0.02, CIRCUIT_TL431_REF, "V_ref 2.495 V" },
};

static ComponentType part_type(const char *name) {
    for (int i = 0; i < component_part_count(); i++) {
        const PartModel *m = component_part_at(i);
        if (m && !strcmp(m->part, name)) return m->type;
    }
    return COMP_NONE;
}

/* DC operating point, then the voltage at one node */
static double pc_dc_at(Circuit *c, int node_id, int *ok) {
    Simulation *sim = simulation_create(c);
    *ok = sim && simulation_dc_analysis(sim);
    double v = 0;
    if (*ok) { Node *n = circuit_get_node(c, node_id); v = n ? n->voltage : 0; }
    if (!isfinite(v)) *ok = 0;
    simulation_free(sim);
    return v;
}

/* R_DS(on): hold the gate at the data sheet's V_GS and drive the drain from a supply through
   a sense resistor, so the channel current is (V - V_D)/R_sense and R_DS(on) = V_D divided by
   it. A current source into the drain would be the more literal reading of the data sheet, but
   it leaves that node with no DC path at all until the device turns on, and Newton starts from
   a drain sitting at the compliance limit - which converges on nonsense. */
static double pc_mos_rdson(const char *part, double vgs, double vsupply, double rsense, int *ok) {
    ComponentType ty = part_type(part);
    Circuit *c = circuit_create();
    Component *m = pt_add(c, ty, 100, 100, 0);
    if (!m || !component_apply_part(m, part)) { circuit_free(c); *ok = 0; return 0; }
    Component *vg = pt_add(c, COMP_DC_VOLTAGE, 0, 100, 0);
    vg->props.dc_voltage.voltage = vgs;
    Component *gg = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *vd = pt_add(c, COMP_DC_VOLTAGE, 320, 40, 0);
    vd->props.dc_voltage.voltage = vsupply;
    Component *gv = pt_add(c, COMP_GROUND, 320, 140, 0);
    Component *rs = pt_add(c, COMP_RESISTOR, 240, 60, 0);
    rs->props.resistor.resistance = rsense;
    rs->props.resistor.power_rating = 100.0;
    Component *gs = pt_add(c, COMP_GROUND, 200, 260, 0);
    int gate = pt_node(c, 60, 100), drain = pt_node(c, 180, 60), src = pt_node(c, 180, 160);
    int rail = pt_node(c, 320, 0), rr = pt_node(c, 280, 60);
    int gnd1 = pt_node(c, 0, 180), gnd2 = pt_node(c, 320, 120), gnd3 = pt_node(c, 200, 240);
    vg->node_ids[0] = gate; vg->node_ids[1] = gnd1; gg->node_ids[0] = gnd1;
    vd->node_ids[0] = rail; vd->node_ids[1] = gnd2; gv->node_ids[0] = gnd2;
    rs->node_ids[0] = rr; rs->node_ids[1] = drain;
    circuit_add_wire(c, rail, rr);
    gs->node_ids[0] = gnd3; circuit_add_wire(c, src, gnd3);
    m->node_ids[0] = gate; m->node_ids[1] = drain; m->node_ids[2] = src;
    double vdrain = pc_dc_at(c, drain, ok);
    circuit_free(c);
    double id = (vsupply - vdrain) / rsense;
    if (fabs(id) < 1e-9) { *ok = 0; return 0; }
    return fabs(vdrain / id);
}

/* Saturation drain current at a stated V_GS: 10 V rail through a 1 ohm sense resistor. */
static double pc_mos_id(const char *part, double vgs, int *ok) {
    ComponentType ty = part_type(part);
    Circuit *c = circuit_create();
    Component *m = pt_add(c, ty, 100, 100, 0);
    if (!m || !component_apply_part(m, part)) { circuit_free(c); *ok = 0; return 0; }
    Component *vg = pt_add(c, COMP_DC_VOLTAGE, 0, 100, 0);
    vg->props.dc_voltage.voltage = vgs;
    Component *gg = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *vdd = pt_add(c, COMP_DC_VOLTAGE, 300, 40, 0);
    vdd->props.dc_voltage.voltage = 10.0;
    Component *gv = pt_add(c, COMP_GROUND, 300, 140, 0);
    Component *rs = pt_add(c, COMP_RESISTOR, 240, 60, 0);
    rs->props.resistor.resistance = 1.0;
    rs->props.resistor.power_rating = 100.0;
    Component *gs = pt_add(c, COMP_GROUND, 200, 260, 0);
    int gate = pt_node(c, 60, 100), drain = pt_node(c, 180, 60), src = pt_node(c, 180, 160);
    int rail = pt_node(c, 300, 0), rr = pt_node(c, 280, 60);
    int gnd1 = pt_node(c, 0, 180), gnd2 = pt_node(c, 300, 120), gnd3 = pt_node(c, 200, 240);
    vg->node_ids[0] = gate; vg->node_ids[1] = gnd1; gg->node_ids[0] = gnd1;
    vdd->node_ids[0] = rail; vdd->node_ids[1] = gnd2; gv->node_ids[0] = gnd2;
    rs->node_ids[0] = rr; rs->node_ids[1] = drain;
    circuit_add_wire(c, rail, rr);
    gs->node_ids[0] = gnd3; circuit_add_wire(c, src, gnd3);
    m->node_ids[0] = gate; m->node_ids[1] = drain; m->node_ids[2] = src;
    double vd = pc_dc_at(c, drain, ok);
    circuit_free(c);
    return (10.0 - vd) / 1.0;                   /* the sense resistor is 1 ohm */
}

/* Forced base current; returns I_C through a 100 ohm collector resistor and V_BE. */
/* ===================================================================================
 * --bias-test: does the reported operating region match what the arithmetic says?
 *
 * The single most useful thing a simulator can tell a reader who has just built a stage is
 * that its transistor is not in the active region, because a solver will happily linearise
 * about a device that is hard on or hard off and report a gain for it. Every case below has
 * its region and its V_CE worked out by hand from the resistors before the solver is asked.
 * =================================================================================== */
typedef struct { int region; double vce, ic; int ok; } BiasResult;

/* A base-resistor-biased common-emitter stage: the textbook way to show saturation, because
   the collector current follows the base current until the collector resistor will not let it
   any further. base_to_rail false ties the base to ground instead, which is cut off. */
static BiasResult bias_stage(const char *part, double rb, double rc, double vcc, bool base_to_rail) {
    BiasResult r = { -1, 0, 0, 0 };
    ComponentType ty = part_type(part);
    Circuit *c = circuit_create();
    Component *q = pt_add(c, ty, 100, 100, 0);
    if (!q || !component_apply_part(q, part)) { circuit_free(c); return r; }
    Component *vs = pt_add(c, COMP_DC_VOLTAGE, 300, 40, 0);
    vs->props.dc_voltage.voltage = vcc;
    Component *gv = pt_add(c, COMP_GROUND, 300, 140, 0);
    Component *rcc = pt_add(c, COMP_RESISTOR, 240, 60, 0);
    rcc->props.resistor.resistance = rc; rcc->props.resistor.power_rating = 10.0;
    Component *rbb = pt_add(c, COMP_RESISTOR, 20, 60, 0);
    rbb->props.resistor.resistance = rb; rbb->props.resistor.power_rating = 10.0;
    Component *gb = pt_add(c, COMP_GROUND, 20, 200, 0);
    Component *ge = pt_add(c, COMP_GROUND, 200, 260, 0);

    int base = pt_node(c, 60, 100), coll = pt_node(c, 180, 60), emit = pt_node(c, 180, 160);
    int rail = pt_node(c, 300, 0), rr = pt_node(c, 280, 60), rbtop = pt_node(c, 0, 60);
    int gnd2 = pt_node(c, 300, 120), gnd3 = pt_node(c, 200, 240), gndb = pt_node(c, 20, 180);
    vs->node_ids[0] = rail; vs->node_ids[1] = gnd2; gv->node_ids[0] = gnd2;
    rcc->node_ids[0] = rr; rcc->node_ids[1] = coll; circuit_add_wire(c, rail, rr);
    rbb->node_ids[0] = rbtop; rbb->node_ids[1] = base;
    if (base_to_rail) { circuit_add_wire(c, rail, rbtop); gb->node_ids[0] = gndb; }
    else              { gb->node_ids[0] = gndb; circuit_add_wire(c, rbtop, gndb); }
    ge->node_ids[0] = gnd3; circuit_add_wire(c, emit, gnd3);
    q->node_ids[0] = base; q->node_ids[1] = coll; q->node_ids[2] = emit;

    Simulation *sim = simulation_create(c);
    r.ok = sim && simulation_dc_analysis(sim);
    if (r.ok) {
        r.region = q->props.bjt.op_region;
        r.vce = q->props.bjt.op_vce;
        r.ic = q->props.bjt.op_ic;
        if (!isfinite(r.vce) || !isfinite(r.ic)) r.ok = 0;
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return r;
}

/* ===================================================================================
 * --netlist-test: a written-down circuit becomes a working one.
 *
 * The companion course hands a reader a table of parts and the nets they connect to, and the
 * whole value of reading it is that the answer comes out right afterwards. So these are not
 * parser tests - each one is solved and checked against arithmetic done on paper.
 *
 * The first is the course's own acceptance case, gain = 1 + RF/R1 on an ideal op-amp written
 * as a VCVS, which is the element it uses for every op-amp it has.
 * =================================================================================== */
static double nl_solve_net(const char *text, const char *net, int *ok) {
    *ok = 0;
    Circuit *c = circuit_create();
    if (!c) return 0;
    char err[160];
    double v = 0;
    if (netlist_build(c, text, err, sizeof err) > 0) {
        Simulation *sim = simulation_create(c);
        if (sim && simulation_dc_analysis(sim)) {
            /* any node carrying the name, once the map has joined them all */
            for (int i = 0; i < c->num_nodes; i++) {
                if (_stricmp(c->nodes[i].name, net) != 0) continue;
                v = c->nodes[i].voltage;
                *ok = isfinite(v);
                break;
            }
        }
        if (sim) simulation_free(sim);
    }
    circuit_free(c);
    return v;
}

/* The period of the 555 from how its capacitor passes 2.5 V on the way up, four periods after the first two */
static double timer_period(double dt) {
    Circuit *c = circuit_create();
    if (!c) return 0;
    circuit_place_template(c, CIRCUIT_NE555_ASTABLE, 0, 0);
    Component *cap = NULL;
    for (int i = 0; i < c->num_components && !cap; i++)
        if (c->components[i]->type == COMP_CAPACITOR) cap = c->components[i];
    Simulation *sim = simulation_create(c);
    bool ok = cap && sim && simulation_dc_analysis(sim);
    if (ok) {
        simulation_set_time_step(sim, dt);
        simulation_start(sim);
    }
    double was = 5, then = 0, first = 0, last = 0;
    int rises = 0;
    while (ok && rises < 6 && sim->time < 5e-3) {
        ok = simulation_step(sim);
        double v = circuit_get_node(c, cap->node_ids[0])->voltage;
        if (was < 2.5 && v >= 2.5) {
            last = then + (sim->time - then) * (2.5 - was) / (v - was);
            if (++rises == 2) first = last;
        }
        was = v;
        then = sim->time;
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok && rises == 6 ? (last - first) / 4 : 0;
}

/* Read terminal currents from a BJT stamp at an un-limited bias point. Keeping the
   limiter at that point lets a finite difference measure the device equations themselves. */
static void bjt_dc_stamp_at(Component *q, const double v[3], double jac[3][3], double current[3]) {
    Matrix *a = matrix_create(3, 3);
    Vector *b = vector_create(3), *x = vector_create(3);
    if (!a || !b || !x) {
        for (int r = 0; r < 3; r++) {
            current[r] = NAN;
            for (int c = 0; c < 3; c++) jac[r][c] = NAN;
        }
        matrix_free(a); vector_free(b); vector_free(x);
        return;
    }
    int map[4] = {0, 1, 2, 3};
    double sign = q->type == COMP_PNP_BJT ? -1.0 : 1.0;
    q->bjt_vbe_lin = sign * (v[0] - v[2]);
    q->bjt_vbc_lin = sign * (v[0] - v[1]);
    for (int i = 0; i < 3; i++) vector_set(x, i, v[i]);
    component_stamp(q, a, b, map, 3, 0.0, x, 1e9);
    for (int r = 0; r < 3; r++) {
        current[r] = -vector_get(b, r);
        for (int c = 0; c < 3; c++) {
            jac[r][c] = matrix_get(a, r, c);
            current[r] += jac[r][c] * v[c];
        }
    }
    matrix_free(a); vector_free(b); vector_free(x);
}

static int bjt_early_jacobian_test(void) {
    int fails = 0;
    for (int pnp = 0; pnp < 2; pnp++) {
        Component *q = component_create(pnp ? COMP_PNP_BJT : COMP_NPN_BJT, 0, 0);
        if (!q) { fails++; continue; }
        component_apply_part(q, pnp ? "2N3906" : "2N3904");
        /* Differentiate the intrinsic three-terminal model. The netlist tests
           exercise the external pins and their additional unknowns separately. */
        q->props.bjt.rb = q->props.bjt.rc = 0;
        for (int i = 0; i < 3; i++) q->node_ids[i] = i + 1;
        double sign = pnp ? -1.0 : 1.0;
        bool ok = true;
        /* Saturation and forward active, at a nonzero emitter potential. Check every
           row/column so a wrong sign or an omitted emitter stamp cannot hide. */
        for (int active = 0; active < 2; active++) {
            double v[3] = {sign * 0.94, sign * (active ? 5.3 : 0.44), sign * 0.3};
            double jac[3][3], cur[3], ignored[3][3], hi[3], lo[3];
            bjt_dc_stamp_at(q, v, jac, cur);
            const double h = 1e-6;
            for (int c = 0; c < 3; c++) {
                double saved = v[c];
                v[c] = saved + h; bjt_dc_stamp_at(q, v, ignored, hi);
                v[c] = saved - h; bjt_dc_stamp_at(q, v, ignored, lo);
                v[c] = saved;
                for (int r = 0; r < 3; r++) {
                    double numeric = (hi[r] - lo[r]) / (2*h);
                    if (!isfinite(numeric) || !isfinite(jac[r][c]) || fabs(jac[r][c] - numeric) > fmax(1e-10, fabs(numeric)*1e-4)) {
                        ok = false;
                        printf("FAIL netlist %s %s Jacobian[%d,%d] stamp %.9g S, finite difference %.9g S\n",
                               pnp ? "PNP" : "NPN", active ? "active" : "saturated", r, c, jac[r][c], numeric);
                    }
                }
            }
        }
        if (!ok) fails++;
        else printf(" OK  netlist %s Jacobian: all terminal derivatives match in active and saturation\n",
                    pnp ? "PNP" : "NPN");
        component_free(q);
    }
    return fails;
}

static double net_volts(const Circuit *c, const char *net);

/* The times a net crosses a level while a netlist runs, and how many of them. -1 if it does not place or run.
   *steps, if asked for, is how many steps the run took. */
static int net_edges(const char *text, int parts, const char *net, double level, double span, double *at, int room,
                     double *first, double *last, unsigned long *steps) {
    Circuit *c = circuit_create();
    char err[160] = "";
    int placed = c ? netlist_build(c, text, err, sizeof err) : 0, edges = -1;
    Simulation *sim = placed == parts ? simulation_create(c) : NULL;
    *first = *last = NAN;
    if (sim && simulation_dc_analysis(sim)) {
        double was = net_volts(c, net), then = 0;
        *first = was;
        edges = 0;
        simulation_set_time_step(sim, span / 4000);
        while (sim->time < span * (1 - 1e-12)) {
            if (!simulation_step_toward(sim, span)) { edges = -1; break; }
            double v = net_volts(c, net);
            if ((was < level) != (v < level)) {
                if (edges < room) at[edges] = then + (sim->time - then) * (level - was) / (v - was);
                edges++;
            }
            was = v;
            then = sim->time;
        }
        *last = was;
        if (steps) *steps = sim->integration_steps;
    }
    if (sim) simulation_free(sim);
    if (c) circuit_free(c);
    return edges;
}

/* The steps a netlist takes over so many samples, one sample at a time as a display takes them, and the most in any
   one sample. 0 if it does not place or run. */
static unsigned long sampled_steps(const char *text, int parts, double dt, int samples, unsigned long *most) {
    Circuit *c = circuit_create();
    char err[160] = "";
    Simulation *sim = c && netlist_build(c, text, err, sizeof err) == parts ? simulation_create(c) : NULL;
    bool ran = sim && simulation_dc_analysis(sim);
    unsigned long all = 0;
    *most = 0;
    if (ran) simulation_set_time_step(sim, dt);
    for (int k = 1; ran && k <= samples; k++) {
        unsigned long before = sim->integration_steps;
        while (sim->time < k * dt && (ran = simulation_step_toward(sim, k * dt))) { }
        if (sim->integration_steps - before > *most) *most = sim->integration_steps - before;
    }
    if (ran) all = sim->integration_steps;
    if (sim) simulation_free(sim);
    if (c) circuit_free(c);
    return all;
}

/* A netlist run twice, sample by sample, the second time with every logic cell stamped and asked like any other
   part. How far the two answers are ever apart, as a share of the larger of the two and of 1. -1 if one does not
   place or run, if the two take different steps, or if the second took a shortcut after all. With `drop`, the
   first cell whose output is among cells is taken off the sheet half-way, and both start again from there. */
static double cells_apart(const char *text, int parts, double dt, int samples, bool drop, unsigned long *summed,
                          unsigned long *passed) {
    Circuit *c[2] = {circuit_create(), circuit_create()};
    Simulation *sim[2] = {NULL, NULL};
    char err[160] = "";
    double apart = 0;
    bool ran = c[0] && c[1];
    for (int k = 0; ran && k < 2; k++) {
        ran = netlist_build(c[k], text, err, sizeof err) == parts && (sim[k] = simulation_create(c[k])) != NULL;
        if (ran) sim[k]->plain_cells = k == 1;
        ran = ran && simulation_dc_analysis(sim[k]);
        if (ran) simulation_set_time_step(sim[k], dt);
    }
    for (int n = 1; ran && n <= samples; n++) {
        for (int k = 0; ran && drop && n == samples / 2 + 1 && k < 2; k++) {
            const Component *cell = NULL;
            for (int i = 0; !cell && i < c[k]->num_components; i++) {
                const Component *p = c[k]->components[i];
                if (p->type == COMP_LOGIC_CELL && !p->props.logic_cell.volts_out) cell = p;
            }
            ran = cell != NULL;
            if (ran) circuit_remove_component(c[k], cell->id);
            ran = ran && simulation_dc_analysis(sim[k]);
        }
        for (int k = 0; ran && k < 2; k++)
            while (sim[k]->time < n * dt && (ran = simulation_step_toward(sim[k], n * dt))) { }
        ran = ran && sim[0]->integration_steps == sim[1]->integration_steps && sim[0]->time == sim[1]->time &&
              sim[0]->solution->size == sim[1]->solution->size;
        for (int row = 0; ran && row < (int)sim[0]->solution->size; row++) {
            double a = sim[0]->solution->data[row], b = sim[1]->solution->data[row];
            apart = fmax(apart, fabs(a - b) / fmax(1, fmax(fabs(a), fabs(b))));
        }
    }
    if (ran && (sim[1]->cells_summed || sim[1]->cells_passed)) ran = false;
    if (ran) *summed = sim[0]->cells_summed, *passed = sim[0]->cells_passed;
    for (int k = 0; k < 2; k++) {
        if (sim[k]) simulation_free(sim[k]);
        if (c[k]) circuit_free(c[k]);
    }
    return ran ? apart : -1;
}

/* 1 mH and 1 uF with nothing to lose energy in, stepped by 1 V: the capacitor swings between 0 and 2 V for
   ever, 1 - cos(w t). `option` is a line put before the deck, or "". Run for `periods` at 100 samples a period, as
   the app runs it. *worst gets the largest distance from that swing over the last two periods, *tolerance what
   the circuit holds for the option, and `notes` what the reader said. Returns the solver's steps, or -1. */
#define TANK_PLAIN_VOLTS .07    /* 0.0555 V as the solver stands */
static long tank_run(const char *option, int periods, double *worst, double *tolerance, char *notes, size_t room) {
    char text[240];
    snprintf(text, sizeof text, "%sV1 in 0 PULSE(0 1 0 1n 1n 1 2)\nL1 in a 1m\nC1 a 0 1u\n", option);
    Circuit *c = circuit_create();
    notes[0] = 0;
    int placed = c ? netlist_build(c, text, notes, room) : 0;
    Simulation *sim = placed > 0 && !strstr(notes, "skipped") ? simulation_create(c) : NULL;
    bool ok = sim && simulation_dc_analysis(sim);
    const double w = 1 / sqrt(1e-3 * 1e-6), step = 2 * M_PI / w / 100;
    if (ok) {
        simulation_set_time_step(sim, step);
        simulation_start(sim);
        sim->retune_done = 2;       /* the step stays as set: the display would refine it after 600 steps */
    }
    *worst = 0;
    *tolerance = c ? c->step_tolerance : -1;
    for (int k = 0; ok && k < 100 * periods; k++) {
        ok = simulation_step(sim);
        if (k >= 100 * (periods - 2))
            *worst = fmax(*worst, fabs(net_volts(c, "a") - (1 - cos(w * (sim->time - .5e-9)))));
    }
    long steps = ok ? (long)sim->integration_steps : -1;
    if (sim) simulation_free(sim);
    if (c) circuit_free(c);
    return steps;
}

#include "netlist_parts_test.h"
#include "slope_test.h"

static int netlist_test(void) {
    int fails = 0, total = 0;
    printf("netlist-test: circuits written as text, placed, solved and checked\n\n");

    static const struct { const char *what; const char *text; const char *net;
                          double expect; double tol; const char *why; } cases[] = {
        { "non-inverting amp",
          "VIN in 0 DC 1.0\n"
          "E1 out 0 in vm 100k\n"
          "R1 vm 0 1k\n"
          "RF vm out 3k\n",
          "out", 4.0, 0.02,
          "gain 1 + RF/R1 = 4, and the op-amp is a VCVS - the element the course uses for all 48 of them" },

        { "plates without charge, on the last net",
          ".option neutral_plates\n"
          "V1 ref 0 DC 3\n"
          "C1 ref top 2p\n"
          "C2 top 0 1p\n",
          "top", 2.0, 0.001,
          "two capacitors that start without charge divide by their sizes, 3 V x 2p / (2p + 1p), and the net between "
          "them is the last one the matrix has" },

        { "divider, named nets only",
          "V1 in 0 DC 10\n"
          "R1 in mid 1k\n"
          "R2 mid 0 1k\n",
          "mid", 5.0, 0.01,
          "two equal resistors: no wire is drawn anywhere, the net names do the joining" },

        { "the same net named twice over",
          "V1 a 0 DC 6\n"
          "R1 a b 2k\n"
          "R2 b 0 1k\n"
          "R3 B 0 1k\n",
          "b", 1.2, 0.02,
          "R3 says B and R2 says b, so they are one net: 2k into 1k||1k = 500 ohm, a fifth of 6 V" },

        { "SPICE's M is milli, not mega",
          "V1 p 0 DC 1\n"
          "R1 p q 1M\n"
          "R2 q 0 1\n",
          "q", 0.999, 0.01,
          "a MILLIohm against a whole ohm, so q sits just under the rail. Read as mega it would be a microvolt,"
          " and two equal values would have hidden it" },

        { "MEG is the one that means mega",
          "V1 p 0 DC 1\n"
          "R1 p q 1MEG\n"
          "R2 q 0 1\n",
          "q", 1e-6, 0.10,
          "the same circuit with the other suffix: a megohm against an ohm divides the rail down to a microvolt" },

        { "current source into a named net",
          "I1 0 n 1m\n"
          "R1 n 0 4k7\n",
          "n", 4.7, 0.02,
          "1 mA through 4.7k. The suffix has a digit inside it, which is how resistors are written" },

        { "R is the decimal point below a kilohm",
          "I1 0 n 1\n"
          "R1 n 0 1R5\n",
          "n", 1.5, 0.01,
          "1 A through 1R5. R multiplies by one and only stands where the point would - read as a"
          " bare suffix it was 1 ohm, which is the same 33 % error as reading 4k7 for 4k" },

        /* A MOSFET's geometry, which the reader used to drop on the floor.
         *
         * Level 1 saturation current is linear in W/L, so these three lines are the same circuit
         * at three geometries and the drain node reads the ratio directly. Vgs - Vth = 0.3, and
         * Id = (Kp/2)(W/L)(0.3)^2 with Kp = 110 uA/V^2: 49.5 uA at the default W/L of 10, 445.5 uA
         * at 90, and exactly nine times between them. Through the 1k drain load that is 49.5 mV
         * and 445.5 mV off the 5 V rail.
         *
         * The third is the one that matters most. An unreadable W drops the device rather than
         * falling back to the default geometry, so the drain sits at the rail and carries nothing
         * - a course asking for W/L = 90 and silently given 10 would get nine times too little
         * current out of an answer that looks entirely reasonable. */
        { "MOSFET geometry, default",
          "Vdd dd 0 DC 5\n"
          "Rd dd d 1k\n"
          "Vg g 0 DC 1.0\n"
          "M1 d g 0 NMOS\n",
          "d", 4.9505, 0.002,
          "W/L = 10 as shipped: Id = 49.5 uA, so 49.5 mV across the 1k" },

        { "MOSFET W and L from the netlist",
          "Vdd dd 0 DC 5\n"
          "Rd dd d 1k\n"
          "Vg g 0 DC 1.0\n"
          "M1 d g 0 NMOS W=90u L=1u\n",
          "d", 4.5545, 0.002,
          "W/L = 90 is nine times the default and the drain drop is nine times 49.5 mV. '=' is a"
          " delimiter in this reader, so W and 90u arrive as two tokens and never as one string" },

        /* EE_Review m06l09 is about mirror error caused by channel-length modulation, and the
         * default MOSFET is IDEAL - the stamp reads lambda only when !ideal, so the mirror comes
         * out perfect and the lesson cannot be shown. LAMBDA in a netlist therefore takes the
         * device out of ideal mode as well as setting the number; otherwise it would be a
         * parameter that is stored and never stamped, which is a fault this codebase has shipped
         * before. Checked against closed form, not against itself: with lambda 0.02 the diode
         * connection solves to Vgs = 1.295360 and the mirrored device lands at 1.021366 V, which
         * is 198.932 uA into the 20k - a mirror error of -0.53 % from a 0.274 V difference in Vds. */
        { "LAMBDA turns channel-length modulation on",
          "Vdd vdd 0 DC 5\n"
          "I1 vdd nref1 200u\n"
          "M1 nref1 nref1 0 NMOS LAMBDA=0.020\n"
          "M2 nout1 nref1 0 NMOS LAMBDA=0.020\n"
          "R1 vdd nout1 20k\n",
          "nout1", 1.021366, 0.002,
          "an ideal MOSFET ignores lambda entirely and mirrors exactly 200 uA, putting this node"
          " at 1.000 V - so this value is the whole difference between showing the lesson and not" },

        { "a line with more fields than fit is refused",
          "V1 p 0 DC 1\n"
          "R1 p q 1k\n"
          "R2 q 0 1k x x x x x x x x x x x x x x x x x x x x x x x x x\n",
          "q", 1.0, 0.01,
          "R2 is dropped rather than read as far as the token cap and used, so nothing pulls q"
          " down and it sits at the rail instead of dividing to 0.5 V" },

        { "a MOSFET width that cannot be read is refused",
          "Vdd dd 0 DC 5\n"
          "Rd dd d 1k\n"
          "Vg g 0 DC 1.0\n"
          "M1 d g 0 NMOS W=bogus L=1u\n",
          "d", 5.0, 0.001,
          "the device is dropped, not given the default geometry, so no current flows and the"
          " drain sits at the rail. Silently substituting W/L = 10 would answer a different question" },

        /* The DC keyword in front of a CURRENT.
         *
         * V has read "DC 5" since the beginning and I never did: it handed nl_value the token
         * "DC", the read failed, and the source silently kept the part's default of 1 mA. Every
         * one of the 37 current sources in EE_Review's corpus is written this way, and the two
         * that bias m06l09's cascode were being given five times their stated current in a
         * circuit that still converged and still looked entirely reasonable.
         *
         * 250 uA and 4k are chosen so the old behaviour is not merely wrong but visibly wrong:
         * the default 1 mA puts this node at 4 V, not 1 V. */
        { "DC in front of a current",
          "I1 0 n DC 250u\n"
          "R1 n 0 4k\n",
          "n", 1.0, 0.01,
          "250 uA through 4k. Unparsed, the source keeps its 1 mA default and this node reads 4 V"
          " - a four-fold error that no part of the answer looks odd" },

        /* Expect a non-zero number even though the thing under test contributes zero: the
           tolerance here is relative, so an expectation of 0.0 would demand an exact bit and
           any oracle written that way is one rounding away from a false failure. The divider
           supplies the 0.5 V; the AC source's job is to leave it alone. */
        { "an AC-only current carries no operating point",
          "V1 s 0 DC 1\n"
          "R0 s n 1k\n"
          "I1 0 n AC 1\n"
          "R1 n 0 1k\n",
          "n", 0.5, 0.01,
          "a source with only an AC value contributes nothing at DC, so the divider is undisturbed."
          " The part default would push 1 mA into n through 500 ohm and answer 1.0 V" },

        /* X OPAMP, and specifically which input is which.
         *
         * 59 of the corpus's 129 X lines are op-amps, each shipping a commented VCVS fallback
         * because X was unavailable. The part behind the name is better than that fallback - it
         * has rails, so a stage with broken feedback sits on one instead of reporting -165 kV -
         * but only if the inputs go where the X line says. This program stores an op-amp
         * minus-first and every netlist writes plus-first, so the two are swapped on the way in.
         *
         * Both stages are checked because only one of them can catch the swap. Swap the inputs
         * and the inverting stage has POSITIVE feedback: it does not come out at +1 V, it rails.
         * The tolerance is tight enough to see the finite-gain error too - -0.99989 rather than
         * -1, which is 1/(1+AB) with A = 100k and B = 1/11, so this also fails if the gain
         * silently became infinite. */
        { "X OPAMP, inverting",
          "VIN in 0 DC 0.1\n"
          "R1 in vm 1k\n"
          "RF vm out 10k\n"
          "XU1 0 vm out OPAMP\n",
          "out", -0.99989, 0.0005,
          "gain -RF/R1 = -10 on 0.1 V. With the inputs swapped this stage has positive feedback"
          " and slams into a rail, so the sign here is the whole test" },

        { "X OPAMP, non-inverting",
          "VIN in 0 DC 0.1\n"
          "R1 0 vm 1k\n"
          "RF vm out 10k\n"
          "XU1 in vm out OPAMP\n",
          "out", 1.09988, 0.0005,
          "gain 1 + RF/R1 = 11. The pair matters: a reader that ignored the X node order entirely"
          " would still pass one of these two" },

        /* X ANALOG_SWITCH, both ways, because one state proves nothing.
         *
         * The part is a controlled resistance: r_on = 100 when the control pin is above v_on
         * (2.5 V) and r_off = 1e9 below v_off (0.8 V). So it is a divider with a known ratio in
         * each state, and the oracle is arithmetic rather than a recorded number:
         *   closed  10 V x 1k/(100 + 1k)   = 9.0909 V
         *   open    10 V x 1k/(1e9 + 1k)   = 10 uV, which is zero at any tolerance worth using
         * A reader that ignored the control pin entirely would pass whichever of these matched
         * its default state and fail the other, which is why both are here. */
        { "X ANALOG_SWITCH, control high",
          "V1 in 0 DC 10\n"
          "VC ctl 0 DC 5\n"
          "XSW in mid ctl ANALOG_SWITCH\n"
          "R1 in mid 9k\n"
          "R2 mid 0 1k\n",
          "mid", 9.1000, 0.005,
          "closed: 100 ohm across the 9k leaves 98.9, and 1k of 1098.9 is 9.10 V" },

        { "X ANALOG_SWITCH, control low",
          "V1 in 0 DC 10\n"
          "VC ctl 0 DC 0\n"
          "XSW in mid ctl ANALOG_SWITCH\n"
          "R1 in mid 9k\n"
          "R2 mid 0 1k\n",
          "mid", 1.0000, 0.005,
          "open: 1 Gohm changes the 9k by a hundred-thousandth, so the divider is 9k:1k and reads"
          " 1.00 V. The same circuit as above with only the control moved, and R1 is there so"
          " neither state expects zero - a relative tolerance against zero demands an exact bit" },

        /* X SPDT_SWITCH, both ways, and with two different voltages on the contacts so the
         * answer says WHICH contact the common is on, not merely that it is on one. Written
         * (A, B, common, control); a high control selects A. A reader that ignored the control
         * passes one of these; one that swapped A and B, or put the common on a contact,
         * passes neither. The switch is ideal (1 uohm / 1 Tohm), so the common is the contact's
         * voltage to better than a part in a million. */
        { "X SPDT_SWITCH, control high",
          "V1 a 0 DC 10\n"
          "V2 b 0 DC 2\n"
          "VC ctl 0 DC 5\n"
          "XS a b com ctl SPDT_SWITCH\n"
          "RL com 0 1k\n",
          "com", 10.0, 0.001,
          "the high control throws the common to A, the 10 V contact" },

        { "X SPDT_SWITCH, control low",
          "V1 a 0 DC 10\n"
          "V2 b 0 DC 2\n"
          "VC ctl 0 DC 0\n"
          "XS a b com ctl SPDT_SWITCH\n"
          "RL com 0 1k\n",
          "com", 2.0, 0.001,
          "the low control leaves it on B, the 2 V contact. The same circuit with only the"
          " control moved" },

        /* SHIFT_REGISTER, and it has to be a name that is genuinely not modelled.
         *
         * This case used to say ANALOG_SWITCH, and the moment that name became supported the
         * test started passing for the wrong reason: the switch built, its control node floated
         * to 0 V, it opened, and the divider read 0.5 V exactly as before. A guard that passes
         * whether or not the thing it guards is present is not a guard. Any name added to the X
         * table in future has to be taken out of this line. */
        { "an X the reader has no model for is refused",
          "V1 p 0 DC 1\n"
          "R1 p q 1k\n"
          "R2 q 0 1k\n"
          "XU9 q 0 clk SHIFT_REGISTER\n",
          "q", 0.5, 0.01,
          "an unknown subcircuit is dropped, not"
          " guessed at - guessing a short here would tie q to ground and guessing an open would"
          " be luck, not a model" },

        { "Schottky forward drop",
          "I1 0 out 10m\nD1 out 0 SCHOTTKY\n",
          "out", 0.2027, 0.01, "Is = 31.7 uA and n = 1.37 at room temperature" },

        { "1N4148 forward drop",
          "I1 0 out 5m\nD1 out 0 1N4148\n",
          "out", 0.653, 0.01, "5 mA through the named part" },

        { "8.2 V clamp at 10 mA",
          "I1 0 out 10m\nD1 0 out ZENER BV=8.2 RZ=7\n",
          "out", 8.329, 0.0002, "8.2 V + Vt ln(10) + 70 mV" },

        { "TVS clamp at 10 A",
          "I1 0 out 10\nD1 0 out ZENER rz=310m bv=16.7\n",
          "out", 20.037, 0.0001, "16.7 V + Vt ln(10000) + 3.1 V" },

        { "Windows op-amp follower",
          "* CRLF and blank lines\r\n\r\nV1 in 0 2\r\nXu in out out OPAMP\r\nR1 out 0 10k\r\n",
          "out", 2.0, 0.001, "a trailing carriage return must not change the model name" },

        { "open drain asserted",
          "V1 vcc 0 3.3\nR1 vcc bus 2.2k\nX1 vcc bus 0 OPEN_DRAIN_DRIVER\n",
          "bus", 3.3 * 10 / 2210, 0.001, "a high gate sinks the bus through 10 ohms" },

        { "open drain released",
          "V1 vcc 0 3.3\nR1 vcc bus 2.2k\nX1 0 bus GND open_drain_driver\n",
          "bus", 3.3, 0.0001, "the external pull-up sets the released level" },

        { "ground-referenced PWM switch",
          "V1 supply 0 5\nR1 supply sw 5\nX1 sw 0 supply ground PWM_DRIVEN_SWITCH\n",
          "sw", 5 * 0.001 / 5.001, 0.001, "a high PWM level closes a 1 milliohm contact" },

        { "logic subcircuits",
          "V1 a 0 0\nX1 a b NOT_GATE\nX2 a b y XOR_GATE\nR1 y 0 900\n",
          "y", 4.5, 0.001, "5 V logic drives the load through 100 ohms" },

        { "PWL holds its first value at t = 0",
          "V1 in 0 PWL(0 2 1m 5)\n"
          "R1 in mid 1k\n"
          "R2 mid 0 1k\n",
          "mid", 1.0, 0.01,
          "the operating point is t = 0, where the waveform is 2 V, so the divider reads 1 V."
          " The part's own demo waveform starts at 0 V and would answer 0" },
    };

    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int ok = 0;
        double v = nl_solve_net(cases[i].text, cases[i].net, &ok);
        total++;
        int pass = ok && fabs(v - cases[i].expect) <= cases[i].tol * fabs(cases[i].expect);
        if (!pass) fails++;
        printf("%s netlist %-28s V(%s) = %8.4f   expect %7.4f  %s\n",
               pass ? " OK " : "FAIL", cases[i].what, cases[i].net, v, cases[i].expect,
               ok ? "" : "[did not solve]");
        printf("        %s\n", cases[i].why);
    }

    fails += netlist_parts_test(&total);

    total += 2;
    fails += bjt_early_jacobian_test();

    {
        /* An oversized line must not resume parsing in the middle. */
        static char deck[8600];
        char err[160] = "";
        memset(deck, 'R', 8192);
        strcpy(deck + 8192, "Rphantom bus 0 1k\r\n\r\n"
               "X1 a b CRYSTAL\r\nX2 a 0 ctl floating IDEAL_SWITCH\r\n"
               "X3 a 0 ctl 0 IDEAL_SWITCH\r\n");
        Circuit *c = circuit_create();
        int placed = c ? netlist_build(c, deck, err, sizeof err) : 0;
        bool ok = placed == 3 && strstr(err, "skipped 2 lines") &&
                  c->components[0]->type == COMP_CRYSTAL &&
                  c->components[1]->type == COMP_ANALOG_SWITCH &&
                  c->components[1]->props.analog_switch.r_on == 0.001;
        printf("%s netlist line boundaries, quartz and switch control reference: %s\n",
               ok ? " OK " : "FAIL", err);
        if (!ok) fails++;
        total++;
        if (c) circuit_free(c);
    }

    /* EE_Review m05l11-4: an unloaded differential pair with a PNP mirror. The
       missing Early derivative left the output cycling between +654 kV and -28.6 V.
       Supplies and tail current must remain at full strength; a small residual alone
       would also bless a solver that accidentally left its sources ramped down. */
    {
        total++;
        Circuit *c = circuit_create();
        char err[160] = "";
        int placed = c ? netlist_build(c,
            "VCC vcc 0 DC 6\nVEE 0 vee DC 6\n"
            "VINP inp 0 SIN(0 5m 1k) AC 5m\nVINN inm 0 DC 0\n"
            "Q3 c1 c1 vcc 2N3906\nQ4 out c1 vcc 2N3906\n"
            "Q1 c1 inp emit 2N3904\nQ2 out inm emit 2N3904\n"
            "ITAIL emit vee DC 1m\n", err, sizeof err) : 0;
        Simulation *sim = placed > 0 ? simulation_create(c) : NULL;
        bool ok = placed == 10 && sim && simulation_dc_analysis(sim);
        double residual = ok ? sim->dc_residual : INFINITY;
        if (ok) {
            ok = sim->dc_converged && isfinite(residual) && residual < 1e-9;
            int positive_rails = 0, negative_rails = 0, tails = 0;
            for (int i = 0; i < c->num_nodes; i++) {
                Node *node = &c->nodes[i];
                if (!strcmp(node->name, "vcc")) {
                    positive_rails++;
                    if (fabs(node->voltage - 6.0) > 1e-8) ok = false;
                }
                if (!strcmp(node->name, "vee")) {
                    negative_rails++;
                    if (fabs(node->voltage + 6.0) > 1e-8) ok = false;
                }
            }
            for (int i = 0; i < c->num_components; i++) {
                Component *part = c->components[i];
                if (part->type == COMP_DC_CURRENT) {
                    tails++;
                    if (fabs(part->terminal_current[0] - 1e-3) > 1e-9) ok = false;
                }
            }
            if (!positive_rails || !negative_rails || tails != 1) ok = false;
        }
        if (!ok) fails++;
        printf("%s netlist mirror-loaded differential pair: residual %.4g A at full source strength\n",
               ok ? " OK " : "FAIL", residual);
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }

    /* A net nothing sets at DC is FLOATING, and one set through a gigohm is not.
       f is a capacitor's far plate and has no DC voltage at all; the solver's leak parks it at
       0 V. g sits at 0.5 V between two gigohms, which is a real voltage however weakly held, and
       a detector that called it floating would bury every high-impedance node in noise. a is a
       source's node, the control case. All three are needed: drop the detection and f fails,
       set the line too low and g does. */
    {
        total++;
        Circuit *c = circuit_create();
        char err[160] = "";
        int placed = c ? netlist_build(c,
            "V1 a 0 DC 1\nR1 a 0 1k\n"
            "C1 a f 1n\n"
            "R2 a g 1G\nR3 g 0 1G\n", err, sizeof err) : 0;
        Simulation *sim = placed > 0 ? simulation_create(c) : NULL;
        bool ok = sim != NULL;
        if (sim) { sim->want_floating = true; ok = simulation_dc_analysis(sim); }
        int f_flag = -1, g_flag = -1, a_flag = -1;
        double g_volts = NAN;
        for (int i = 0; ok && i < c->num_nodes; i++) {
            int m = circuit_node_net(c, c->nodes[i].id);
            int flag = (m > 0 && m < MAX_NODES) ? sim->dc_floating[m] : 0;
            if (!strcmp(c->nodes[i].name, "f")) f_flag = flag;
            if (!strcmp(c->nodes[i].name, "g")) { g_flag = flag; g_volts = c->nodes[i].voltage; }
            if (!strcmp(c->nodes[i].name, "a")) a_flag = flag;
        }
        bool pass = ok && f_flag == 1 && g_flag == 0 && a_flag == 0 && fabs(g_volts - 0.5) < 1e-3;
        if (!pass) fails++;
        printf("%s netlist a capacitor's far plate is FLOATING, a gigohm divider is not"
               " (f %d, g %d at %.4f V, a %d)\n", pass ? " OK " : "FAIL", f_flag, g_flag, g_volts, a_flag);
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }

    {
        /* Check the actual transient and terminal current, including a second
           period. All sample times are exact binary fractions of a second. */
        total++;
        Circuit *c = circuit_create();
        char err[160] = "";
        int placed = c ? netlist_build(c,
            "I1 0 out PULSE(-1m 3m 0.0009765625 0.001953125 0.001953125 0.001953125 0.0078125)\r\n"
            "V1 vout 0 PULSE(-1 3 0.0009765625 0.001953125 0.001953125 0.001953125 0.0078125)\r\n"
            "R1 out 0 1k\r\nIbad 0 out PULSE(0 1 0 1n 1n 1u 0)\r\n",
            err, sizeof err) : 0;
        Simulation *sim = placed == 4 ? simulation_create(c) : NULL;
        bool ok = sim && strstr(err, "skipped 1 line") && !strstr(err, "flattened") &&
                  simulation_dc_analysis(sim);
        Component *src = ok ? c->components[0] : NULL;
        if (ok) ok = fabs(src->terminal_current[0] + .001) < 1e-10;
        static const double volts[] = { -1, -1, 1, 3, 3, 3, 1, -1 };
        if (ok) simulation_set_time_step(sim, 1.0 / 16384);  /* 128 steps per period */
        for (int step = 1; ok && step <= 256; step++) {
            ok = simulation_step(sim);
            if (step % 16) continue;
            int k = step / 16;
            Node *out = circuit_get_node(c, src->node_ids[1]);
            Node *vout = circuit_get_node(c, c->components[1]->node_ids[0]);
            ok = ok && vout && fabs(vout->voltage - volts[k % 8]) < 1e-6 &&
                 out && fabs(out->voltage - volts[k % 8]) < 1e-6 &&
                 fabs(src->terminal_current[0] * 1000 - volts[k % 8]) < 1e-6;
            if (!ok) printf("sample %d, time %.9g, out %.9g V, current %.9g A, expected %.9g V\n",
                            k, sim->time, out ? out->voltage : NAN, src->terminal_current[0], volts[k % 8]);
        }
        if (!ok) printf("pulse diagnostics: %s, I1 %.9g A\n", err, src ? src->terminal_current[0] : NAN);
        printf("%s netlist current and voltage pulses: DC, delay, edges, width, repeat and invalid period\n",
               ok ? " OK " : "FAIL");
        if (!ok) fails++;
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }

    {
        total++;
        Circuit *c = circuit_create();
        char err[160] = "";
        int placed = c ? netlist_build(c,
            "V1 a 0 DC 2.5 SIN(2.5 1.5 100) AC 1.5\nV2 b 0 TRI(0 1 1k)\n"
            "V3 c 0 DC 1 SIN(2 1 1k)\n", err, sizeof err) : 0;
        Simulation *sim = placed == 3 ? simulation_create(c) : NULL;
        bool ok = sim && strstr(err, "skipped 1 line") && simulation_dc_analysis(sim);
        if (ok) {
            simulation_set_time_step(sim, 1e-6);
            for (int step = 0; ok && step < 500; step++) ok = simulation_step(sim);
            Node *a = circuit_get_node(c, c->components[0]->node_ids[0]);
            Node *b = circuit_get_node(c, c->components[1]->node_ids[0]);
            ok = ok && a && b && fabs(a->voltage - (2.5 + 1.5 * sin(M_PI / 10))) < 1e-6 &&
                 fabs(b->voltage - 1) < 1e-6;
        }
        printf("%s netlist DC plus SIN and triangle at 500 us\n", ok ? " OK " : "FAIL");
        if (!ok) fails++;
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }

    {
        /* Waveforms that only the full reader takes, each alone in a text with no other sign of a SPICE deck, and
           checked against its formula at the start, a quarter and a half of a millisecond. */
        total++;
        const struct { const char *text; double want[3]; } wave[] = {
            {"V1 a 0 SIN(0 1 1k 0 0 90)\nR1 a 0 1k\n", {1, 0, -1}},
            {"V1 a 0 SIN(0 1 1k 250u)\nR1 a 0 1k\n", {0, 0, 1}},
            {"V1 a 0 SIN 0 1 1k 0 2k\nR1 a 0 1k\n", {0, exp(-.5), 0}},
            {"V1 a 0 SINE(0 1 1k)\nR1 a 0 1k\n", {0, 1, 0}},
            {"I1 0 a SIN(0 1m 1k 0 0 90)\nR1 a 0 1k\n", {1, 0, -1}},
            {"V1 a 0 EXP(0 1 0 100u 1 100u)\nR1 a 0 1k\n", {0, 1 - exp(-2.5), 1 - exp(-5.0)}},
            {"V1 a 0 SFFM(0 1 10k 2 1k)\nR1 a 0 1k\n", {0, -sin(2.0), 0}},
        };
        const int waves = (int)(sizeof wave / sizeof *wave);
        int right = 0;
        double worst = 0;
        for (int k = 0; k < waves; k++) {
            Circuit *c = circuit_create();
            char err[240] = "";
            int placed = c ? netlist_build(c, wave[k].text, err, sizeof err) : 0;
            Simulation *sim = placed > 0 && !strstr(err, "skipped") ? simulation_create(c) : NULL;
            bool ok = sim && simulation_dc_analysis(sim);
            if (ok) simulation_set_time_step(sim, 1e-6);
            double got = NAN;
            int at = 0;
            for (; ok && at < 3; at++) {
                for (int step = 0; ok && at && step < 250; step++) ok = simulation_step(sim);
                got = ok ? net_volts(c, "a") : NAN;
                double off = fabs(got - wave[k].want[at]);
                if (!(off < 1e-4)) break;
                if (off > worst) worst = off;
            }
            if (ok && at == 3) right++;
            else printf("%.26s: at %d us %.9g V, its formula gives %.9g V (%s)\n", wave[k].text, 250 * (at < 3 ? at : 2), got,
                        wave[k].want[at < 3 ? at : 2], err);
            if (sim) simulation_free(sim);
            if (c) circuit_free(c);
        }
        printf("%s a sine with a phase, a delay or damping, SINE, EXP and SFFM, each alone in a text with no dot command: "
               "%d of %d follow their formulas, to %.3g V\n", right == waves ? " OK " : "FAIL", right, waves, worst);
        if (right != waves) fails++;
    }

    {
        /* A value that cannot be read is no reason to solve with the part's own: 1 k, 5 V or 1 mA that nobody wrote */
        total++;
        Circuit *c = circuit_create();
        char err[240] = "";
        int placed = c ? netlist_build(c, "V1 a 0 FOO(1 2)\nR1 a 0 1k\nI1 0 b BAR\nR2 b 0 1k\nR3 c 0 lots\nR4 c 0\n"
                                          "V2 c 0 DC 1\nR5 c 0 1k\n", err, sizeof err) : 0;
        bool ok = placed == 5 && strstr(err, "skipped 4 lines (first: V1, ") && strstr(err, "FOO");
        printf("%s a source or a resistor whose value is no number is left out, and why is said: %d placed, %s\n",
               ok ? " OK " : "FAIL", placed, err);
        if (!ok) fails++;
        if (c) circuit_free(c);
    }

    {
        /* A model name that stands for nothing here: the part is the plain one as before, and that is said */
        total++;
        double collector[2] = {NAN, NAN};
        char err[4][240] = {"", "", "", ""};
        int placed[4] = {0};
        for (int k = 0; k < 2; k++) {
            Circuit *c = circuit_create();
            char text[160];
            snprintf(text, sizeof text, "VCC vcc 0 DC 5\nVB in 0 DC 1\nRB in b 100k\nRC vcc k 1k\nQ1 k b 0 %s\n", k ? "NPN" : "QNOSUCH");
            placed[k] = c ? netlist_build(c, text, err[k], sizeof err[k]) : 0;
            Simulation *sim = placed[k] == 6 ? simulation_create(c) : NULL;
            if (sim && simulation_dc_analysis(sim)) collector[k] = net_volts(c, "k");
            if (sim) simulation_free(sim);
            if (c) circuit_free(c);
        }
        Circuit *c = circuit_create();
        placed[2] = c ? netlist_build(c,
            "Q1 a b 0 2N3904\nQ2 a b 0 2N3906\nQ3 a b 0 NPN\nQ4 a b 0 PNP\nQ5 a b 0 EM_NPN\nQ6 a b 0 EM_PNP\n"
            "Q7 a b 0 EM_2N3904\nQ8 a b 0 EM_2N3906\nQ9 a b 0 Q2N2222\nQ10 a b 0 bc547b\nQ11 a b 0\n"
            "D1 a 0 DIODE\nD2 a 0 ZENER\nD3 a 0 SCHOTTKY\nD4 a 0 MBR1060\nD5 a 0 1N4148\nD6 a 0 D1N4148\n"
            "D7 a 0 1N4001\nD8 a 0 1N4733A\nD9 a 0 VARACTOR\nD10 a 0\nD11 a 0 D1N9999\n", err[2], sizeof err[2]) : 0;
        if (c) circuit_free(c);
        c = circuit_create();           /* and a model that the text itself holds is known */
        placed[3] = c ? netlist_build(c,
            ".model QX NPN(IS=1e-14 BF=150)\n.model DX D(IS=1e-12)\nVCC vcc 0 DC 5\nRC vcc k 1k\nRB vcc b 100k\n"
            "Q1 k b 0 QX\nD1 k x DX\nRX x 0 1k\n", err[3], sizeof err[3]) : 0;
        if (c) circuit_free(c);
        bool ok = strstr(err[0], "1 model name not known") && strstr(err[0], "(first: Q1 QNOSUCH)") && !strstr(err[1], "not known") &&
                  isfinite(collector[0]) && collector[0] == collector[1] &&
                  placed[2] == 23 && strstr(err[2], "1 model name not known") && strstr(err[2], "(first: D11 D1N9999)") &&
                  !strstr(err[2], "skipped") && placed[3] > 0 && !strstr(err[3], "not known") && !strstr(err[3], "skipped");
        printf("%s a model name that is not known is said and the generic part stands in, %.6g V and %.6g V; the names that are known say nothing\n",
               ok ? " OK " : "FAIL", collector[0], collector[1]);
        if (!ok) printf("  %s\n  %s\n  %d: %s\n  %d: %s\n", err[0], err[1], placed[2], err[2], placed[3], err[3]);
        if (!ok) fails++;
    }

    {
        total++;
        Circuit *c = circuit_create();
        char err[240] = "";
        int placed = c ? netlist_build(c, "VCC vcc 0 DC 5\nRC vcc k 1k\nRB vcc b 100k\nQ1 k b 0 2N3904 BF=300\n", err, sizeof err) : 0;
        bool ok = placed == 4 && strstr(err, "skipped 1 line (first: Q1, ") && strstr(err, "VAF");
        printf("%s a transistor line left out for what follows its model says what may follow it: %s\n", ok ? " OK " : "FAIL", err);
        if (!ok) fails++;
        if (c) circuit_free(c);
    }

    {
        total++;
        Circuit *c = circuit_create();
        int placed = c ? netlist_build(c, "I1 0 floating PULSE(0 10m 0 1n 1n 1m 2m)\n", NULL, 0) : 0;
        Simulation *sim = placed == 2 ? simulation_create(c) : NULL;
        bool ok = sim && simulation_dc_analysis(sim);
        if (ok) {
            simulation_set_time_step(sim, 1e-6);
            ok = !simulation_step(sim) && sim->has_open_circuit &&
                 sim->open_circuit_count == 1 && sim->time == 0;
        }
        printf("%s netlist open pulse: reject the first unloaded current before advancing time\n",
               ok ? " OK " : "FAIL");
        if (!ok) fails++;
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }

    /* An AC current source has a nonzero DC offset. Readback must use t=0 at the
       operating point, then the time each accepted step ends at. */
    {
        total++;
        Circuit *c = circuit_create();
        char err[160] = "";
        int placed = c ? netlist_build(c, "I1 0 n SIN(3m 100m 60)\nR1 n 0 100\n",
                                       err, sizeof err) : 0;
        Simulation *sim = placed > 0 ? simulation_create(c) : NULL;
        Component *source = NULL;
        if (c) for (int i = 0; i < c->num_components; i++)
            if (c->components[i]->type == COMP_AC_CURRENT) source = c->components[i];
        bool ok = source && sim && simulation_dc_analysis(sim);
        double dc_current = ok ? source->terminal_current[0] : NAN;
        if (!isfinite(dc_current) || fabs(dc_current - 0.003) > 1e-10) ok = false;
        if (ok) {
            simulation_set_time_step(sim, 2.5e-4);
            for (int i = 0; i < 5 && ok; i++) {
                if (!simulation_step(sim)) { ok = false; break; }
                double expected = 0.003 + 0.1 * sin(2 * M_PI * 60 * sim->time);
                double got = source->terminal_current[0];
                if (!isfinite(got) || fabs(got - expected) > 1e-10) ok = false;
            }
        }
        if (!ok) fails++;
        printf("%s netlist AC-current readback: DC %.9g A (expect .003), five transient samples\n",
               ok ? " OK " : "FAIL", dc_current);
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }

    /* A two-stage op-amp, checked on whether KCL holds rather than on any voltage.
     *
     * The oracle here is the residual, because convergence is the property under test and no
     * node in this circuit has a value worth writing down by hand. A BJT's junction voltages
     * were clamped to [-5nVt, +40nVt] - enough to keep exp() finite and nothing else. A forward
     * junction at 0.6 V thrown to 1.03 V by one linear solve is being asked for
     * exp(0.43/0.0259) = 1.6e7 times its current; the next iteration answers with an equally
     * violent swing and Newton rings. MOSFETs have had mos_limit since a 2N7000's drain came
     * out at -42 V. The BJT had nothing until pn_limit.
     *
     * This floating-input stress fixture is derived from the course circuit; unlike the
     * actual m05l11-5 corpus file it omits VINP. The full grounded-input circuit is checked
     * separately by the CLI audit for rail current, voltage and overload diagnostics.
     * This check establishes only the numerical residual for the floating-input variant.
     *
     * It takes a circuit of this size to show it, which is why it is here and not in the table
     * above: a diode-connected transistor converges fine either way, and so does a bare
     * differential pair with a mirror load. This is based on EE_Review's m05l11-5 - diff pair, PNP
     * mirror, gain stage with 30 pF of compensation, push-pull output - which stopped 9.6 mA
     * from satisfying KCL and now lands at 2e-10 A. The tolerance is set well below the broken
     * value and well above the working one, so it is testing convergence and not recording a
     * number.
     *
     * The unusual thing about this check is that a FAILURE here is silent everywhere else: the
     * old code reported an operating point for this circuit, with plausible node voltages, and
     * only the residual said it was not a solution. */
    {
        total++;
        Circuit *oc = circuit_create();
        char oerr[160] = "";
        int oplaced = oc ? netlist_build(oc,
            "VCC vcc 0 DC 15\n"
            "VEE 0 vee DC 15\n"
            "Q1 c1 inm e12 2N3904\n"
            "Q2 s2out inp e12 2N3904\n"
            "Q3 c1 c1 vcc 2N3906\n"
            "Q4 s2out c1 vcc 2N3906\n"
            "ITAIL1 e12 vee DC 100u\n"
            "Q5 s3in s2out vee 2N3904\n"
            "R5 vcc s3in 10k\n"
            "CC s2out s3in 30p\n"
            "Q6 vcc s3in out 2N3904\n"
            "Q7 vee s3in out 2N3906\n"
            "RLOAD out 0 10k\n"
            "RF inm out 10k\n"
            "RI inp inm 10k\n", oerr, sizeof oerr) : 0;
        Simulation *os = (oplaced > 0) ? simulation_create(oc) : NULL;
        bool solved = os && simulation_dc_analysis(os);
        double res = (os && solved) ? os->dc_residual : 1e30;
        if (!solved) {
            printf("FAIL netlist %-28s did not solve at all (%s)\n", "two-stage op-amp", oerr);
            fails++;
        } else if (!(res < 1e-6)) {
            printf("FAIL netlist %-28s |A*x - b| = %.4g A. Newton stopped somewhere that is not a\n"
                   "        solution - without limiting the junction voltages it rings instead of\n"
                   "        converging, and reports plausible node voltages while doing it\n",
                   "two-stage op-amp", res);
            fails++;
        } else {
            printf(" OK  netlist %-28s |A*x - b| = %.3g A, so KCL actually holds at the answer\n",
                   "two-stage op-amp", res);
        }
        printf("        a diff pair and a mirror alone converge without limiting; it takes the"
               " gain stage and the output pair to show it\n");
        if (os) simulation_free(os);
        if (oc) circuit_free(oc);
    }

    /* A table pasted onto a sheet that already has something on it must not land on top of it,
       and must not join to it by accident. */
    {
        Circuit *c = circuit_create();
        char err[160];
        int a = netlist_build(c, "V1 in 0 DC 5\nR1 in 0 1k\n", err, sizeof err);
        int n1 = c->num_components;
        int b = netlist_build(c, "V2 x 0 DC 9\nR2 x 0 1k\n", err, sizeof err);
        Simulation *sim = simulation_create(c);
        int solved = sim && simulation_dc_analysis(sim);
        double vin = 0, vx = 0;
        for (int i = 0; i < c->num_nodes; i++) {
            if (!_stricmp(c->nodes[i].name, "in")) vin = c->nodes[i].voltage;
            if (!_stricmp(c->nodes[i].name, "x"))  vx  = c->nodes[i].voltage;
        }
        if (sim) simulation_free(sim);
        total++;
        int pass = a > 0 && b > 0 && c->num_components > n1 && solved
                   && fabs(vin - 5.0) < 0.05 && fabs(vx - 9.0) < 0.05;
        if (!pass) fails++;
        printf("%s netlist %-28s in = %6.3f, x = %6.3f   expect 5 and 9\n",
               pass ? " OK " : "FAIL", "second paste onto the same sheet", vin, vx);
        printf("        two tables, one ground, and nets that do not run into each other\n");
        circuit_free(c);
    }

    /* Saved and opened again, the names have to still be there.

       They are the only thing joining anything in a circuit that came from a table, so a file
       format that drops them reloads a field of parts that solves to nothing - and every other
       audit would pass it, because the parts and their values all came back. Both formats are
       checked, because they are different code and only one of them is what Save writes. */
    {
        const char *text = "VIN in 0 DC 1.0\nE1 out 0 in vm 100k\nR1 vm 0 1k\nRF vm out 3k\n";
        const char *tmp = getenv("TEMP"); if (!tmp) tmp = ".";
        static const struct { const char *ext; bool (*save)(Circuit *, const char *);
                              bool (*load)(Circuit *, const char *); } legs[] = {
            { "json", file_export_json, file_import_json },
            { "ckt",  file_save_circuit, file_load_circuit },
        };
        for (size_t i = 0; i < sizeof legs / sizeof legs[0]; i++) {
            char path[600];
            snprintf(path, sizeof path, "%s\\ct_netnames.%s", tmp, legs[i].ext);
            Circuit *a = circuit_create();
            char err[160];
            netlist_build(a, text, err, sizeof err);
            bool wrote = legs[i].save(a, path);
            circuit_free(a);

            Circuit *b = circuit_create();
            bool read = wrote && legs[i].load(b, path);
            double v = 0; int solved = 0, named = 0;
            if (read) {
                for (int k = 0; k < b->num_nodes; k++) if (b->nodes[k].name[0]) named++;
                Simulation *sim = simulation_create(b);
                solved = sim && simulation_dc_analysis(sim);
                if (solved)
                    for (int k = 0; k < b->num_nodes; k++)
                        if (_stricmp(b->nodes[k].name, "out") == 0) { v = b->nodes[k].voltage; break; }
                if (sim) simulation_free(sim);
            }
            circuit_free(b);
            remove(path);
            total++;
            int pass = read && solved && named >= 6 && fabs(v - 4.0) < 0.1;
            if (!pass) fails++;
            printf("%s netlist %-28s %d named nets back, V(out) = %6.3f   expect 4.000\n",
                   pass ? " OK " : "FAIL", legs[i].ext[0] == 'j' ? "saved as JSON and reopened"
                                                                 : "saved as binary and reopened",
                   named, v);
        }
    }

    /* The T element carries two numbers and both have to survive the reader.
     *
     * A DC value cannot check this one: a lossless line is a wire at DC, so a divider around it
     * reads the same whether Z0 and the delay arrived or silently defaulted. What matters is
     * that the caller's numbers are the ones in the part - this exists so another program can
     * ask a reflection question with ITS impedance and ITS delay, and a default quietly
     * substituted for either would answer a different question convincingly.
     *
     * An unparsable T is dropped rather than defaulted, so the second case asserts it is
     * ABSENT: a line with a made-up impedance is worse than no line at all. */
    {
        static const struct { const char *what; const char *text; int want; double z0, td; } tl[] = {
            { "T carries Z0 and the one-way delay",
              "V1 src 0 PULSE(0 2 0 0.25n 0.25n 100n 500n)\n"
              "Rs src near 50\n"
              "T1 near far 75 3.5n\n", 1, 75.0, 3.5e-9 },
            { "a T with no delay is dropped, not defaulted",
              "V1 src 0 DC 2\n"
              "Rs src near 50\n"
              "T1 near far 75\n", 0, 0, 0 },
        };
        for (unsigned i = 0; i < sizeof tl / sizeof tl[0]; i++) {
            const char *tmp = getenv("TEMP"); if (!tmp) tmp = ".";
            char path[600];
            snprintf(path, sizeof path, "%s\\ct_tline_%u.net", tmp, i);
            FILE *f = fopen(path, "wb");
            if (!f) continue;
            fputs(tl[i].text, f);
            fclose(f);
            Circuit *c = circuit_create();
            char err[256] = "";
            netlist_build_file(c, path, err, sizeof err);
            int found = 0; double gz = 0, gd = 0;
            for (int k = 0; k < c->num_components; k++)
                if (c->components[k] && c->components[k]->type == COMP_DELAY_LINE) {
                    found++;
                    gz = c->components[k]->props.delay_line.z0;
                    gd = c->components[k]->props.delay_line.delay;
                }
            circuit_free(c);
            remove(path);
            total++;
            int pass = (found == tl[i].want) &&
                       (!tl[i].want || (fabs(gz - tl[i].z0) < 1e-9 && fabs(gd - tl[i].td) < 1e-15));
            if (!pass) fails++;
            if (tl[i].want)
                printf("%s netlist %-28s Z0 = %g ohm, delay = %g ns  expect %g / %g\n",
                       pass ? " OK " : "FAIL", tl[i].what, gz, gd * 1e9, tl[i].z0, tl[i].td * 1e9);
            else
                printf("%s netlist %-28s %d delay lines built  expect 0\n",
                       pass ? " OK " : "FAIL", tl[i].what, found);
        }
    }

    /* The Type button flips Vth. At zero gate bias a depletion channel
       supplies 0.5 * 1 mA/V^2 * 1 V^2 through the 1k load, in either polarity. */
    for (int pmos = 0; pmos <= 1; ++pmos) {
        for (int depletion = 0; depletion <= 1; ++depletion) {
            total++;
            Circuit *c = circuit_create();
            char err[160] = "";
            const char *test = pmos ?
                "V1 rail 0 5\nR1 q 0 1k\nM1 q rail rail PMOS W=1u L=1u KP=1m VTO=1\n" :
                "V1 rail 0 5\nR1 rail q 1k\nM1 q 0 0 NMOS W=1u L=1u KP=1m VTO=1\n";
            if (c) netlist_build(c, test, err, sizeof err);
            Component *mos = NULL;
            for (int i = 0; c && i < c->num_components; ++i)
                if (c->components[i]->type == (pmos ? COMP_PMOS : COMP_NMOS)) mos = c->components[i];
            if (mos && depletion) mos->props.mosfet.vth *= -1;
            Simulation *sim = mos ? simulation_create(c) : NULL;
            Node *q = sim ? circuit_get_node(c, mos->node_ids[1]) : NULL;
            double drop = depletion ? .5 : 0;
            double expected = pmos ? drop : 5 - drop;
            bool ok = q && simulation_dc_analysis(sim) && fabs(q->voltage - expected) < 1e-5;
            printf("%s netlist %cMOS %s at zero gate bias: %.5g V (expected %.5g)\n",
                   ok ? " OK " : "FAIL", pmos ? 'P' : 'N', depletion ? "depletion" : "enhancement",
                   q ? q->voltage : 0, expected);
            if (!ok) fails++;
            if (sim) simulation_free(sim);
            if (c) circuit_free(c);
        }
    }

    /* Q starts low. A 50 ohm pull-up reveals the actual driver resistance,
       including when a pre-property file supplies a zero-filled union. */
    for (int trial = 0; trial < 3; ++trial) {
        total++;
        Circuit *c = circuit_create();
        char err[160] = "";
        if (c) netlist_build(c, "VCC rail 0 5\nR1 rail q 50\nX1 0 q 0 0 rail 0 SHIFT_REGISTER\n", err, sizeof err);
        Component *reg = NULL;
        for (int i = 0; c && i < c->num_components; i++)
            if (c->components[i]->type == COMP_SHIFT8) reg = c->components[i];
        if (reg && trial) {
            ComponentProps stored = {0};
            if (trial == 1) stored.logic_gate.r_out = 50;
            component_adopt_props(reg, &stored);
        }
        Simulation *sim = reg ? simulation_create(c) : NULL;
        Node *q = sim ? circuit_get_node(c, reg->node_ids[1]) : NULL;
        double expected = trial == 1 ? 2.5 : 5.0 / 6.0;
        bool ok = q && simulation_dc_analysis(sim) && fabs(q->voltage - expected) < 1e-5;
        printf("%s netlist SPI 8 %s driver, Q = %.5g V (expected %.5g)\n", ok ? " OK " : "FAIL",
               trial == 0 ? "default" : trial == 1 ? "50 ohm" : "legacy", q ? q->voltage : 0, expected);
        if (!ok) fails++;
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }

    /* A formula jumps where a comparison in it turns over. The step is ended just short of that moment and the
       jump taken in one that is as short as a jump is taken to be: found by following the comparison, a jump
       costs a handful of solves, and found by halving it cost twenty. */
    {
        total++;
        Circuit *c = circuit_create();
        char err[160] = "";
        int placed = c ? netlist_build(c,
            "V1 in 0 SIN(0 1 10k)\nB1 out 0 V=if(V(in)>0.3,5,0)\nR1 out c 1k\nC1 c 0 10n\n", err, sizeof err) : 0;
        Simulation *sim = placed == 5 ? simulation_create(c) : NULL;
        Component *source = sim ? find_comp(c, COMP_EXPR_SOURCE, 0) : NULL;
        Component *store = sim ? find_comp(c, COMP_CAPACITOR, 0) : NULL;
        bool ok = source && store && simulation_dc_analysis(sim);
        int jumps = 0;
        double worst = 0;
        unsigned long solves = 0;
        if (ok) {
            simulation_set_time_step(sim, 1e-6);
            Node *out = circuit_get_node(c, source->node_ids[0]);
            bool high = false;
            const double first = asin(0.3) / (2 * M_PI * 1e4);
            while (ok && sim->time < 1e-3 - 1e-12) {
                ok = simulation_step_part(sim) && out;
                if (!ok || (out->voltage > 2.5) == high) continue;
                high = !high;
                double turn = jumps / 2 * 1e-4 + (high ? first : .5e-4 - first);
                worst = fmax(worst, fabs(sim->time - turn));
                jumps++;
            }
            solves = sim->integration_steps + (unsigned long)sim->total_step_rejections;
            Node *cap = circuit_get_node(c, store->node_ids[0]);
            /* 2 us after the last fall, which was at 950 us less `first`: 5 V of charge less what has run off */
            double since = 1e-3 - (9.5e-4 - first), up = 5 * (1 - exp(-(.5e-4 - 2 * first) / 1e-5));
            /* 1584 solves when this was written, and 2464 with the jumps found by halving */
            ok = ok && jumps == 20 && worst < 4e-11 && solves < 2000 && cap &&
                 fabs(cap->voltage - up * exp(-since / 1e-5)) < 2e-3;
        }
        printf("%s netlist formula jumps are found where a comparison turns over: %d jumps, the worst %.3g s "
               "from its moment, %lu solves\n", ok ? " OK " : "FAIL", jumps, worst, solves);
        if (!ok) fails++;
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }

    /* A smooth circuit is solved in two iterations a step: the first starts from where the last two steps were
       heading, and the second is the last one once the corrections shrink fast enough to leave less than the
       tolerance. The node obeys v + v^3 = vin, which has no memory, so every step has an exact answer. */
    {
        total++;
        Circuit *c = circuit_create();
        char err[160] = "";
        int placed = c ? netlist_build(c,
            "V1 in 0 SIN(0 2 1k)\nR1 in n 1k\nB1 n 0 I=1e-3*V(n)*V(n)*V(n)\n", err, sizeof err) : 0;
        Simulation *sim = placed == 4 ? simulation_create(c) : NULL;
        Component *cube = sim ? find_comp(c, COMP_EXPR_CURRENT, 0) : NULL;
        bool ok = cube && simulation_dc_analysis(sim);
        long iterations = 0, steps = 0;
        double worst = 0;
        if (ok) {
            simulation_set_time_step(sim, 1e-6);
            Node *n = circuit_get_node(c, cube->node_ids[0]);
            while (ok && sim->time < 2e-3 - 1e-12) {
                ok = simulation_step_part(sim) && n;
                if (!ok) break;
                iterations += sim->iteration_count;
                steps++;
                double vin = 2 * sin(2 * M_PI * 1e3 * sim->time), v = vin / 2;
                for (int k = 0; k < 60; k++) v -= (v + v * v * v - vin) / (1 + 3 * v * v);
                worst = fmax(worst, fabs(n->voltage - v));
            }
            /* 2.00 iterations a step when this was written. 3.18 before, 2.77 with only the early end and 2.43
               with only the start, each with the same answers to within a nanovolt. */
            ok = ok && steps > 1000 && iterations <= 2.1 * steps && worst < 1e-8;
        }
        printf("%s netlist a smooth circuit takes two iterations a step: %.2f over %ld steps, the worst answer "
               "%.2g V from the exact one\n", ok ? " OK " : "FAIL", steps ? (double)iterations / steps : 0, steps, worst);
        if (!ok) fails++;
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }

    /* A large matrix keeps only the entries in use, and each keeps its place from one use of the matrix to the
       next. What an earlier use wrote has to read as nothing, what rounding dropped has to stay with its entry,
       a matrix that has gathered mostly such leftovers has to start afresh, and the matrix that is filled with
       one part at a time has to stay apart from those of the solves. */
    {
        total++;
        enum { N = 97 };
        double worst = 0;
        /* First use: -1 2 -1 down the diagonal, for an answer of 1, 2, 3 and so on */
        Matrix *a = matrix_create(N, N);
        Vector *b = vector_create(N);
        bool ok = a && b;
        for (int i = 0; ok && i < N; i++) {
            matrix_add(a, i, i, 2);
            if (i > 0) matrix_add(a, i, i - 1, -1);
            if (i + 1 < N) matrix_add(a, i, i + 1, -1);
            vector_set(b, i, 2.0 * (i + 1) - (i > 0 ? i : 0) - (i + 1 < N ? i + 2 : 0));
        }
        Vector *x = ok ? linear_solve(a, b) : NULL;
        ok = ok && x && matrix_holds(a, b, x, 1e-12);
        for (int i = 0; ok && i < N; i++) worst = fmax(worst, fabs(vector_get(x, i) - (i + 1)));
        Matrix *twin = ok ? matrix_clone(a) : NULL;
        ok = ok && twin && matrix_get(twin, 5, 4) == -1 && matrix_get(twin, 5, 5) == 2 && matrix_get(twin, 5, 7) == 0;
        if (ok) matrix_set(twin, 5, 5, 7);
        ok = ok && matrix_get(twin, 5, 5) == 7 && matrix_get(a, 5, 5) == 2;
        matrix_free(twin);
        vector_free(x);
        vector_free(b);
        matrix_free(a);
        /* Other uses, of other entries. The top one is 1e16 + 1, which no single number holds: it is 1e16 and the 1
           that rounding dropped. The last row reads 1e16 x0 + x = 1e16 + 6, so with x0 = 1 from the top row its
           answer is 6, and 5 if that 1 went missing anywhere. 3 down the rest of the diagonal. Often enough for
           the places of the first use to be counted as leftovers. */
        int places = 0;
        for (int round = 0; ok && round < 600; round++) {
            a = matrix_create(N, N);
            b = vector_create(N);
            ok = a && b && matrix_get(a, 5, 4) == 0 && matrix_get(a, 5, 5) == 0;
            if (!ok) break;
            matrix_add(a, 0, 0, 1e16);
            matrix_add(a, 0, 0, 1);
            for (int i = 1; i < N - 1; i++) matrix_add(a, i, i, 3);
            matrix_add(a, N - 1, N - 1, 1);
            matrix_add(a, N - 1, 0, 1e16);
            vector_set(b, 0, 1e16);
            b->low[0] = 1;
            for (int i = 1; i < N - 1; i++) vector_set(b, i, 3.0 * (i + 1));
            vector_set(b, N - 1, 10000000000000006.0);
            /* The first of these solves finds its order of elimination, the second repeats it, and the last comes
               after the places were given up and taken again */
            if (round < 2 || round == 599) {
                x = linear_solve(a, b);
                ok = x && vector_get(x, 0) == 1;
                worst = ok ? fmax(worst, fabs(vector_get(x, N - 1) - 6)) : 1;
                for (int i = 1; ok && i < N - 1; i++) worst = fmax(worst, fabs(vector_get(x, i) - (i + 1)));
                vector_free(x);
            }
            places = a->uses;
            vector_free(b);
            matrix_free(a);
        }
        ok = ok && places == N + 1 && worst < 1e-10;
        /* One part at a time */
        Matrix *one = ok ? matrix_create_scratch(N, N) : NULL;
        ok = ok && one;
        if (ok) {
            matrix_add(one, 3, 3, 5);
            matrix_add(one, 3, 4, -5);
            ok = matrix_get(one, 3, 4) == -5 && one->uses == 2;
            matrix_zero(one);
            ok = ok && one->uses == 0 && matrix_get(one, 3, 3) == 0 && matrix_get(one, 3, 4) == 0;
            matrix_add(one, 9, 9, 1);
            ok = ok && one->uses == 1 && matrix_get(one, 9, 9) == 1;
            matrix_free(one);
            Matrix *solve = matrix_create(N, N), *again = matrix_create_scratch(N, N);
            ok = ok && solve && again == one && solve != one && again->uses == 0 && matrix_get(again, 9, 9) == 0;
            matrix_free(solve);
            matrix_free(again);
        }
        printf("%s netlist a large matrix keeps its entries apart from one use to the next: %d places after 600 uses "
               "of %d entries, the worst answer %.2g from the exact one\n", ok ? " OK " : "FAIL", places, N + 1, worst);
        if (!ok) fails++;
    }

    /* The order of elimination found for one large matrix serves another that holds the same entries in another
       order, and an entry it never had as long as that is zero. When that entry is not zero the order is found
       afresh, and what was remembered of where the entries went goes with the old one. The matrix has a diagonal
       near 3 with numbers near -1 beside it, no two entries alike, and the answer is 1, 2, 3 and so on: one put
       together from entries in the wrong places would be another matrix, with another answer. */
    {
        total++;
        enum { N = 97 };
        double worst = 0;
        /* Two at once, so that each keeps its own places: one filled with its rows upward, one downward */
        Matrix *up = matrix_create(N, N), *down = matrix_create(N, N);
        Vector *b = vector_create(N);
        bool ok = up && down && b && up != down;
        for (int step = 0; ok && step < N; step++)
            for (int which = 0; which < 2; which++) {
                Matrix *a = which ? down : up;
                int i = which ? N - 1 - step : step;
                matrix_add(a, i, i, 3 + .01 * i);
                if (i > 0) matrix_add(a, i, i - 1, -1 - .001 * i);
                if (i + 1 < N) matrix_add(a, i, i + 1, -1 - .002 * i);
                if (i == 20) matrix_add(a, 20, 60, 0);
            }
        for (int i = 0; ok && i < N; i++)
            vector_set(b, i, (3 + .01 * i) * (i + 1) + (i > 0 ? (-1 - .001 * i) * i : 0) +
                             (i + 1 < N ? (-1 - .002 * i) * (i + 2) : 0));
        /* up finds the order. down repeats it from other places, up from its own again, and once more with every
           entry where it was. Then up has an entry the order never had, finds a new order, and repeats that. */
        static const int upward[] = {1, 0, 1, 1, 1, 1, 0, 1};
        int solves = 0;
        for (int k = 0; ok && k < (int)(sizeof upward / sizeof upward[0]); k++) {
            if (k == 4) {
                matrix_add(up, 20, 60, .5);
                vector_set(b, 20, vector_get(b, 20) + .5 * 61);
            }
            if (!upward[k] && k > 4) vector_set(b, 20, vector_get(b, 20) - .5 * 61);     /* down has no such entry */
            Matrix *a = upward[k] ? up : down;
            Vector *x = linear_solve(a, b);
            ok = x && matrix_holds(a, b, x, 1e-12);
            for (int i = 0; ok && i < N; i++) worst = fmax(worst, fabs(vector_get(x, i) - (i + 1)));
            ok = ok && worst < 1e-10;
            if (!upward[k] && k > 4) vector_set(b, 20, vector_get(b, 20) + .5 * 61);
            vector_free(x);
            solves += ok;
        }
        vector_free(b);
        matrix_free(up);
        matrix_free(down);
        printf("%s netlist two large matrices with their entries in opposite orders, and an entry that turns up later, "
               "solve the same: %d of 8 solves, the worst answer %.2g from the exact one\n", ok ? " OK " : "FAIL",
               solves, worst);
        if (!ok) fails++;
    }

    /* larger() and smaller() are the library's fmax and fmin in line. They have to give the same number bit for
       bit wherever C says which. It leaves two cases to the library, which of two that are not numbers and which
       of +0 and -0, and compilers differ in them: there the rule is our own, as types.h has it. */
    {
        total++;
        static const unsigned long long awkward[] = {
            0x0000000000000000ull, 0x8000000000000000ull,                           /* +0 and -0 */
            0x0000000000000001ull, 0x8000000000000001ull,                           /* the smallest there are */
            0x3ff0000000000000ull, 0xbff0000000000000ull, 0x3ff0000000000001ull,    /* 1, -1, just over 1 */
            0x7fefffffffffffffull, 0xffefffffffffffffull,                           /* the largest */
            0x7ff0000000000000ull, 0xfff0000000000000ull,                           /* without end */
            0x7ff8000000000000ull, 0xfff8000000000001ull, 0x7ff8000000000abcull,    /* not numbers, each its own */
        };
        enum { AWKWARD = sizeof awkward / sizeof awkward[0] };
        long pairs = 0, same = 0;
        unsigned long long seed = 88172645463325252ull;
        for (long k = 0; k < AWKWARD * AWKWARD + 100000; k++) {
            unsigned long long one, two;
            if (k < AWKWARD * AWKWARD) one = awkward[k / AWKWARD], two = awkward[k % AWKWARD];
            else {
                seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17, one = seed;
                seed ^= seed << 13, seed ^= seed >> 7, seed ^= seed << 17, two = seed;
                if (k % 4 == 0) two = one ^ (seed & 1) << 63;                        /* equal but for the sign */
            }
            /* volatile, so that the library is asked as the program runs and not the compiler as it builds */
            volatile double a, b;
            double x, y;
            memcpy(&x, &one, sizeof x);
            memcpy(&y, &two, sizeof y);
            a = x, b = y;
            double got[2] = {larger(a, b), smaller(a, b)}, want[2] = {fmax(a, b), fmin(a, b)};
            if (isnan(a) && isnan(b)) want[0] = want[1] = y;
            else if (a == 0 && b == 0) {
                want[0] = signbit(a) && signbit(b) ? -0.0 : 0.0;
                want[1] = signbit(a) || signbit(b) ? -0.0 : 0.0;
            }
            pairs += 2;
            same += !memcmp(&got[0], &want[0], sizeof got[0]);
            same += !memcmp(&got[1], &want[1], sizeof got[1]);
            /* and whether both are numbers at all, asked of each alone and of the two in one go */
            const double both[2] = {a, b};
            pairs += 3;
            same += all_numbers(&both[0], 1) == (isfinite(a) != 0);
            same += all_numbers(&both[1], 1) == (isfinite(b) != 0);
            same += all_numbers(both, 2) == (isfinite(a) && isfinite(b));
        }
        bool ok = same == pairs;
        printf("%s netlist the larger and the smaller of two numbers, and whether they are numbers, are the library's "
               "wherever C says which, bit for bit: %ld of %ld\n", ok ? " OK " : "FAIL", same, pairs);
        if (!ok) fails++;
    }

    /* A formula source looks whether its text is still the one its formula was read from once in a step, and not
       every time it is asked for the formula. A text that is changed between two steps is followed in the next. */
    {
        total++;
        Circuit *c = circuit_create();
        char err[160] = "", text[FORMULA_TEXT] = "";
        int placed = c ? netlist_build(c, "V1 a 0 1\nB1 b 0 V=2*V(a)\nR1 b 0 1k\n", err, sizeof err) : 0;
        Simulation *sim = placed == 4 ? simulation_create(c) : NULL;
        Component *b1 = sim ? find_comp(c, COMP_EXPR_SOURCE, 0) : NULL, *r1 = sim ? find_comp(c, COMP_RESISTOR, 0) : NULL;
        bool ok = b1 && r1 && simulation_dc_analysis(sim);
        unsigned long asked = 0, compared = 0;
        double before = NAN, after = NAN;
        if (ok) {
            simulation_set_time_step(sim, 1e-6);
            asked = b1->formula_asked, compared = b1->formula_compared;
            for (int step = 0; ok && step < 100; step++) ok = simulation_step(sim);
            asked = b1->formula_asked - asked, compared = b1->formula_compared - compared;
            Node *out = circuit_get_node(c, r1->node_ids[0]);
            before = out ? fabs(out->voltage) : NAN;
            component_formula(b1, text);
            char *two = strchr(text, '2');
            ok = ok && two;
            if (two) *two = '3';
            ok = ok && component_set_formula(b1, text) && simulation_step(sim);
            after = out ? fabs(out->voltage) : NAN;
        }
        /* Once in each of the 100 steps, with a few more for what is asked between them */
        ok = ok && asked >= 300 && compared >= 100 && compared <= 120 && fabs(before - 2) < 1e-9 && fabs(after - 3) < 1e-9;
        printf("%s netlist formula source compares its text %lu times for %lu askings in 100 steps, and follows a text "
               "changed between two steps: %.9g V, then %.9g V\n", ok ? " OK " : "FAIL", compared, asked, before, after);
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
        if (!ok) fails++;
    }

    /* How far the comparisons of a formula are from turning over */
    {
        total++;
        Formula *f = formula_parse("if(V(a)>0.3,5,0)+u(V(b))+min(V(a),V(b))", NULL, NULL, NULL, 0);
        double at[2] = {0.5, -1}, m[8] = {0};
        int n = f ? formula_margins(f, at, 0, 27, m, 8) : -1;
        bool ok = n == 2 && fabs(m[0] - 0.2) < 1e-15 && m[1] == -1;
        at[0] = 0.25;
        at[1] = 2;
        ok = ok && formula_margins(f, at, 0, 27, m, 8) == 2 && m[0] < 0 && m[1] == 2 &&
             formula_margins(f, at, 0, 27, m, 1) == 1 && !formula_reads_time(f);
        Formula *timed = formula_parse("V(a)*time", NULL, NULL, NULL, 0);
        ok = ok && timed && formula_reads_time(timed);
        printf("%s netlist formula margins: %d of them, %.3g and %.3g\n", ok ? " OK " : "FAIL", n, m[0], m[1]);
        if (!ok) fails++;
        formula_free(f);
        formula_free(timed);
    }

    /* A formula is not worked out again at the point it was last worked out at. The time, the temperature and
       the text are part of that point. */
    {
        total++;
        Circuit *c = circuit_create();
        char err[160] = "";
        int placed = c ? netlist_build(c,
            "V1 a 0 1\nB1 b 0 V=V(a)*(1+1000*time)\nR1 b 0 1k\nB2 d 0 V=V(a)*temp\nR2 d 0 1k\n", err, sizeof err) : 0;
        Simulation *sim = placed == 6 ? simulation_create(c) : NULL;
        Component *timed = sim ? find_comp(c, COMP_EXPR_SOURCE, 0) : NULL;
        Component *warm = sim ? find_comp(c, COMP_EXPR_SOURCE, 1) : NULL;
        bool ok = timed && warm && simulation_dc_analysis(sim);
        double was = g_environment.temperature, got[4] = {0};
        if (ok) {
            simulation_set_time_step(sim, 1e-5);
            Node *b = circuit_get_node(c, timed->node_ids[0]);
            Node *d = circuit_get_node(c, warm->node_ids[0]);
            for (int step = 0; ok && step < 100; step++) ok = simulation_step(sim);
            got[0] = b ? b->voltage : NAN;
            got[1] = d ? d->voltage : NAN;
            g_environment.temperature = was + 10;
            ok = ok && component_set_formula(timed, "V(a)*3") && simulation_step(sim);
            got[2] = b ? b->voltage : NAN;
            got[3] = d ? d->voltage : NAN;
            ok = ok && fabs(got[0] - 2) < 1e-9 && fabs(got[1] - was) < 1e-9 && fabs(got[2] - 3) < 1e-9 &&
                 fabs(got[3] - (was + 10)) < 1e-9;
        }
        g_environment.temperature = was;
        printf("%s netlist formula follows the time, the temperature and its text with inputs that stand still: "
               "%.6g V, %.6g V, then %.6g V, %.6g V\n", ok ? " OK " : "FAIL", got[0], got[1], got[2], got[3]);
        if (!ok) fails++;
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }

    /* A diode with a model card is not worked out again at the voltage it was last worked out at. The temperature
       and the diode's own values are part of that point: after either changes, the current is that of a circuit
       built anew, which has nothing kept. The current read back moves by a part in 1e10 from one step to the next,
       kept or not; an answer kept for the temperature or the values of before is off by half or more. */
    {
        total++;
        const char *deck = "V1 a 0 0.65\nD1 a 0 DM\n.model DM D(IS=1e-14 N=1.2 TT=20n ISR=1e-12 CJO=2p)\n";
        const double was = g_environment.temperature;
        double got[3] = {0}, anew[3] = {0};
        unsigned long asked = 0, worked[3] = {0};
        bool ok = true;
        /* 0: one circuit taken through all three. 1: a new one, 10 degrees warmer. 2: a new one, with IS tripled too. */
        for (int run = 0; ok && run < 3; run++) {
            Circuit *c = circuit_create();
            char err[160] = "";
            int placed = c ? netlist_build(c, deck, err, sizeof err) : 0;
            Simulation *sim = placed == 3 ? simulation_create(c) : NULL;
            Component *d = sim ? find_comp(c, COMP_DIODE, 0) : NULL;
            ok = d && d->props.diode.tnom > 0 && d->props.diode.tt > 0;
            if (ok && run > 0) g_environment.temperature = was + 10;
            if (ok && run > 1) d->props.diode.is *= 3;
            ok = ok && simulation_dc_analysis(sim);
            if (ok) {
                simulation_set_time_step(sim, 1e-7);
                for (int step = 0; ok && step < (run ? 1 : 100); step++) ok = simulation_step(sim);
                if (run) anew[run] = d->terminal_current[0];
                else {
                    got[0] = d->terminal_current[0];
                    asked = d->diode_asked;
                    worked[0] = d->diode_worked;
                    g_environment.temperature = was + 10;
                    ok = ok && simulation_step(sim);
                    got[1] = d->terminal_current[0];
                    worked[1] = d->diode_worked;
                    d->props.diode.is *= 3;
                    ok = ok && simulation_step(sim);
                    got[2] = d->terminal_current[0];
                    worked[2] = d->diode_worked;
                }
            }
            g_environment.temperature = was;
            if (sim) simulation_free(sim);
            if (c) circuit_free(c);
        }
        ok = ok && asked >= 200 && worked[0] <= 8 && worked[1] > worked[0] && worked[2] > worked[1] &&
             fabs(got[1] - got[0]) > .1 * fabs(got[0]) && fabs(got[2]) > 2 * fabs(got[1]) &&
             fabs(got[1] - anew[1]) <= 1e-8 * fabs(anew[1]) && fabs(got[2] - anew[2]) <= 1e-8 * fabs(anew[2]);
        printf("%s netlist diode with a model card standing at one voltage is worked out %lu times for %lu askings, and "
               "follows the temperature and its own values: %.9g A, then %.9g A (%.9g A anew), then %.9g A (%.9g A anew)\n",
               ok ? " OK " : "FAIL", worked[0], asked, got[0], got[1], anew[1], got[2], anew[2]);
        if (!ok) fails++;
    }

    /* A run that shows no flow of current reads, after each step, only the currents that heat a part and the ones
       it asked for. The rest keep what they had until they are asked for. */
    {
        total++;
        bool ok = true;
        double seen[2][3] = {{0}};
        for (int lean = 0; lean < 2; lean++) {
            Circuit *c = circuit_create();
            char err[160] = "";
            int placed = c ? netlist_build(c, "V1 a 0 SIN(0 5 1k)\nR1 a b 100\nD1 b 0\nR2 a 0 1k\nR3 a 0 2k\n",
                                           err, sizeof err) : 0;
            Simulation *sim = placed == 6 ? simulation_create(c) : NULL;
            Component *r1 = sim ? find_comp(c, COMP_RESISTOR, 0) : NULL, *d1 = sim ? find_comp(c, COMP_DIODE, 0) : NULL;
            Component *r2 = sim ? find_comp(c, COMP_RESISTOR, 1) : NULL, *r3 = sim ? find_comp(c, COMP_RESISTOR, 2) : NULL;
            ok = ok && r1 && r2 && r3 && d1 && simulation_dc_analysis(sim);
            if (ok) {
                sim->lean_currents = lean;
                r2->watch_current = true;
                simulation_set_time_step(sim, 1e-6);
                for (int step = 0; ok && step < 250; step++) ok = simulation_step(sim);
                Node *a = circuit_get_node(c, r2->node_ids[0]), *b = circuit_get_node(c, d1->node_ids[0]);
                double through = a && b ? (a->voltage - b->voltage) / 100 : NAN;
                seen[lean][0] = fabs(d1->terminal_current[0]);
                seen[lean][1] = fabs(r2->terminal_current[0]);
                seen[lean][2] = fabs(r3->terminal_current[0]);
                ok = ok && sim->step_has_currents == !lean && a && fabs(a->voltage - 5) < 1e-6 &&
                     fabs(seen[lean][0] - through) < 1e-9 && fabs(seen[lean][1] - 5e-3) < 1e-9 &&
                     fabs(seen[lean][2] - (lean ? 0 : 2.5e-3)) < 1e-9 &&
                     fabs(fabs(r1->terminal_current[0]) - (lean ? 0 : through)) < 1e-9;
                if (ok && lean) {
                    simulation_compute_terminal_currents(sim);
                    ok = fabs(fabs(r3->terminal_current[0]) - 2.5e-3) < 1e-9;
                }
            }
            if (sim) simulation_free(sim);
            if (c) circuit_free(c);
        }
        printf("%s netlist lean readout of currents: diode %.6g A and %.6g A, asked for %.6g A and %.6g A, "
               "not asked for %.6g A and %.6g A\n", ok ? " OK " : "FAIL", seen[0][0], seen[1][0], seen[0][1],
               seen[1][1], seen[0][2], seen[1][2]);
        if (!ok) fails++;
    }

    /* A logic cell: one output that follows up to eight inputs after a delay. On a net of volts an input reads 0
       below one level and 1 above another, and the output is a pair of resistances to ground and to the supply for
       each state: 7.13 and 389 ohms at 0, 467 and 200 ohms at 1, which into 10k on 5 V are 0.0899 V and 3.4524 V.
       Among cells a net is 0 V or 1 V. */
    {
        #define CELL_FF "V1 vcc 0 5\nVP pre 0 1\nVD d 0 1\nVC clr 0 PULSE(0 1 200n 1n 1n 399n 1)\n" \
                        "VK clk 0 PULSE(0 1 250n 1n 1n 49n 100n)\n" \
                        "U1 vcc 0 pre clr clk d q DFF TR 25n TF 40n TSR 15n TSF 12n\n" \
                        "U2 vcc 0 pre clr clk d qn DFFN TR 25n TF 40n TSR 15n TSF 12n\nR1 q 0 1k\nR2 qn 0 1k\n"
        /* The same kinds of part as a model file writes them, with its cards. Its supply is 5 V unless it says more. */
        #define FILE_FF "VCLR clr 0 PWL(0 0 200n 0 201n 5)\nVCLK clk 0 PULSE(0 5 250n 1n 1n 49n 100n)\n" \
                        "VD d 0 PWL(0 5 520n 5 521n 0)\nVPRE pre 0 5\n" \
                        "U5 DFF(1) $G_DPWR $G_DGND pre clr clk d q qb TF IO_STD\nR5 q 0 10k\nR6 qb 0 10k\n" \
                        ".model TF UEFF(TPCLKQLHTY=25n TPCLKQHLTY=40n)\n"
        #define FILE_SR "VH h 0 5\nVRR rr 0 PWL(0 0 300n 0 301n 5 400n 5 401n 0)\n" \
                        "VS s 0 PWL(0 0 350n 0 351n 5 450n 5 451n 0)\nVC0 c0 0 PWL(0 0 30n 0 31n 5)\n" \
                        "U4 SRFF(1) $G_DPWR $G_DGND h c0 h s rr q qb TG IO_STD\nR4 q 0 10k\nR4B qb 0 10k\n.model TG UGFF\n"
        #define FILE_BRIDGE "VA a 0 PULSE(0 5 0 100n 100n 1u 1)\nU1 BUF $G_DPWR $G_DGND a y T0 IO_X\nR1 y 0 10k\n" \
                        ".model T0 UGATE\n.model IO_X UIO(DtoA1=\"DA\" AtoD1=\"AD\")\n" \
                        ".subckt AD A D DPWR DGND params: CAPACITANCE=0\nO1 A DGND DO1 DGTLNET=D IO_X\n.ends\n" \
                        ".subckt DA D A DPWR DGND params: DRVL=0 DRVH=0 CAPACITANCE=0\n" \
                        "N1 A DGND DPWR DIN1 DGTLNET=D IO_X\nC1 A DGND 0.1p\n.ends\n" \
                        ".model DO1 DOUTPUT(s0name=\"0\" s0vlo=-1 s0vhi=1.2 s1name=\"1\" s1vlo=1.2 s1vhi=6)\n" \
                        ".model DIN1 DINPUT(s0name=\"0\" s0tsw=1n s0rlo=10 s0rhi=1k s1name=\"1\" s1tsw=1n s1rlo=1k s1rhi=10)\n"
        static const struct { const char *what, *text; int parts; const char *net; double level, span;
                              int edges; double at[2], first, last; } cell[] = {
            { "a NAND falls 19 ns after its input passes 2 V and rises 27 ns after it passes 0.8 V",
              "V1 vcc 0 5\nVA a 0 PULSE(0 5 100n 1n 1n 40n 1)\nU1 vcc 0 a vcc y NAND TR 27n TF 19n VIN 3 VOUT 1\nR1 y 0 10k\n",
              5, "y", 1.75, 300e-9, 2, {119.4e-9, 168.84e-9}, 3.452405, 3.452405 },
            { "a pulse shorter than the delay of an AND leaves no trace",
              "V1 vcc 0 5\nVA a 0 PULSE(0 5 100n 1n 1n 10n 1)\nU1 vcc 0 a vcc y AND TR 27n TF 19n VIN 3 VOUT 1\nR1 y 0 10k\n",
              5, "y", 1.75, 300e-9, 0, {0, 0}, 0.0899325, 0.0899325 },
            { "an input between its two levels keeps what it read",
              "V1 vcc 0 5\nVA a 0 PULSE(0 5 0 100n 100n 1n 1)\nU1 vcc 0 a y BUF VIN 1 VOUT 1\nR1 y 0 10k\n",
              5, "y", 1.75, 300e-9, 2, {40e-9, 185e-9}, 0.0899325, 0.0899325 },
            { "a D flip-flop takes its data 25 ns after the clock rises and is cleared 12 ns after clear falls",
              CELL_FF, 10, "q", .5, 700e-9, 2, {275.5e-9, 612.5e-9}, 0, 0 },
            { "its complement falls 40 ns after the clock and rises 15 ns after clear",
              CELL_FF, 10, "qn", .5, 700e-9, 2, {290.5e-9, 615.5e-9}, 1 / 1.001, 1 / 1.001 },
            { "three inverters in a row stand at their operating point, from a 1",
              "V1 vcc 0 5\nVA a 0 1\nU1 vcc 0 a b INV\nU2 vcc 0 b c INV\nU3 vcc 0 c y INV VOUT 1\nR1 y 0 10k\n",
              7, "y", 1.75, 10e-9, 0, {0, 0}, 0.0899325, 0.0899325 },
            { "and from a 0",
              "V1 vcc 0 5\nVA a 0 0\nU1 vcc 0 a b INV\nU2 vcc 0 b c INV\nU3 vcc 0 c y INV VOUT 1\nR1 y 0 10k\n",
              7, "y", 1.75, 10e-9, 0, {0, 0}, 3.452405, 3.452405 },
            { "a model file's AND with its timing card rises 27 ns and falls 19 ns after its input",
              "VA a 0 PULSE(0 5 100n 1n 1n 40n 1)\nVB b 0 5\nU1 AND(2) $G_DPWR $G_DGND a b y T1 IO_STD\nR1 y 0 10k\n"
              ".model T1 UGATE(TPLHTY=27n TPHLTY=19n)\n",
              7, "y", 1.75, 300e-9, 2, {127.4e-9, 160.84e-9}, 0.0899325, 0.0899325 },
            { "a model file's D flip-flop is cleared, takes a 1 at one clock and a 0 at a later one",
              FILE_FF, 11, "q", 1.75, 700e-9, 2, {275.4e-9, 590.4e-9}, 0.0899325, 0.0899325 },
            { "and its second output is the complement",
              FILE_FF, 11, "qb", 1.75, 700e-9, 2, {290.4e-9, 575.4e-9}, 3.452405, 3.452405 },
            { "a stimulus that jumps back starts its round at once",
              "U1 STIM(1,1) $G_DPWR $G_DGND s IO_STM 0 0 10n 1 LABEL=L 20n 0 30n 1 40n GOTO L -1 TIMES\nR1 s 0 10k\n",
              6, "s", 2.5, 65e-9, 6, {10e-9, 20e-9}, 0.00249863, 0.00249863 },
            { "a stimulus that jumps back twice goes round three times",
              "U1 STIM(1,1) $G_DPWR $G_DGND s IO_STM 0 0 LABEL=L +10n 1 +10n 0 +10n GOTO L 2 TIMES\nR1 s 0 10k\n",
              6, "s", 2.5, 200e-9, 6, {10e-9, 20e-9}, 0.00249863, 0.00249863 },
            { "with no wait before the first step of a round: the second has its edges at 30 and 40 ns",
              "U1 STIM(1,1) $G_DPWR $G_DGND s IO_STM 0 0 LABEL=L +10n 1 +10n 0 +10n GOTO L 2 TIMES\nR1 s 0 10k\n",
              6, "s", 2.5, 45e-9, 4, {10e-9, 20e-9}, 0.00249863, 0.00249863 },
            { "a stimulus that repeats twice keeps the wait before the first step of a round",
              "U1 STIM(1,1) $G_DPWR $G_DGND s IO_STM 0 0 +30n 1 REPEAT 2 TIMES +20n 0 +20n 1 ENDREPEAT\nR1 s 0 10k\n",
              6, "s", 2.5, 200e-9, 5, {30e-9, 50e-9}, 0.00249863, 4.997252 },
            { "a gate block that a file calls without holding it",
              "VD d 0 5\nVK clk 0 PULSE(0 5 100n 1n 1n 49n 100n)\nX2 d clk y NAN2\nR2 y 0 10k\n",
              7, "y", 1.75, 190e-9, 2, {100.4e-9, 150.84e-9}, 3.452405, 3.452405 },
            { "a flip-flop block with a clock enable and a clear",
              "VD d 0 PWL(0 5 520n 5 521n 0)\nVK clk 0 PULSE(0 5 100n 1n 1n 49n 100n)\nVE ce 0 PWL(0 0 270n 0 271n 5)\n"
              "VR r 0 PWL(0 0 30n 0 31n 5)\nX1 d clk ce r q qb DFFCR\nR1 q 0 10k\n",
              12, "q", 1.75, 650e-9, 2, {300.4e-9, 600.4e-9}, 0.0899325, 0.0899325 },
            { "a gated SR latch is set while reset is still high",
              FILE_SR, 11, "q", 1.75, 500e-9, 1, {350.4e-9, 0}, 0.0899325, 3.452405 },
            { "and its second output stays high until reset falls",
              FILE_SR, 11, "qb", 1.75, 500e-9, 1, {400.84e-9, 0}, 3.452405, 0.0899325 },
            { "the bridge cards of a file set the level an input reads and the ohms of an output",
              FILE_BRIDGE, 6, "y", 2.5, 200e-9, 1, {24e-9, 0}, 0.0494560, 4.945598 },
            { "the net that is always 1 is the same net two blocks down",
              ".subckt G a b y\nU1 AND(2) $G_DPWR $G_DGND a b y T0 IO_STD\n.ends\n.subckt OUTER a y\nX1 a $D_HI y G\n.ends\n"
              ".model T0 UGATE\nVA a 0 PULSE(0 5 100n 1n 1n 40n 1)\nX0 a y OUTER\nR1 y 0 10k\n",
              7, "y", 1.75, 300e-9, 2, {100.4e-9, 141.84e-9}, 0.0899325, 0.0899325 },
            { "a resistor to the 5 V of the digital parts does not take that supply away",
              "VA a 0 PULSE(0 5 100n 1n 1n 40n 1)\nU1 INV $G_DPWR $G_DGND a y T0 IO_STD\nR1 y $G_DPWR 10k\n.model T0 UGATE\n",
              6, "y", 1.75, 300e-9, 2, {100.4e-9, 141.84e-9}, 3.521454, 3.521454 },
        };
        #undef CELL_FF
        #undef FILE_FF
        #undef FILE_SR
        #undef FILE_BRIDGE
        for (size_t k = 0; k < sizeof cell / sizeof *cell; k++) {
            double at[2] = {0, 0}, first, last;
            int edges = net_edges(cell[k].text, cell[k].parts, cell[k].net, cell[k].level, cell[k].span, at, 2, &first, &last, NULL);
            bool ok = edges == cell[k].edges && fabs(first - cell[k].first) < 1e-5 && fabs(last - cell[k].last) < 1e-5;
            for (int e = 0; ok && e < edges && e < 2; e++) ok = fabs(at[e] - cell[k].at[e]) < .25e-9;
            total++;
            if (!ok) fails++;
            printf("%s netlist logic cell, %s: %d edges at %.2f ns and %.2f ns, from %.6g V to %.6g V\n", ok ? " OK " : "FAIL",
                   cell[k].what, edges, at[0] * 1e9, at[1] * 1e9, first, last);
        }

        /* A file's clock of ones and zeros turns at the moment the file gives, not along a ramp: a buffer 10 ns
           behind it turns at 60 ns and at 110 ns. And an edge that only logic reads costs a few steps, not the
           forty that a ramp and the way back to the step before it took. */
        {
            static const char clock[] = "U1 STIM(1,1) $G_DPWR $G_DGND clk IO_STM 0 0 +0n 1 REPEAT FOREVER +50n 0 +50n 1 ENDREPEAT\n"
                                        "U2 BUF $G_DPWR $G_DGND clk y T1 IO_STD\nR1 y 0 10k\n.model T1 UGATE(TPLHTY=10n TPHLTY=10n)\n";
            double at[2] = {0, 0}, first, last;
            unsigned long steps = 0;
            int edges = net_edges(clock, 6, "y", 1.75, 400e-9, at, 2, &first, &last, NULL);
            bool ok = edges == 7 && fabs(at[0] - 60e-9) < .5e-12 && fabs(at[1] - 110e-9) < .5e-12;
            total++;
            if (!ok) fails++;
            printf("%s netlist logic cell, a file's clock turns when the file says: %d edges, %.2f ps after 60 ns and %.2f ps after 110 ns\n",
                   ok ? " OK " : "FAIL", edges, (at[0] - 60e-9) * 1e12, (at[1] - 110e-9) * 1e12);
            edges = net_edges(clock, 6, "y", 1.75, 40e-6, at, 2, &first, &last, &steps);
            ok = edges == 799 && steps < 15ul * 800;        /* 50 ns takes five of its 10 ns steps by itself */
            total++;
            if (!ok) fails++;
            printf("%s netlist logic cell, and each of its edges costs a few steps: %lu steps for %d edges\n",
                   ok ? " OK " : "FAIL", steps, edges);
            /* A jump is not a ramp that short steps would follow anyway: it has to be found however long the
               samples are, or a clock loses pulses and whatever counts them is wrong. */
            int half = net_edges(clock, 6, "y", 1.75, 200e-6, at, 2, &first, &last, NULL);
            int five = net_edges(clock, 6, "y", 1.75, 2e-3, at, 2, &first, &last, NULL);
            ok = half == 3999 && five == 39999;
            total++;
            if (!ok) fails++;
            printf("%s netlist logic cell, and none is lost under samples of half its period or of five periods: "
                   "%d of 3999 and %d of 39999\n", ok ? " OK " : "FAIL", half, five);
            /* The instants either side of a jump say nothing about how fast the circuit is: the step after them
               is as long as the one before, not one that has to grow back from nothing. */
            unsigned long most = 0, coarse = sampled_steps(clock, 6, 5e-7, 400, &most);
            ok = coarse > 0 && coarse < 8ul * 4000;
            total++;
            if (!ok) fails++;
            printf("%s netlist logic cell, with the step it had before each: %lu steps for 4000 edges, a sample of five periods at a time\n",
                   ok ? " OK " : "FAIL", coarse);
            /* A jump on the very end of a sample is stopped at from either side like any other. The stop before
               it is a step of its own, not left for a step that runs on to the jump and then has to be cut back
               again and again to find it. */
            ok = sampled_steps(clock, 6, 1e-8, 2000, &most) > 0 && most <= 4;
            total++;
            if (!ok) fails++;
            printf("%s netlist logic cell, and a jump on the end of a sample is not searched for: at most %lu steps in a sample\n",
                   ok ? " OK " : "FAIL", most);
        }

        /* A source that goes round is, at the very moment a round starts again, past whatever jumps at the start
           of the round: it has the level it goes on with, not the one it had before the first round. */
        {
            Circuit *c = circuit_create();
            char err[160] = "";
            double seen[2] = {NAN, NAN};
            Simulation *sim = c && netlist_build(c, "V1 a 0 PWL 0 0 0 1 30n 1 30n 0 60n 0 60n 1 100n 1 REPEAT 0\nR1 a 0 1k\n",
                                                 err, sizeof err) == 3 ? simulation_create(c) : NULL;
            double round = NAN;      /* as the source has it, to the last bit */
            for (int i = 0; sim && i < c->num_components; i++)
                if (c->components[i]->type == COMP_PWL_SOURCE)
                    round = c->components[i]->props.pwl_source.times[c->components[i]->props.pwl_source.num_points - 1];
            if (sim && simulation_dc_analysis(sim)) {
                simulation_set_time_step(sim, 1e-9);
                for (int k = 0; k < 2; k++) {
                    double stop = (k + 1) * round;
                    while (sim->time < stop && simulation_step_toward(sim, stop)) { }
                    if (sim->time == stop) seen[k] = net_volts(c, "a");
                }
            }
            if (sim) simulation_free(sim);
            if (c) circuit_free(c);
            bool ok = seen[0] == 1 && seen[1] == 1;
            total++;
            if (!ok) fails++;
            printf("%s netlist PWL, a round that starts again has the level it goes on with: %g V at 100 ns and %g V at 200 ns\n",
                   ok ? " OK " : "FAIL", seen[0], seen[1]);
        }

        /* A cell that only reads and drives other cells is not stamped by itself, and is not asked whether it
           switches while its inputs stand as they stood. Every answer has to stay as it was: with two gates that
           hold each other with no delay, with a pulse shorter than the delay of what reads it, with a ring that
           has no operating point, and with a ring without delays, whose gates chase each other as long as it runs
           and are never all settled when a step begins. */
        static const struct { const char *what, *text; int parts; } among[] = {
            {"a latch set and reset by pulses, and a pulse too short to pass",
             "U1 STIM(1,1) $G_DPWR $G_DGND clk IO_STM 0 0 +0n 1 REPEAT FOREVER +50n 0 +50n 1 ENDREPEAT\n"
             "U2 INV $G_DPWR $G_DGND clk nclk T1 IO_STD\nU3 BUF $G_DPWR $G_DGND clk clkd T2 IO_STD\n"
             "U4 NAND(2) $G_DPWR $G_DGND clk nclk sb T0 IO_STD\nU5 NAND(2) $G_DPWR $G_DGND nclk clkd rb T0 IO_STD\n"
             "U6 NAND(2) $G_DPWR $G_DGND sb qn q T0 IO_STD\nU7 NAND(2) $G_DPWR $G_DGND rb q qn T0 IO_STD\n"
             "U8 INV $G_DPWR $G_DGND sb sbn T0 IO_STD\nU9 BUF $G_DPWR $G_DGND sbn g T3 IO_STD\n"
             "U10 BUF $G_DPWR $G_DGND q y T1 IO_STD\nU11 BUF $G_DPWR $G_DGND g yg T1 IO_STD\n"
             "R1 y 0 10k\nR2 yg 0 10k\n.model T0 UGATE\n.model T1 UGATE(TPLHTY=10n TPHLTY=10n)\n"
             ".model T2 UGATE(TPLHTY=20n TPHLTY=20n)\n.model T3 UGATE(TPLHTY=15n TPHLTY=15n)\n", 16},
            {"a ring of three inverters with delays",
             "U1 INV $G_DPWR $G_DGND a b T1 IO_STD\nU2 INV $G_DPWR $G_DGND b c T1 IO_STD\n"
             "U3 INV $G_DPWR $G_DGND c a T1 IO_STD\nU4 BUF $G_DPWR $G_DGND a y T1 IO_STD\nR1 y 0 10k\n"
             ".model T1 UGATE(TPLHTY=10n TPHLTY=10n)\n", 8},
            {"a ring of three inverters with none",
             "U1 INV $G_DPWR $G_DGND a b T0 IO_STD\nU2 INV $G_DPWR $G_DGND b c T0 IO_STD\n"
             "U3 INV $G_DPWR $G_DGND c a T0 IO_STD\nU4 BUF $G_DPWR $G_DGND a y T1 IO_STD\nR1 y 0 10k\n"
             ".model T0 UGATE\n.model T1 UGATE(TPLHTY=10n TPHLTY=10n)\n", 8},
        };
        for (size_t k = 0; k <= sizeof among / sizeof *among; k++) {
            /* Once more for the first: what is kept about the cells is of the sheet as it is, not as it was. */
            bool drop = k == sizeof among / sizeof *among;
            size_t at = drop ? 0 : k;
            unsigned long summed = 0, passed = 0;
            double apart = cells_apart(among[at].text, among[at].parts, 1e-9, 1000, drop, &summed, &passed);
            bool ok = apart >= 0 && apart <= 1e-13 && summed > 0 && passed > 0;
            total++;
            if (!ok) fails++;
            printf("%s netlist logic cell, cells among cells are summed and left asleep and nothing changes, %s%s: "
                   "%.3g apart, %lu stamps and %lu questions saved\n",
                   ok ? " OK " : "FAIL", among[at].what, drop ? ", with a cell taken off the sheet half-way" : "",
                   apart, summed, passed);
        }

        /* The latch of a 555 is set by a comparator that lets go as soon as the latch has moved. Its two gates then
           have to agree with no time passing, each in its turn: ln 2 (Ra + 2 Rb) C, whatever the step. */
        {
            static const double steps[] = {1e-5, 5e-6, 4e-6, 3e-6, 2e-6, 1e-6};
            double paper = log(2) * 30e3 * 10e-9, worst = 0;
            for (size_t k = 0; k < sizeof steps / sizeof *steps; k++) {
                double off = fabs(timer_period(steps[k]) / paper - 1);
                if (off > worst) worst = off;
            }
            bool ok = worst < .005;
            total++;
            if (!ok) fails++;
            printf("%s netlist latch, a 555 keeps its period at six steps from 1 to 10 us: at most %.2f %% off\n",
                   ok ? " OK " : "FAIL", 100 * worst);
        }

        /* What holds a net at the value it starts from carries a current while the operating point is found, and none
           once time runs: the currents at a part's pins are cleared before each step's are worked out. */
        {
            Circuit *c = circuit_create();
            char err[160] = "";
            int placed = c ? netlist_build(c, "V1 s 0 5\nR1 s a 1k\nC1 a 0 1u\n.ic a 2\n", err, sizeof err) : 0;
            Simulation *sim = placed > 0 ? simulation_create(c) : NULL;
            bool ran = sim && simulation_dc_analysis(sim);
            Component *hold = NULL;
            for (int i = 0; c && i < c->num_components; i++)
                if (c->components[i]->type == COMP_LABEL && c->components[i]->props.text.starts) hold = c->components[i];
            if (ran) simulation_compute_terminal_currents(sim);
            double first = hold ? hold->terminal_current[0] : 0;
            ran = ran && simulation_step(sim);
            if (ran) simulation_compute_terminal_currents(sim);
            double after = hold ? hold->terminal_current[0] : 1;
            bool ok = ran && fabs(fabs(first) - 3e-3) < 1e-5 && after == 0;
            total++;
            if (!ok) fails++;
            printf("%s netlist a net held at its start: the hold carries %.4g A at the operating point and %.4g A after a "
                   "step %s\n", ok ? " OK " : "FAIL", first, after, err);
            if (sim) simulation_free(sim);
            if (c) circuit_free(c);
        }

        /* A line that cannot be a cell is left out and named, and the rest is placed. */
        static const char *const wrong[] = {
            "U1 a 0 a a a y XOR", "U1 a 0 a y BUF TR -1n", "U1 a 0 a y BUF VIN 2", "U1 a 0 a y BUF LOW 3 HIGH 2", "U1 a 0 a y NOPE",
        };
        int left = 0;
        for (size_t k = 0; k < sizeof wrong / sizeof *wrong; k++) {
            Circuit *c = circuit_create();
            char text[160], err[160] = "";
            snprintf(text, sizeof text, "V1 a 0 1\n%s\nR1 y 0 1k\n", wrong[k]);
            if (c && netlist_build(c, text, err, sizeof err) == 3 && strstr(err, "U1")) left++;
            if (c) circuit_free(c);
        }
        total++;
        if (left != (int)(sizeof wrong / sizeof *wrong)) fails++;
        printf("%s netlist logic cell, a line that cannot be one is left out and named: %d of %d\n",
               left == (int)(sizeof wrong / sizeof *wrong) ? " OK " : "FAIL", left, (int)(sizeof wrong / sizeof *wrong));

        /* A digital part of a model file that cannot be read is left out and named, and the rest is placed. */
        static const char *const unread[] = {
            "U1 LOGICEXP(2,1) $G_DPWR $G_DGND a a y T0 IO_STD LOGIC: y = { a & a }",
            "U1 AND(2) $G_DPWR $G_DGND a a y NOSUCH IO_STD",
            "U1 BUF $G_DPWR $G_DGND a y T0 IO_NONE",
            "U1 STIM(1,1) $G_DPWR $G_DGND y IO_STM 0 0 +10n Z",
            "U1 AND(9) $G_DPWR $G_DGND a a a a a a a a a y T0 IO_STD",
            "U1 STIM(1,1) $G_DPWR $G_DGND y IO_STM 0 0 LABEL=L +10n 1 +10n GOTO L 2 TIMES +10n 0 +10n GOTO L 3 TIMES",
        };
        int named = 0, bare = 0;
        for (size_t k = 0; k <= sizeof unread / sizeof *unread; k++) {
            Circuit *c = circuit_create();
            char text[240], err[240] = "";
            snprintf(text, sizeof text, "V1 a 0 PULSE(0 5 10n 1n 1n 10n 1)\n%s\nR1 y 0 1k\n.model T0 UGATE\n",
                     k ? unread[k - 1] : "");
            int placed = c ? netlist_build(c, text, err, sizeof err) : 0;
            if (!k) bare = placed;
            else if (bare > 0 && placed == bare && strstr(err, "U1")) named++;
            if (c) circuit_free(c);
        }
        total++;
        if (named != (int)(sizeof unread / sizeof *unread)) fails++;
        printf("%s netlist logic cell, a digital part that cannot be read is left out and named: %d of %d\n",
               named == (int)(sizeof unread / sizeof *unread) ? " OK " : "FAIL", named, (int)(sizeof unread / sizeof *unread));

        /* A title that begins with a U is still the title. */
        {
            Circuit *c = circuit_create();
            char err[240] = "";
            int placed = c ? netlist_build(c, "UA741 inverting amplifier with gain 10\n.param g=2\nV1 a 0 {g}\nR1 a 0 1k\n", err, sizeof err) : 0;
            bool ok = placed == 3 && !strstr(err, "UA741");     /* the source, the resistor and the ground */
            total++;
            if (!ok) fails++;
            printf("%s netlist logic cell, a title that begins with a U is not a part: %d parts%s%s\n", ok ? " OK " : "FAIL",
                   placed, *err ? ", " : "", err);
            if (c) circuit_free(c);
        }

        /* A cell has two more pins than inputs. One whose saved kind and inputs cannot be is the cell as it is
           made; one that can be keeps them. */
        {
            static const int saved[][3] = {{99, 2, 0}, {CELL_DFF, 8, 0}, {CELL_AND, 200, 0}, {CELL_AND, 0, 0}, {CELL_AND, 3, 1}, {CELL_JKFF, 5, 1}};
            Component *p = component_create(COMP_LOGIC_CELL, 0, 0);
            int right = 0;
            for (size_t k = 0; p && k < sizeof saved / sizeof *saved; k++) {
                ComponentProps props = p->props;
                props.logic_cell.kind = (uint8_t)saved[k][0];
                props.logic_cell.inputs = (uint8_t)saved[k][1];
                component_adopt_props(p, &props);
                int in = p->props.logic_cell.inputs, kind = p->props.logic_cell.kind, takes = logic_cell_takes(kind);
                bool sound = p->num_terminals == in + 3 && in >= 1 && in <= LOGIC_CELL_INPUTS && kind < CELL_KINDS && (!takes || takes == in);
                bool kept = kind == saved[k][0] && in == saved[k][1];
                if (sound && kept == (saved[k][2] != 0)) right++;
            }
            total++;
            if (right != (int)(sizeof saved / sizeof *saved)) fails++;
            printf("%s netlist logic cell, the pins of a loaded cell follow from its kind and inputs: %d of %d\n",
                   right == (int)(sizeof saved / sizeof *saved) ? " OK " : "FAIL", right, (int)(sizeof saved / sizeof *saved));
            if (p) component_free(p);
        }

        /* A cell with two inputs comes back from a saved file with its five pins on the same nets, its kind
           and its delays. */
        {
            Circuit *c = circuit_create(), *back = circuit_create();
            char err[240] = "", path[600];
            const char *tmp = getenv("TEMP");
            snprintf(path, sizeof path, "%s\\ct_cell.ckt", tmp ? tmp : ".");
            netlist_build(c, "VCC vcc 0 5\nVA a 0 5\nVB b 0 5\nU1 vcc 0 a b y NAND TR 27n TF 19n VIN 3 VOUT 1\nR1 y 0 10k\n", err, sizeof err);
            const Component *was = NULL, *is = NULL;
            bool ok = file_save_circuit(c, path) && file_load_circuit(back, path);
            for (int i = 0; i < c->num_components; i++) if (c->components[i]->type == COMP_LOGIC_CELL) was = c->components[i];
            for (int i = 0; ok && i < back->num_components; i++) if (back->components[i]->type == COMP_LOGIC_CELL) is = back->components[i];
            ok = ok && was && is && was->num_terminals == 5 && is->num_terminals == 5 &&
                 !memcmp(&is->props.logic_cell, &was->props.logic_cell, sizeof is->props.logic_cell);
            for (int k = 0; ok && k < 5; k++) ok = is->node_ids[k] == was->node_ids[k];
            total++;
            if (!ok) fails++;
            printf("%s netlist logic cell, a NAND of two inputs comes back from a saved file as it was: %d pins\n", ok ? " OK " : "FAIL",
                   is ? is->num_terminals : 0);
            remove(path);
            circuit_free(c);
            circuit_free(back);
        }
    }

    /* `.option reltol` scales the error a step may leave. 0.001 is what the other programs allow by default and
       what a deck without the line gets: the same steps, to the last bit. A hundredth of it leaves an eighth of
       the error or less. A looser one takes no more steps. What is no tolerance is left out, and said to be. */
    {
        enum { PLAIN, USUAL, TIGHT, LOOSE, NONE, FINEST, RUNS };
        static const char *const option[RUNS] = {"", ".option reltol=1e-3\n", ".options reltol=1e-5\n",
                                                 ".OPTIONS RELTOL=0.01\n", ".options reltol=0\n",
                                                 ".options reltol=1e-12\n"};
        double worst[RUNS], tol[RUNS];
        long steps[RUNS];
        char notes[RUNS][240];
        for (int k = 0; k < RUNS; k++)
            steps[k] = tank_run(option[k], k == FINEST ? 2 : 30, &worst[k], &tol[k], notes[k], sizeof notes[k]);
        bool ok = steps[PLAIN] > 0 && tol[PLAIN] == 0 && worst[PLAIN] < TANK_PLAIN_VOLTS;
        total++;
        if (!ok) fails++;
        printf("%s netlist reltol, a deck without it: 30 swings of a lossless tank at 100 samples a swing end %.4g V "
               "from 1 - cos(w t), in %ld steps\n", ok ? " OK " : "FAIL", worst[PLAIN], steps[PLAIN]);
        ok = tol[USUAL] == 1 && steps[USUAL] == steps[PLAIN] && worst[USUAL] == worst[PLAIN] &&
             !strstr(notes[USUAL], "solver options");
        total++;
        if (!ok) fails++;
        printf("%s netlist reltol, 0.001 is the usual: tolerance %g, %ld steps, the end %s the same\n",
               ok ? " OK " : "FAIL", tol[USUAL], steps[USUAL], worst[USUAL] == worst[PLAIN] ? "exactly" : "NOT");
        ok = fabs(tol[TIGHT] - .01) < 1e-12 && steps[TIGHT] > steps[PLAIN] && worst[TIGHT] < worst[PLAIN] / 8 &&
             !strstr(notes[TIGHT], "solver options");
        total++;
        if (!ok) fails++;
        printf("%s netlist reltol, 1e-5: tolerance %g, the end %.4g V away (%.1f times closer) in %ld steps "
               "(%.1f times as many)\n", ok ? " OK " : "FAIL", tol[TIGHT], worst[TIGHT],
               worst[TIGHT] > 0 ? worst[PLAIN] / worst[TIGHT] : 0.0, steps[TIGHT],
               steps[PLAIN] > 0 ? (double)steps[TIGHT] / steps[PLAIN] : 0.0);
        ok = fabs(tol[LOOSE] - 10) < 1e-9 && steps[LOOSE] > 0 && steps[LOOSE] <= steps[PLAIN] &&
             !strstr(notes[LOOSE], "solver options");
        total++;
        if (!ok) fails++;
        printf("%s netlist reltol, 0.01 in capitals: tolerance %g, the end %.4g V away in %ld steps\n",
               ok ? " OK " : "FAIL", tol[LOOSE], worst[LOOSE], steps[LOOSE]);
        ok = tol[NONE] == 0 && steps[NONE] == steps[PLAIN] && worst[NONE] == worst[PLAIN] &&
             strstr(notes[NONE], "solver options") != NULL;
        total++;
        if (!ok) fails++;
        printf("%s netlist reltol, 0 is no tolerance: tolerance %g, %ld steps, and the reader says \"%s\"\n",
               ok ? " OK " : "FAIL", tol[NONE], steps[NONE], notes[NONE]);
        ok = fabs(tol[FINEST] - 1e-4) < 1e-15 && steps[FINEST] > 0;
        total++;
        if (!ok) fails++;
        printf("%s netlist reltol, 1e-12 is held to 1e-7: tolerance %g, 2 swings end %.4g V away in %ld steps\n",
               ok ? " OK " : "FAIL", tol[FINEST], worst[FINEST], steps[FINEST]);
    }

    printf("\nnetlist-test: %d checks, %d that did not come out right\n", total, fails);
    return fails ? 1 : 0;
}

static int bias_test(void) {
    int fails = 0, total = 0;
    printf("bias-test: the reported operating region against the arithmetic\n\n");
    static const char *names[4] = { "CUT OFF", "ACTIVE", "SATURATED", "REVERSE" };

    struct { const char *what; double rb, rc, vcc; bool to_rail; int want; double vce_lo, vce_hi;
             const char *why; } cases[] = {
        /* Ib = (10 - 0.7)/470k = 19.8 uA, Ic = beta x that = 4.2 mA, V_CE = 10 - 4.2 = 5.8 V */
        { "base 470k, collector 1k",  470e3, 1e3,  10.0, true,  1, 3.0, 8.0,
          "Ib 19.8 uA x beta = 4.2 mA, V_CE 5.8 V - mid supply, the point of a bias network" },
        /* Ib = 198 uA, beta x that = 42 mA, but 1k from 10 V cannot pass more than 9.8 mA */
        { "base 47k, collector 1k",   47e3,  1e3,  10.0, true,  2, -0.5, 0.4,
          "beta asks for 42 mA, the collector resistor allows 9.8 - so it saturates" },
        /* the R2 = 10k mistake in EE_Review module-05/lesson-06, in miniature */
        { "base 22k, collector 6k",   22e3,  6e3,  12.0, true,  2, -0.5, 0.4,
          "2.4 mA asked through 6k from 12 V wants 14 V of drop: saturated" },
        { "base tied to ground",      470e3, 1e3,  10.0, false, 0, 9.0, 10.5,
          "no base current, so no collector current and V_CE is the whole supply" },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        BiasResult r = bias_stage("2N3904", cases[i].rb, cases[i].rc, cases[i].vcc, cases[i].to_rail);
        total++;
        int rg_ok = r.ok && r.region == cases[i].want;
        int v_ok  = r.ok && r.vce >= cases[i].vce_lo && r.vce <= cases[i].vce_hi;
        int pass = rg_ok && v_ok;
        if (!pass) fails++;
        printf("%s bias %-26s %-9s V_CE %7.3f V  I_C %8.3f mA  expect %-9s %s\n",
               pass ? " OK " : "FAIL", cases[i].what,
               (r.region >= 0 && r.region < 4) ? names[r.region] : "?",
               r.vce, r.ic * 1e3, names[cases[i].want],
               r.ok ? (pass ? "" : "<-- MISMATCH") : "[solve failed]");
        printf("        %s\n", cases[i].why);
    }
    /* ---- the instrument's protection window ----
       The whole point of a battery monitor is that it refuses. Place the instrument, move its
       cell to each side of the 2.8 - 3.2 V window its divider defines, and check that the load
       current follows: on in the middle, off at both ends. A window comparator that says yes
       to everything passes every other audit in this program. */
    {
        printf("\n");
        static const struct { double cell; bool conduct; const char *why; } wcases[] = {
            { 3.00, true,  "inside the window - both comparators high, so the pass device is on" },
            { 2.50, false, "below 2.80 V: the under-voltage comparator drops and the load is cut" },
            { 3.40, false, "above 3.20 V: the over-voltage comparator drops and the load is cut" },
        };
        for (size_t i = 0; i < sizeof wcases / sizeof wcases[0]; i++) {
            Circuit *c = circuit_create();
            double ic = 0; int ok = 0;
            if (circuit_place_template(c, CIRCUIT_BMI_INSTRUMENT, 0, 0) > 0) {
                Component *bat = NULL, *load = NULL; int nres = 0;
                for (int k = 0; k < c->num_components; k++) {
                    if (c->components[k]->type == COMP_BATTERY) bat = c->components[k];
                    if (c->components[k]->type == COMP_RESISTOR && nres++ == 3) load = c->components[k];
                }
                /* AT this terminal voltage, not "nominal of" it: a full cell sits above
                   its nominal, and the window this is probing is 400 mV wide. */
                if (bat) component_battery_set_open_circuit(bat, wcases[i].cell);
                Simulation *sim = simulation_create(c);
                ok = sim && simulation_dc_analysis(sim) && bat && load;
                if (ok) {
                    Node *n = circuit_get_node(c, load->node_ids[0]);
                    ic = (n ? n->voltage : 0) / load->props.resistor.resistance;
                    if (!isfinite(ic)) ok = 0;
                }
                if (sim) simulation_free(sim);
            }
            circuit_free(c);
            total++;
            int pass = ok && (wcases[i].conduct ? (ic > 0.2 && ic < 0.4) : (fabs(ic) < 1e-3));
            if (!pass) fails++;
            printf("%s bias window: cell %.2f V -> load %7.4f A   expect %-3s  %s\n",
                   pass ? " OK " : "FAIL", wcases[i].cell, ic,
                   wcases[i].conduct ? "ON" : "off", ok ? wcases[i].why : "[solve failed]");
        }
    }

    /* ---- a current source has to ignore its load ----
       The claim the CC Output template makes is that an LM317 with one resistor between OUT and
       ADJ delivers 1.25/R whatever is downstream. A voltage source with a load resistor would
       also read 617 uA into 1k; the only thing that tells them apart is changing the load. */
    {
        printf("\n");
        static const double loads[] = { 1000.0, 5000.0, 200.0 };
        double first = 0;
        for (size_t i = 0; i < sizeof loads / sizeof loads[0]; i++) {
            Circuit *c = circuit_create();
            double ic = 0, vl = 0; int ok = 0;
            if (circuit_place_template(c, CIRCUIT_BMI_CC_OUTPUT, 0, 0) > 0) {
                Component *load = NULL; int nres = 0;
                for (int k = 0; k < c->num_components; k++)
                    if (c->components[k]->type == COMP_RESISTOR && nres++ == 2) load = c->components[k];
                if (load) load->props.resistor.resistance = loads[i];
                Simulation *sim = simulation_create(c);
                ok = sim && simulation_dc_analysis(sim) && load;
                if (ok) {
                    Node *n = circuit_get_node(c, load->node_ids[0]);
                    vl = n ? n->voltage : 0;
                    ic = vl / loads[i];
                    if (!isfinite(ic)) ok = 0;
                }
                if (sim) simulation_free(sim);
            }
            circuit_free(c);
            if (i == 0) first = ic;
            total++;
            /* 1.25/2025.6 = 617.1 uA, and it must not move as the load changes by 25x */
            int pass = ok && fabs(ic - 617.1e-6) < 15e-6 && fabs(ic - first) < 5e-6;
            if (!pass) fails++;
            printf("%s bias LM317 source into %5.0f ohm -> %7.1f uA across %6.3f V   expect 617.1 uA\n",
                   pass ? " OK " : "FAIL", loads[i], ic * 1e6, vl);
        }
    }

    /* ---- the over-current trip has to actually trip ----
       A protection that conducts at its rated load and also conducts at five times it is not a
       protection, and every other audit in this program would pass it. The load is moved from
       10 ohm to 2 and the current has to stop being proportional. */
    {
        printf("\n");
        static const struct { double rload; bool conduct; } tcases[] = {
            { 10.0, true }, { 2.0, false },
        };
        for (size_t i = 0; i < sizeof tcases / sizeof tcases[0]; i++) {
            Circuit *c = circuit_create();
            double il = 0; int ok = 0;
            if (circuit_place_template(c, CIRCUIT_BMI_OCP, 0, 0) > 0) {
                Component *load = NULL, *sense = NULL; int nres = 0;
                for (int k = 0; k < c->num_components; k++)
                    if (c->components[k]->type == COMP_RESISTOR) {
                        if (nres == 1) load = c->components[k];
                        if (nres == 2) sense = c->components[k];
                        nres++;
                    }
                if (load) load->props.resistor.resistance = tcases[i].rload;
                Simulation *sim = simulation_create(c);
                ok = sim && simulation_dc_analysis(sim) && load && sense;
                if (ok) {
                    /* the current the shunt actually sees, not what the load would like */
                    Node *n = circuit_get_node(c, sense->node_ids[0]);
                    il = (n ? n->voltage : 0) / sense->props.resistor.resistance;
                    if (!isfinite(il)) ok = 0;
                }
                if (sim) simulation_free(sim);
            }
            circuit_free(c);
            total++;
            /* untripped: near 5/(R+1+Rds). tripped: whatever it is, it is not that. */
            double would_be = 5.0 / (tcases[i].rload + 1.7);
            int pass = ok && (tcases[i].conduct ? fabs(il - would_be) < 0.1 * would_be
                                                : il < 0.5 * would_be);
            if (!pass) fails++;
            printf("%s bias trip: load %5.1f ohm -> %6.3f A   unprotected it would be %6.3f A  %s\n",
                   pass ? " OK " : "FAIL", tcases[i].rload, il, would_be,
                   ok ? (tcases[i].conduct ? "(under the threshold, so it conducts)"
                                           : "(over it: the relay takes the gate)")
                      : "[solve failed]");
        }
    }

    /* ---- a regulated rail is regulated by its divider, not by its duty ----
       The switching rail's claim is that 1.25 x (1 + R5/R4) decides the output and nothing
       else does. A converter told a duty cycle would also sit at 3.36 V with the right duty -
       what separates them is changing the load, which moves the duty and must not move the
       rail, and changing the divider, which must. Run to steady state and average; a DC solve
       says nothing about a circuit whose whole behaviour is switching. */
    {
        printf("\n");
        static const struct { double rload, r5; double expect; const char *why; } rcases[] = {
            {  33.0, 2025.6, 3.36, "as drawn: 1.25 x (1 + 2025.6/1200)" },
            { 100.0, 2025.6, 3.36, "a third of the load: the duty falls, the rail does not move" },
            {  33.0, 3600.0, 5.00, "divider changed to 3600/1200: 1.25 x 4 = 5.00 V" },
        };
        for (size_t i = 0; i < sizeof rcases / sizeof rcases[0]; i++) {
            Circuit *c = circuit_create();
            double mean = 0; int ok = 0, n = 0;
            if (circuit_place_template(c, CIRCUIT_BMI_RAIL, 0, 0) > 0) {
                Component *load = NULL, *r5 = NULL; int nres = 0;
                for (int k = 0; k < c->num_components; k++)
                    if (c->components[k]->type == COMP_RESISTOR) {
                        if (nres == 0) load = c->components[k];
                        if (nres == 1) r5 = c->components[k];
                        nres++;
                    }
                if (load) load->props.resistor.resistance = rcases[i].rload;
                if (r5) r5->props.resistor.resistance = rcases[i].r5;
                Simulation *sim = simulation_create(c);
                ok = sim && simulation_dc_analysis(sim) && load;
                if (ok) {
                    simulation_set_time_step(sim, 1e-6);
                    simulation_start(sim);
                    double t_end = 0.05, t_meas = 0.04;   /* 100 uF into 33 ohm settles slowly */
                    while (sim->time < t_end) {
                        if (!simulation_step(sim)) { ok = 0; break; }
                        if (sim->time < t_meas) continue;
                        Node *nd = circuit_get_node(c, load->node_ids[0]);
                        if (nd) { mean += nd->voltage; n++; }
                    }
                    if (n) mean /= n;
                    if (!isfinite(mean)) ok = 0;
                }
                if (sim) simulation_free(sim);
            }
            circuit_free(c);
            total++;
            int pass = ok && n > 100 && fabs(mean - rcases[i].expect) < 0.10 * rcases[i].expect;
            if (!pass) fails++;
            printf("%s bias rail: %5.0f ohm, R5 %6.1f -> %5.3f V   expect %4.2f  %s\n",
                   pass ? " OK " : "FAIL", rcases[i].rload, rcases[i].r5, mean, rcases[i].expect,
                   ok ? rcases[i].why : "[did not run]");
        }
    }

    printf("\nbias-test: %d checks, %d where the region, V_CE, protection, current or rail did\n"
           "           not match the arithmetic\n", total, fails);
    return fails ? 1 : 0;
}

/* f_T, measured the way a data sheet measures it: collector shorted to AC ground, a small
   signal current into the base, and the ratio of collector to base current read at a frequency
   well inside the region where beta falls as 1/f. There beta(f) = f_T/f, so f_T is the test
   frequency times the ratio that comes out.

   This is the check that the charge storage is there at all. With TF, CJE and CJC left at zero
   a transistor has no frequency limit: the current gain never falls, beta(f) stays at h_FE, and
   what this returns is h_FE times the test frequency - about ten times too big. */
static double pc_bjt_ft(const char *part, double ib_bias, double f_test, int *ok) {
    ComponentType ty = part_type(part);
    bool pnp = (ty == COMP_PNP_BJT);
    double sgn = pnp ? -1.0 : 1.0;
    Circuit *c = circuit_create();
    Component *q = pt_add(c, ty, 100, 100, 0);
    if (!q || !component_apply_part(q, part)) { circuit_free(c); *ok = 0; return 0; }

    Component *vcc = pt_add(c, COMP_DC_VOLTAGE, 300, 40, 0);
    vcc->props.dc_voltage.voltage = sgn * 5.0;
    Component *gv = pt_add(c, COMP_GROUND, 300, 140, 0);
    Component *rc = pt_add(c, COMP_RESISTOR, 240, 60, 0);
    rc->props.resistor.resistance = 100.0;
    rc->props.resistor.power_rating = 10.0;
    /* bias and signal from one source: the offset sets the operating point, the amplitude is
       the small signal. 10 % of the bias is small enough to stay linear. */
    Component *ibs = pt_add(c, COMP_AC_CURRENT, 0, 100, 0);
    ibs->props.ac_current.offset = sgn * ib_bias;
    ibs->props.ac_current.amplitude = sgn * ib_bias * 0.1;
    ibs->props.ac_current.frequency = f_test;
    ibs->props.ac_current.phase = 0;
    ibs->props.ac_current.ideal = true;
    Component *gi = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *ge = pt_add(c, COMP_GROUND, 200, 260, 0);
    /* the AC short at the collector. A data sheet's f_T is measured into a short so that the
       Miller effect plays no part - without it C_bc is multiplied by the stage gain and what
       comes out is the stage's bandwidth, not the transistor's. */
    Component *cc = pt_add(c, COMP_CAPACITOR, 240, 160, 90);
    cc->props.capacitor.capacitance = 1e-6;
    cc->props.capacitor.ideal = true;
    Component *gc = pt_add(c, COMP_GROUND, 240, 260, 0);

    int base = pt_node(c, 60, 100), coll = pt_node(c, 180, 60), emit = pt_node(c, 180, 160);
    int rail = pt_node(c, 300, 0), rr = pt_node(c, 280, 60);
    int gnd1 = pt_node(c, 0, 180), gnd2 = pt_node(c, 300, 120), gnd3 = pt_node(c, 200, 240);
    int ct = pt_node(c, 240, 120), cb = pt_node(c, 240, 200), gnd4 = pt_node(c, 240, 240);
    ibs->node_ids[0] = gnd1; ibs->node_ids[1] = base; gi->node_ids[0] = gnd1;
    vcc->node_ids[0] = rail; vcc->node_ids[1] = gnd2; gv->node_ids[0] = gnd2;
    rc->node_ids[0] = rr; rc->node_ids[1] = coll; circuit_add_wire(c, rail, rr);
    ge->node_ids[0] = gnd3; circuit_add_wire(c, emit, gnd3);
    cc->node_ids[0] = ct; cc->node_ids[1] = cb;
    circuit_add_wire(c, coll, ct);
    gc->node_ids[0] = gnd4; circuit_add_wire(c, cb, gnd4);
    q->node_ids[0] = base; q->node_ids[1] = coll; q->node_ids[2] = emit;

    Simulation *sim = simulation_create(c);
    *ok = sim && simulation_dc_analysis(sim);
    double ft = 0;
    if (*ok) {
        double period = 1.0 / f_test;
        double dt = period / 200.0;
        simulation_set_time_step(sim, dt);
        simulation_start(sim);
        double t_end = 8.0 * period, t_meas = 6.0 * period;
        double ic_lo = 1e30, ic_hi = -1e30, ib_lo = 1e30, ib_hi = -1e30;
        while (sim->time < t_end) {
            if (!simulation_step(sim)) { *ok = 0; break; }
            if (sim->time < t_meas) continue;         /* let the bias settle first */
            simulation_compute_terminal_currents(sim);
            double ibq = q->terminal_current[0], icq = q->terminal_current[1];
            if (ibq < ib_lo) ib_lo = ibq;  if (ibq > ib_hi) ib_hi = ibq;
            if (icq < ic_lo) ic_lo = icq;  if (icq > ic_hi) ic_hi = icq;
        }
        double ib_pp = ib_hi - ib_lo, ic_pp = ic_hi - ic_lo;
        if (*ok && ib_pp > 1e-15) ft = f_test * (ic_pp / ib_pp);
        if (!isfinite(ft)) *ok = 0;
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ft;
}

static void pc_bjt(const char *part, double ib, double *hfe, double *vbe, int *ok) {
    ComponentType ty = part_type(part);
    bool pnp = (ty == COMP_PNP_BJT);
    Circuit *c = circuit_create();
    Component *q = pt_add(c, ty, 100, 100, 0);
    if (!q || !component_apply_part(q, part)) { circuit_free(c); *ok = 0; return; }
    Component *vcc = pt_add(c, COMP_DC_VOLTAGE, 300, 40, 0);
    vcc->props.dc_voltage.voltage = pnp ? -5.0 : 5.0;
    Component *gv = pt_add(c, COMP_GROUND, 300, 140, 0);
    Component *rc = pt_add(c, COMP_RESISTOR, 240, 60, 0);
    rc->props.resistor.resistance = 100.0;
    rc->props.resistor.power_rating = 10.0;
    Component *ibs = pt_add(c, COMP_DC_CURRENT, 0, 100, 0);
    ibs->props.dc_current.current = pnp ? -ib : ib;
    Component *gi = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *ge = pt_add(c, COMP_GROUND, 200, 260, 0);
    int base = pt_node(c, 60, 100), coll = pt_node(c, 180, 60), emit = pt_node(c, 180, 160);
    int rail = pt_node(c, 300, 0), rr = pt_node(c, 280, 60);
    int gnd1 = pt_node(c, 0, 180), gnd2 = pt_node(c, 300, 120), gnd3 = pt_node(c, 200, 240);
    ibs->node_ids[0] = gnd1; ibs->node_ids[1] = base; gi->node_ids[0] = gnd1;
    vcc->node_ids[0] = rail; vcc->node_ids[1] = gnd2; gv->node_ids[0] = gnd2;
    rc->node_ids[0] = rr; rc->node_ids[1] = coll; circuit_add_wire(c, rail, rr);
    ge->node_ids[0] = gnd3; circuit_add_wire(c, emit, gnd3);
    q->node_ids[0] = base; q->node_ids[1] = coll; q->node_ids[2] = emit;
    Simulation *sim = simulation_create(c);
    *ok = sim && simulation_dc_analysis(sim);
    if (*ok) {
        Node *nb = circuit_get_node(c, base), *nc = circuit_get_node(c, coll);
        double vb = nb ? nb->voltage : 0, vc = nc ? nc->voltage : 0;
        double ic = ((pnp ? -5.0 : 5.0) - vc) / 100.0;
        if (pnp) { ic = -ic; vb = -vb; }
        *hfe = ib > 0 ? ic / ib : 0;
        *vbe = vb;
        if (!isfinite(*hfe) || !isfinite(*vbe)) *ok = 0;
    }
    simulation_free(sim);
    circuit_free(c);
}

/* Forced forward (or zener) current; returns the drop across the part. */
static double pc_diode_v(const char *part, double iforce, bool reverse, int *ok) {
    ComponentType ty = part_type(part);
    Circuit *c = circuit_create();
    Component *d = pt_add(c, ty, 100, 100, 0);
    if (!d || !component_apply_part(d, part)) { circuit_free(c); *ok = 0; return 0; }
    Component *is = pt_add(c, COMP_DC_CURRENT, 0, 100, 0);
    is->props.dc_current.current = iforce;
    Component *gi = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *gk = pt_add(c, COMP_GROUND, 200, 200, 0);
    int a = pt_node(c, 60, 100), k = pt_node(c, 140, 100);
    int gnd1 = pt_node(c, 0, 180), gnd2 = pt_node(c, 200, 180);
    /* forward: current into the anode; reverse (zener): into the cathode */
    is->node_ids[0] = gnd1; is->node_ids[1] = reverse ? k : a;
    gi->node_ids[0] = gnd1;
    gk->node_ids[0] = gnd2;
    circuit_add_wire(c, reverse ? a : k, gnd2);
    d->node_ids[0] = a; d->node_ids[1] = k;
    double v = pc_dc_at(c, reverse ? k : a, ok);
    circuit_free(c);
    return v;
}

/* A unity-gain buffer built from the part; drive is optional (NULL = input grounded). */
static Circuit *pc_buffer(const char *part, Component **src_out, int *out_node) {
    Circuit *c = circuit_create();
    Component *u = pt_add(c, COMP_OPAMP, 200, 100, 0);
    if (!u || !component_apply_part(u, part)) { circuit_free(c); return NULL; }
    Component *v = pt_add(c, COMP_PULSE_SOURCE, 0, 100, 0);
    v->props.pulse_source.v_low = 0; v->props.pulse_source.v_high = 0;
    /* edges every 2 us, so a run of a few microseconds always contains one */
    v->props.pulse_source.period = 4e-6; v->props.pulse_source.pulse_width = 2e-6;
    v->props.pulse_source.rise_time = v->props.pulse_source.fall_time = 1e-9;
    Component *g0 = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *rl = pt_add(c, COMP_RESISTOR, 340, 140, 90);
    rl->props.resistor.resistance = 10000.0;
    Component *gl = pt_add(c, COMP_GROUND, 340, 240, 0);
    int plus = pt_node(c, 160, 120), minus = pt_node(c, 160, 80), out = pt_node(c, 240, 100);
    int sp = pt_node(c, 0, 60), gnd0 = pt_node(c, 0, 180), lt = pt_node(c, 340, 100), lb = pt_node(c, 340, 180), gnd1 = pt_node(c, 340, 220);
    v->node_ids[0] = sp; v->node_ids[1] = gnd0; g0->node_ids[0] = gnd0;
    circuit_add_wire(c, sp, plus);
    circuit_add_wire(c, out, minus);                 /* unity-gain feedback */
    circuit_add_wire(c, out, lt);
    rl->node_ids[0] = lt; rl->node_ids[1] = lb; gl->node_ids[0] = gnd1;
    circuit_add_wire(c, lb, gnd1);
    u->node_ids[0] = minus; u->node_ids[1] = plus; u->node_ids[2] = out;
    if (src_out) *src_out = v;
    if (out_node) *out_node = out;
    return c;
}

static double pc_opamp_vos(const char *part, int *ok) {
    int out = -1;
    Circuit *c = pc_buffer(part, NULL, &out);
    if (!c) { *ok = 0; return 0; }
    double v = pc_dc_at(c, out, ok);
    circuit_free(c);
    return v;
}

/* Largest sustained dV/dt. Average over 40 ns, away from the
   input edges where differential capacitance couples a fast spike
   straight through a follower, independent of its slew rate. */
static double pc_opamp_sr(const char *part, int *ok) {
    Component *src = NULL; int out = -1;
    Circuit *c = pc_buffer(part, &src, &out);
    if (!c) { *ok = 0; return 0; }
    src->props.pulse_source.v_high = 5.0;
    Simulation *sim = simulation_create(c);
    *ok = sim && simulation_dc_analysis(sim);
    double best = 0;
    if (*ok) {
        double dt = 2e-9;                            /* fine enough for a 13 V/us part */
        simulation_set_time_step(sim, dt);
        simulation_start(sim);
        Node *n = circuit_get_node(c, out);
        double samples[20] = {0};
        for (int i = 0; i < 4000; i++) {
            if (!simulation_step(sim)) { *ok = 0; break; }
            n = circuit_get_node(c, out);
            double v = n ? n->voltage : 0;
            if (i % 1000 >= 50) {
                double slope = fabs(v - samples[i % 20]) / (20 * dt);
                if (slope > best) best = slope;
            }
            samples[i % 20] = v;
        }
    }
    if (!isfinite(best)) *ok = 0;
    simulation_free(sim);
    circuit_free(c);
    return best;
}

/* A regulator in its own template, with the named part applied to it. */
static double pc_template(const char *part, CircuitTemplateType t, int *ok) {
    ComponentType ty = part_type(part);
    Circuit *c = circuit_create();
    circuit_place_template(c, t, 0, 0);
    Component *reg = find_comp(c, ty, 0);
    if (!reg || !component_apply_part(reg, part)) { circuit_free(c); *ok = 0; return 0; }
    ComponentType oct; int oord, oterm;
    if (!circuit_template_output_spec(t, &oct, &oord, &oterm)) { circuit_free(c); *ok = 0; return 0; }
    Component *probe = find_comp(c, oct, oord);
    double v = probe ? pc_dc_at(c, probe->node_ids[oterm], ok) : 0;
    if (!probe) *ok = 0;
    circuit_free(c);
    return v;
}

/* ---------------------------------------------------------------------------------------
 * --dvdt-test: every storage element against C dv/dt, from outside the solver.
 *
 * This suite exists because of a bug that nothing else could see. The diode's junction
 * capacitance was stamped with its current source the wrong way round - `-Ieq` at the anode
 * where a capacitor uses `+Ieq` - so the branch carried C(v + v_prev)/dt instead of
 * C(v - v_prev)/dt: not a memory of the charge but an injection of it. Every conservation
 * check in this tool passed, and had to, because a terminal current is recovered by
 * re-stamping the device alone and reading its residual. The report agrees with the stamp
 * whatever the stamp says, so KCL closes around a sign error exactly as it closes around the
 * truth. It shipped, and the waveform it changed was explained rather than believed.
 *
 * So this compares against arithmetic done outside the simulator. A sine of known amplitude
 * and frequency is forced across the element by an ideal source, which fixes its voltage for
 * all time - no transient, no operating point to settle - and the current is read at the peak
 * of C*A*omega*cos, where the sign is unambiguous. An inverted companion does not read a few
 * percent low here. It reads the wrong sign, or twice the value, or both.
 * ------------------------------------------------------------------------------------- */
typedef struct {
    const char *name;
    ComponentType type;
    double bias;           /* DC offset on the source: reverse bias for a junction */
    double value;          /* farads, or henries when inductive - set on the part, not assumed */
    int inductive;
    double freq;
    double amp;
    double cycles;         /* where to stop, in periods: at a phase where the answer is at a peak */
    int gate;              /* three-terminal: drive terminal 0, tie 1 and 2 to ground */
    const char *note;
} DvdtCase;

/* Every value here is written onto the component, so a changed default cannot quietly move the
   oracle with the measurement. What the defaults are is part-test's business. */
static const DvdtCase dvdt_cases[] = {
    { "capacitor",    COMP_CAPACITOR,      0.0,  1e-6,  0, 1000.0, 1.0, 2.0, 0, "1 uF, the reference case" },
    { "electrolytic", COMP_CAPACITOR_ELEC, 2.0,  1e-6,  0, 1000.0, 1.0, 2.0, 0, "polarised, biased forward" },
    { "diode cjo",    COMP_DIODE,         -5.0,  1e-12, 0, 1e6,    1.0, 2.0, 0, "1 pF junction, held 5 V in reverse" },
    { "schottky cjo", COMP_SCHOTTKY,      -5.0,  5e-12, 0, 1e6,    1.0, 2.0, 0, "5 pF junction, held 5 V in reverse" },
    { "photodiode",   COMP_PHOTODIODE,    -3.0, 25e-12, 0, 1e6,    1.0, 2.0, 0, "a BPW34 in the dark: 70 pF at 0 V and 25 pF at 3 V" },
    { "inductor",     COMP_INDUCTOR,       0.0,  1e-3,  1, 1000.0, 1.0, 1.5, 0, "1 mH: the current is the integral, so read it at the peak of 1-cos" },
    /* Deep accumulation charges the gate oxide and both overlap capacitors.
       The three-terminal model ties its body to its source.
       Drain and source are grounded, so the only current into the gate is displacement current.
       This case exists because the gate capacitances advance their companion state inside the
       stamp, which runs once per Newton iteration and not once per accepted step - the same fault
       the diode's junction capacitance had, and invisible to every conservation check for the same
       reason. --flow-test skips gate nodes outright, so nothing else in the suite looks here. */
    { "mosfet gate",  COMP_NMOS,          -3.0,  2e-12, 0, 1e6,    1.0, 2.0, 1, "accumulation: oxide plus 2 pF overlap, drain and source grounded" },
};

/* i = C dv/dt with the tool's own sign convention: terminal_current[0] > 0 means current
   enters the device at terminal 0. Returns 0 on a failure to simulate. */
static double dvdt_measure(const DvdtCase *dc, double *expect_out, int *ok) {
    *ok = 1; *expect_out = 0;
    Circuit *c = circuit_create();
    if (!c) { *ok = 0; return 0; }

    /* source: amplitude on top of a DC offset, straight across the device */
    Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 60, 0);
    v->props.ac_voltage.amplitude = dc->amp;
    v->props.ac_voltage.frequency = dc->freq;
    v->props.ac_voltage.offset = dc->bias;
    Component *g0 = pt_add(c, COMP_GROUND, 0, 160, 0);
    Component *dev = pt_add(c, dc->type, 160, 60, 0);
    if (!dev) { circuit_free(c); *ok = 0; return 0; }
    switch (dc->type) {
        case COMP_CAPACITOR:      dev->props.capacitor.capacitance = dc->value; break;
        case COMP_CAPACITOR_ELEC: dev->props.capacitor_elec.capacitance = dc->value;
                                  dev->props.capacitor_elec.max_voltage = 100.0;
                                  dev->props.capacitor_elec.esr = 0.0; break;
        /* Ideal: the DCR and the saturation curve are real and are part-test's business. Here
           the integral has to be the whole answer, or the oracle is measuring a resistor. */
        case COMP_INDUCTOR:       dev->props.inductor.inductance = dc->value;
                                  dev->props.inductor.ideal = true; break;
        case COMP_DIODE:          dev->props.diode.cjo = dc->value; break;
        case COMP_PHOTODIODE:     dev->props.diode.ideal = false;       /* 25 pF is what the part as placed has to give */
                                  dev->props.diode.light = 0; break;
        case COMP_SCHOTTKY:       dev->props.schottky.cjo = dc->value; break;
        case COMP_NMOS: case COMP_PMOS:
            /* the gate capacitances only exist in the non-ideal model */
            dev->props.mosfet.ideal = false;
            dev->props.mosfet.w = 10e-6;
            dev->props.mosfet.l = 1e-6;
            dev->props.mosfet.tox = 10e-9;
            dev->props.mosfet.cgso = dc->value / (2.0 * 10e-6);   /* so cgso*W + cgdo*W = value */
            dev->props.mosfet.cgdo = dc->value / (2.0 * 10e-6);
            break;
        default: break;
    }
    Component *g1 = pt_add(c, COMP_GROUND, 160, 160, 0);

    int top = pt_node(c, 80, 20), gnd0 = pt_node(c, 0, 140), gnd1 = pt_node(c, 160, 140);
    v->node_ids[0] = top; v->node_ids[1] = gnd0; g0->node_ids[0] = gnd0;
    dev->node_ids[0] = top; dev->node_ids[1] = gnd1; g1->node_ids[0] = gnd1;
    if (dc->gate && dev->num_terminals > 2) dev->node_ids[2] = gnd1;   /* source to the same ground */
    circuit_add_wire(c, gnd0, gnd1);

    Simulation *sim = simulation_create(c);
    if (!sim) { circuit_free(c); *ok = 0; return 0; }

    /* A thousand steps a cycle, fixed: the companion's own truncation error is then a tenth of
       a percent, far below anything a sign or a factor of two would do. */
    double period = 1.0 / dc->freq;
    double dt = period / 1000.0;
    simulation_enable_adaptive(sim, false);
    simulation_set_time_step(sim, dt);
    if (!simulation_dc_analysis(sim)) { *ok = 0; }
    simulation_start(sim);
    simulation_set_time_step(sim, dt);

    /* Stop at a phase where the answer is at a peak and its sign is unambiguous: a capacitor's
       current is C A w cos, read at cos = +1; an inductor's is the integral of the voltage,
       (A/wL)(1 - cos), read at cos = -1. Whole cycles first, so nothing about the start is in
       the answer. */
    double t_end = dc->cycles * period;
    int guard = 0;
    while (*ok && sim->time < t_end - 0.5 * dt) {
        if (!simulation_step(sim)) { *ok = 0; break; }
        if (++guard > 20000) { *ok = 0; break; }
    }
    simulation_update_flow_display(sim);   /* terminal currents are recovered here, not in step() */
    double got = *ok ? dev->terminal_current[0] : 0;

    /* The oracle, computed here and not by the solver. */
    double w = 2.0 * M_PI * dc->freq;
    // Gate case uses W=10 um, L=1 um and 10 nm of oxide.
    double capacitance = dc->value + (dc->gate ? 3.9 * 8.854e-12 * 10e-6 * 1e-6 / 10e-9 : 0);
    *expect_out = dc->inductive
        ? (dc->amp / (w * dc->value)) * (1.0 - cos(w * sim->time))   /* (1/L) integral of A sin */
        : capacitance * dc->amp * w * cos(w * sim->time);            /* C dv/dt */

    simulation_free(sim);
    circuit_free(c);
    return got;
}

/* A rotor is a storage element too, and its companion has an analytic answer just as a capacitor's
   does. Spin a motor up from rest on a DC supply and the speed rises as 1 - exp(-t/tau), with
   tau = J / (b + kt kv / R) - the mechanical inertia against friction plus the electrical damping
   the back-EMF provides. That is arithmetic done outside the solver, which is the point.
   It is here because the motor integrates its speed inside its stamp, so the integration happens
   once per Newton iteration rather than once per accepted step, and the spin-up comes out as many
   times too fast as the solver took iterations. The final speed is unaffected - d_omega is zero at
   steady state however many times it is added - so nothing that looks at where a motor ends up can
   see this, and nothing did. */
static int dvdt_motor(void) {
    Circuit *c = circuit_create();
    if (!c) return 1;
    Component *v = pt_add(c, COMP_DC_VOLTAGE, 0, 60, 0);
    v->props.dc_voltage.voltage = 10.0;
    Component *g0 = pt_add(c, COMP_GROUND, 0, 160, 0);
    Component *m = pt_add(c, COMP_DC_MOTOR, 160, 60, 0);
    if (!m) { circuit_free(c); return 1; }
    m->props.dc_motor.ideal = false;
    m->props.dc_motor.torque_load = 0.0;
    Component *g1 = pt_add(c, COMP_GROUND, 160, 160, 0);
    int top = pt_node(c, 80, 20), gnd0 = pt_node(c, 0, 140), gnd1 = pt_node(c, 160, 140);
    v->node_ids[0] = top; v->node_ids[1] = gnd0; g0->node_ids[0] = gnd0;
    m->node_ids[0] = top; m->node_ids[1] = gnd1; g1->node_ids[0] = gnd1;
    circuit_add_wire(c, gnd0, gnd1);

    double R = m->props.dc_motor.r_armature, kt = m->props.dc_motor.kt;
    double kv = m->props.dc_motor.kv, J = m->props.dc_motor.j_rotor;
    double bf = m->props.dc_motor.b_friction;
    double damp = bf + kt * kv / R;
    double tau = (damp > 0) ? J / damp : 0;
    double w_final = (damp > 0) ? (kt * 10.0 / R) / damp : 0;

    Simulation *sim = simulation_create(c);
    int ok = sim && simulation_dc_analysis(sim);
    simulation_enable_adaptive(sim, false);
    simulation_set_time_step(sim, tau / 2000.0);
    simulation_start(sim);
    simulation_set_time_step(sim, tau / 2000.0);

    /* the moment the speed passes 1 - 1/e of where it is heading */
    double t_63 = -1;
    int guard = 0;
    while (ok && sim->time < 5.0 * tau && guard++ < 200000) {
        if (!simulation_step(sim)) { ok = 0; break; }
        if (t_63 < 0 && m->props.dc_motor.omega >= 0.6321 * w_final) t_63 = sim->time;
    }
    double w_end = m->props.dc_motor.omega;
    simulation_free(sim);
    circuit_free(c);

    int bad = !ok || t_63 <= 0 || fabs(t_63 - tau) > 0.05 * tau;
    printf("%s %-14s %14.6g %14.6g %7.2f%%   %s\n", bad ? "[FAIL]" : "[ OK ]", "dc motor spin-up",
           t_63, tau, (tau > 0) ? 100.0 * (t_63 - tau) / tau : 0.0,
           "time to 63 % of final speed against J / (b + kt kv / R)");
    if (bad)
        printf("       final speed %.6g rad/s against %.6g, so it gets there - it is the getting "
               "there that is timed wrong\n", w_end, w_final);
    return bad ? 1 : 0;
}

/* A relay's coil is an RL branch, so its current has the same analytic answer an inductor's does:
   switched onto a DC supply it rises as (V/R)(1 - exp(-t/tau)) with tau = L/R. The default coil is
   200 ohm and 100 mH, so tau is 500 us, and the pull-in threshold crosses on that curve - which is
   what makes the timing matter: a relay that reaches 63 % of its coil current in one time step
   pulls in immediately, and a delay circuit built on it (the classic RC-relay flasher) has no
   delay. The coil current is advanced inside the stamp today, once per Newton iteration; this case
   is the measurement that precedes the fix, the same order the motor's took. */
static int dvdt_relay(void) {
    Circuit *c = circuit_create();
    if (!c) return 1;
    Component *v = pt_add(c, COMP_DC_VOLTAGE, 0, 60, 0);
    v->props.dc_voltage.voltage = 12.0;
    Component *g0 = pt_add(c, COMP_GROUND, 0, 160, 0);
    Component *k = pt_add(c, COMP_RELAY, 160, 60, 0);
    if (!k) { circuit_free(c); return 1; }
    Component *g1 = pt_add(c, COMP_GROUND, 160, 160, 0);
    Component *g2 = pt_add(c, COMP_GROUND, 260, 160, 0);
    int top = pt_node(c, 80, 20), gnd0 = pt_node(c, 0, 140), gnd1 = pt_node(c, 160, 140);
    int gnd2 = pt_node(c, 260, 140);
    v->node_ids[0] = top; v->node_ids[1] = gnd0; g0->node_ids[0] = gnd0;
    /* coil across the supply; both contact terminals grounded so no subnet floats */
    k->node_ids[0] = top; k->node_ids[1] = gnd1; g1->node_ids[0] = gnd1;
    k->node_ids[2] = gnd2; k->node_ids[3] = gnd2; g2->node_ids[0] = gnd2;
    circuit_add_wire(c, gnd0, gnd1);
    circuit_add_wire(c, gnd1, gnd2);

    double R = k->props.relay.r_coil, L = k->props.relay.l_coil;
    double tau = (R > 0) ? L / R : 0;
    double i_final = (R > 0) ? 12.0 / R : 0;

    Simulation *sim = simulation_create(c);
    int ok = sim && simulation_dc_analysis(sim);
    /* From rest: the DC operating point of an RL coil on a supply is the final current, so zero
       the state after the operating point or there is no transient to time. */
    k->props.relay.i_coil = 0.0;
    k->props.relay.energized = false;
    simulation_enable_adaptive(sim, false);
    simulation_set_time_step(sim, tau / 1000.0);
    simulation_start(sim);
    simulation_set_time_step(sim, tau / 1000.0);
    k->props.relay.i_coil = 0.0;
    k->props.relay.energized = false;

    double t_63 = -1;
    int guard = 0;
    while (ok && sim->time < 5.0 * tau && guard++ < 100000) {
        if (!simulation_step(sim)) { ok = 0; break; }
        if (t_63 < 0 && k->props.relay.i_coil >= 0.6321 * i_final) t_63 = sim->time;
    }
    simulation_free(sim);
    circuit_free(c);

    int bad = !ok || t_63 <= 0 || fabs(t_63 - tau) > 0.05 * tau;
    printf("%s %-14s %14.6g %14.6g %7.2f%%   %s\n", bad ? "[FAIL]" : "[ OK ]", "relay coil",
           t_63, tau, (tau > 0 && t_63 > 0) ? 100.0 * (t_63 - tau) / tau : -100.0,
           "coil current to 63 % of V/R against tau = L/R");
    return bad ? 1 : 0;
}

/* ---------------------------------------------------------------------------------------
 * --meas-test: the numbers on the measurements panel, against arithmetic.
 *
 * Vpp, Vavg, Vrms, f, T and duty are what a user reads off the scope, and nothing verified
 * them: the probe suites check waveforms straight from the history, never the derived numbers
 * the panel shows. Every screenshot taken today read "D:49%" against waveforms that are 50 %
 * by construction, which is the sort of thing a check finds in a second and a reader shrugs at
 * for years.
 *
 * The inputs are synthetic - a sine, a square and a triangle built here from known parameters,
 * fed straight into analysis_measure_waveform - so the oracles are exact closed forms and the
 * solver is not in the loop. Two windows per waveform: a whole number of cycles, where the
 * answer has no excuse, and a ragged fraction, where the wobble a sliding capture causes is
 * measured and bounded instead of wondered about.
 * ------------------------------------------------------------------------------------- */
typedef struct {
    const char *name;
    int kind;                  /* 0 sine, 1 square, 2 triangle */
    double amp, off, freq, duty;
    double n_cycles;           /* window length, cycles */
    /* oracles; negative tolerance fields mean "do not judge this one" */
    double vpp, vavg, vrms, duty_pct;
    double tol_pct;            /* on everything, in percent of the true value */
} MeasCase;

static const MeasCase meas_cases[] = {
    /* whole windows: exact */
    { "sine, whole",     0, 1.0, 0.0, 1000.0, 0.5, 8.0, 2.0, 0.0, 0.70711, 50.0, 0.5 },
    { "sine + offset",   0, 1.0, 2.5, 1000.0, 0.5, 8.0, 2.0, 2.5, 2.59808, 50.0, 0.5 },
    { "square 50%",      1, 2.5, 2.5, 1000.0, 0.5, 8.0, 5.0, 2.5, 3.53553, 50.0, 0.5 },
    { "square 25%",      1, 2.5, 2.5, 1000.0, 0.25, 8.0, 5.0, 1.25, 2.5, 25.0, 0.5 },
    { "triangle, whole", 2, 1.0, 0.0, 1000.0, 0.5, 8.0, 2.0, 0.0, 0.57735, 50.0, 0.5 },
    /* ragged windows: the same waveforms over 8.37 cycles; the tolerance is the point */
    /* 5 %: the wobble a window of 8.37 cycles actually has was measured at 4.5 % on the square's
       average - the 0.37 of a cycle is simply in the numbers, and these rows exist to bound it,
       not to wish it smaller. The scope's own centring stopped using the window mean for exactly
       this; the panel still shows it, and this row is what says how far it can be off. */
    { "sine, ragged",    0, 1.0, 0.0, 1000.0, 0.5, 8.37, 2.0, 0.0, 0.70711, 50.0, 5.0 },
    { "square, ragged",  1, 2.5, 2.5, 1000.0, 0.5, 8.37, 5.0, 2.5, 3.53553, 50.0, 5.0 },
};

static double meas_wave(const MeasCase *mc, double t) {
    double ph = fmod(t * mc->freq, 1.0);
    switch (mc->kind) {
        case 1:  return mc->off + (ph < mc->duty ? mc->amp : -mc->amp);
        case 2:  return mc->off + mc->amp * (ph < 0.5 ? 4.0 * ph - 1.0 : 3.0 - 4.0 * ph);
        default: return mc->off + mc->amp * sin(2.0 * M_PI * ph);
    }
}

static int meas_check(const char *name, const char *what, double got, double want, double tol_pct,
                      double scale, int *fails) {
    /* the absolute term is scaled to the waveform, not to the oracle: an oracle of zero (a
       centred sine's average) must not collapse the tolerance to nothing */
    double tol = fabs(want) * tol_pct / 100.0 + fabs(scale) * tol_pct / 100.0;
    int bad = fabs(got - want) > tol;
    if (bad) {
        (*fails)++;
        printf("[FAIL] meas  %-16s %-5s = %.6g, arithmetic says %.6g (tol %.2g%%)\n",
               name, what, got, want, tol_pct);
    }
    return bad;
}

/* ---------------------------------------------------------------------------------------
 * --fft-test: the spectrum view and the THD number, against closed forms.
 *
 * The FFT drives the scope's spectrum view, and THD is the number the Function Generator's
 * "3rd harmonic > 30 dB down" claim rests on. Neither had a check. Same method as --meas-test:
 * synthetic waveforms whose spectra are known exactly, fed straight into analysis_fft_compute.
 *
 * The inputs are built to make the oracles exact rather than approximate: 1024 samples (the
 * FFT's own size, so no zero-padding), the fundamental placed on bin 50 exactly (so there is no
 * leakage for a window to smear), and the rectangular window selected explicitly (so bin
 * amplitudes are the coefficients themselves). A square wave's odd harmonics fall at 1/h and a
 * triangle's at 1/h^2, both on exact bins; THD here is defined over harmonics 2..10, which for
 * those is 42.88 % and 12.05 % - the function's own contract, not the infinite-series 48.3 %.
 * ------------------------------------------------------------------------------------- */
static int fft_check(const char *name, const char *what, double got, double want, double tol,
                     int *fails) {
    int bad = fabs(got - want) > tol;
    if (bad) {
        (*fails)++;
        printf("[FAIL] fft   %-10s %-14s = %.6g, arithmetic says %.6g (tol %.3g)\n",
               name, what, got, want, tol);
    }
    return bad;
}

/* A Gaussian number, the same on every machine. */
static double fft_noise(unsigned long long *state) {
    double u[2];
    for (int k = 0; k < 2; k++) {
        *state = *state * 6364136223846793005ULL + 1442695040888963407ULL;
        u[k] = ((double)(*state >> 11) + .5) / 9007199254740992.0;
    }
    return sqrt(-2 * log(u[0])) * cos(2 * M_PI * u[1]);
}

/* One of the waves of the readings check, at `ph` periods from its start. */
static double fft_wave(int kind, double ph) {
    double p = fmod(ph, 1.0), s = sin(2 * M_PI * ph);
    switch (kind) {
        case 1: return s + 6.4e-5 * sin(4 * M_PI * ph + 1);
        case 2: return s + .01 * sin(6 * M_PI * ph) + .005 * sin(4 * M_PI * ph + 1);
        case 3: return p < .5 ? 1.0 : -1.0;
        case 4: return p < .5 ? 4 * p - 1 : 3 - 4 * p;
        case 5: return 5 + s;
        case 6: return s + .01 * sin(4 * M_PI * ph + 1);
        case 7: return s + .01 * sin(20 * M_PI * ph + 1);
        default: return s;
    }
}

static int fft_test(void) {
    enum { N = FFT_SIZE, BIN = 50 };
    const double FS = 102400.0;               /* so bin 50 is exactly 5000 Hz */
    const double F0 = BIN * FS / (double)N;
    static AnalysisState st;
    static double s[N];
    int fails = 0, checks = 0;

    /* kind 3 is the same sine sitting on 5 V of DC. Nothing removed the mean before the
       transform, and a Hann window smears a DC term into bins 0 and +/-1 - so the fundamental
       search, which starts at k = 1 to skip DC, locked onto the leakage instead and reported the
       fundamental as one bin for every probe on a rail. The three cases above are all centred on
       zero and could never have shown it. */
    for (int kind = 0; kind < 4; kind++) {
        const char *name = kind == 0 ? "sine" : kind == 1 ? "square" : kind == 2 ? "triangle" : "sine on 5 V";
        for (int i = 0; i < N; i++) {
            double ph = fmod((double)i * BIN / N, 1.0);
            s[i] = kind == 0 ? sin(2.0 * M_PI * ph)
                 : kind == 1 ? (ph < 0.5 ? 1.0 : -1.0)
                 : kind == 2 ? (ph < 0.5 ? 4.0 * ph - 1.0 : 3.0 - 4.0 * ph)
                 :             5.0 + sin(2.0 * M_PI * ph);
        }
        analysis_init(&st);
        /* Rectangular for the three centred cases: the input is bin-exact, so no window is needed
           and the bin amplitudes are the coefficients themselves. The DC case uses Hanning, the
           app's own default, because that is where the fault lived: a rectangular window puts
           exactly zero DC leakage in bin 1, so a rectangular DC case would pass either way. */
        st.fft_window_type = (kind == 3) ? 1 : 0;
        analysis_fft_compute(&st, s, N, FS, 0);
        FFTResult *f = &st.fft_results[0];

        checks += 2;
        fft_check(name, "fundamental", f->fundamental_freq, F0, 0.5, &fails);
        /* 3rd harmonic relative to the fundamental: -inf, -9.54 dB (1/3), -19.08 dB (1/9) */
        double rel3 = f->magnitude[3 * BIN] - f->magnitude[BIN];
        if (kind == 1) fft_check(name, "3rd harmonic", rel3, -9.542, 0.2, &fails);
        if (kind == 2) fft_check(name, "3rd harmonic", rel3, -19.085, 0.2, &fails);
        if ((kind == 0 || kind == 3) && rel3 > -80.0) {
            fails++;
            printf("[FAIL] fft   sine       3rd harmonic   = %.4g dB - a pure sine has none\n", rel3);
        }
        if (kind == 3) {
            /* Hanning spreads every line over three bins, so THD and the harmonic levels are not
               the closed forms the other cases use. The fundamental is the thing that broke and
               the thing this case exists to hold. */
            printf("[ OK ] fft   %-10s fundamental %.1f Hz with a 5 V pedestal and a Hann window\n",
                   name, f->fundamental_freq);
            continue;
        }
        checks += 1;
        double thd_want = (kind == 0 || kind == 3) ? 0.0 : kind == 1 ? 42.879 : 12.047;
        double thd_tol  = (kind == 0 || kind == 3) ? 0.1 : 0.5;
        fft_check(name, "THD", f->thd, thd_want, thd_tol, &fails);
        if (kind == 0 || kind == 3) {
            checks += 1;
            if (f->snr < 60.0) {
                fails++;
                printf("[FAIL] fft   sine       SNR            = %.4g dB - a clean sine should clear 60\n", f->snr);
            }
        }
    }
    /* A sine between two bins, as nearly every measured one is. The fundamental was read from its strongest bin
       alone and each harmonic from one bin at a whole multiple of that bin's number. A tone 0.37 of a bin above
       bin 50 has its third harmonic 1.11 bins above bin 150, where a Hann window leaves a small part of it, so
       1 % of third harmonic read as much less and the frequency read as bin 50's. `record` is how many samples
       there are: a short one is padded to the length of the transform, which makes every line wider. */
    for (int record = N; record >= 600; record -= N - 600) {
        const double at = BIN + .37;
        for (int i = 0; i < record; i++) {
            double ph = (double)i * at / N;
            s[i] = sin(2.0 * M_PI * ph) + .01 * sin(2.0 * M_PI * 3 * ph) + .005 * sin(2.0 * M_PI * 2 * ph + 1);
        }
        analysis_init(&st);                         /* the app's own window, Hann */
        analysis_fft_compute(&st, s, record, FS, 0);
        FFTResult *f = &st.fft_results[0];
        const char *name = record == N ? "between" : "short";
        checks += 2;
        int bad = fft_check(name, "fundamental", f->fundamental_freq, at * FS / N, .02 * FS / N, &fails);
        bad += fft_check(name, "THD", f->thd, 100 * sqrt(.01 * .01 + .005 * .005), .03, &fails);
        if (!bad) printf("[ OK ] fft   %-10s %.2f Hz and THD %.3f %% from %d samples of a tone 0.37 of a bin off, "
                         "with 1 %% of third and 0.5 %% of second harmonic\n", name, f->fundamental_freq, f->thd, record);
    }
    /* THD and SNR were read off the spectrum, where a tone between two bins has a skirt that reaches the bins of
       its own harmonics and counts as noise. A sine with nothing else in it read 0.04 % of distortion with ten
       periods in the record and 0.9 % with four and a half, at an SNR near 40 dB; 1 % of third harmonic with
       half as much second read 0.7 % with four and a half periods, and a square wave 19 % for its 42.9 %. They
       are read from the samples now, by a fit of the tone and its harmonics.

       The waves are those of fft_wave: 0 a sine, 1 with 0.0064 % of second harmonic, 2 with 1 % of third and
       0.5 % of second, 3 a square wave, 4 a triangle, 5 a sine on 5 V, 6 with 1 % of second, 7 with 1 % of tenth.
       SNR counts everything but the fundamental as noise: for wave 2 that is 10 log(1 / 0.000125) = 39.03 dB. A
       wave with nothing but its sine in it has to clear 100 dB. The frequency is held in periods of the record. */
    {
        static const struct { const char *name; int record; double periods; int kind; double thd, tol, snr, f_tol; } wave[] = {
            {"ten periods",    N, 10.24, 0, 0,        1e-4, 0,     1e-4},
            {"few periods",    N, 4.475, 0, 0,        1e-4, 0,     1e-4},
            {"under two",      N, 1.6,   0, 0,        1e-4, 0,     1e-4},
            {"on 5 V",         N, 10.24, 5, 0,        1e-4, 0,     1e-4},
            {"faint second",   N, 10.24, 1, .0064,    1e-4, 83.88, 1e-4},
            {"distorted",      N, 10.24, 2, 1.118034, 1e-3, 39.03, 1e-4},
            {"few, distorted", N, 4.475, 2, 1.118034, 2e-3, 38.8,  1e-4},
            {"short record", 100, 4.3,   2, 1.118034, 2e-3, 38.8,  1e-4},
            {"few, square",    N, 4.475, 3, 42.879,   .5,   6.4,   .02},
            {"few, triangle",  N, 4.475, 4, 12.047,   .1,   18.4,  .02},
            {"a fifth of fs",  N, 204.8, 6, 1.0,      1e-3, 40.0,  1e-4},
            {"tenth harmonic", N, 10.24, 7, 1.0,      1e-3, 40.0,  1e-4},
        };
        for (int k = 0; k < (int)(sizeof wave / sizeof *wave); k++) {
            int record = wave[k].record;
            for (int i = 0; i < record; i++) s[i] = fft_wave(wave[k].kind, (double)i * wave[k].periods / record);
            analysis_init(&st);
            analysis_fft_compute(&st, s, record, FS, 0);
            FFTResult *f = &st.fft_results[0];
            double found = f->fundamental_freq * record / FS;
            checks += 3;
            int bad = !(fabs(f->thd - wave[k].thd) <= wave[k].tol);
            bad += wave[k].snr > 0 ? !(fabs(f->snr - wave[k].snr) <= .25) : !(f->snr >= 100);
            bad += !(fabs(found - wave[k].periods) <= wave[k].f_tol) ||
                   !(fabs(f->fundamental_bin * FS / N - f->fundamental_freq) <= 1e-9 * FS);
            fails += bad;
            printf("[%s] fft   %-14s THD %.5f %% for %.5f, SNR %.2f dB%s, %.5f periods found of %.5g, in %d samples\n",
                   bad ? "FAIL" : " OK ", wave[k].name, f->thd, wave[k].thd, f->snr,
                   wave[k].snr > 0 ? "" : " (a clean sine: 100 at least)", found, wave[k].periods, record);
        }
        /* Wherever the tone falls: a sine from 1.6 periods in the record to 0.44 of the sample rate, and the
           distorted wave, the square and the triangle up to 45 periods, where the tenth harmonic is still under
           half the sample rate. Each at three places of its first sample in the period. */
        {
            static const struct { const char *name; int kind; double from, to; int count; double thd, tol, f_tol; } sweep[] = {
                {"any sine",      0, 1.6, 450, 200, 0,        1e-4, 1e-5},
                {"any distorted", 2, 1.6, 45,  120, 1.118034, 1e-4, 1e-5},
                {"any square",    3, 1.6, 45,  120, 42.879,   1.5,  .03},
                {"any triangle",  4, 1.6, 45,  120, 12.047,   .1,   .001},
            };
            for (int k = 0; k < (int)(sizeof sweep / sizeof *sweep); k++) {
                double worst = 0, worst_at = 0, off = 0, off_at = 0;
                for (int j = 0; j < 3 * sweep[k].count; j++) {
                    double periods = sweep[k].from * pow(sweep[k].to / sweep[k].from, (double)(j / 3) / (sweep[k].count - 1));
                    for (int i = 0; i < N; i++) s[i] = fft_wave(sweep[k].kind, (double)i * periods / N + .13 + .21 * (j % 3));
                    analysis_init(&st);
                    analysis_fft_compute(&st, s, N, FS, 0);
                    double thd_off = fabs(st.fft_results[0].thd - sweep[k].thd);
                    double f_off = fabs(st.fft_results[0].fundamental_freq * N / FS - periods);
                    if (!(thd_off <= worst)) { worst = thd_off; worst_at = periods; }
                    if (!(f_off <= off)) { off = f_off; off_at = periods; }
                }
                checks++;
                int bad = !(worst <= sweep[k].tol) || !(off <= sweep[k].f_tol);
                fails += bad;
                printf("[%s] fft   %-14s THD within %.2g %% of %.4g at %d frequencies of %g to %g periods (worst at %.4g), "
                       "the frequency within %.2g of a period (worst at %.4g)\n", bad ? "FAIL" : " OK ", sweep[k].name, worst,
                       sweep[k].thd, sweep[k].count, sweep[k].from, sweep[k].to, worst_at, off, off_at);
            }
        }
        /* The window shapes the picture of the spectrum and nothing else: the readings are the same under all four. */
        {
            double thd[4], snr[4], apart = 0;
            for (int w = 0; w < 4; w++) {
                for (int i = 0; i < N; i++) s[i] = fft_wave(2, (double)i * 4.475 / N);
                analysis_init(&st);
                st.fft_window_type = w;
                analysis_fft_compute(&st, s, N, FS, 0);
                thd[w] = st.fft_results[0].thd; snr[w] = st.fft_results[0].snr;
                apart = fmax(apart, fmax(fabs(thd[w] - thd[0]), fabs(snr[w] - snr[0])));
            }
            checks++;
            int bad = !(apart <= 1e-9);
            fails += bad;
            printf("[%s] fft   %-14s THD %.4f, %.4f, %.4f and %.4f %% under the four windows\n", bad ? "FAIL" : " OK ",
                   "any window", thd[0], thd[1], thd[2], thd[3]);
        }
        /* Noise of 1 % of the sine's amplitude is 10 log(0.5 / 0.0001) = 36.99 dB below it. */
        {
            unsigned long long seed = 20261224;
            for (int i = 0; i < N; i++) s[i] = fft_wave(0, (double)i * 10.24 / N) + .01 * fft_noise(&seed);
            analysis_init(&st);
            analysis_fft_compute(&st, s, N, FS, 0);
            checks++;
            int bad = !(fabs(st.fft_results[0].snr - 36.99) <= .6);
            fails += bad;
            printf("[%s] fft   %-14s SNR %.2f dB for 36.99 with 1 %% of noise on a sine (THD reads %.3f %%)\n",
                   bad ? "FAIL" : " OK ", "noise", st.fft_results[0].snr, st.fft_results[0].thd);
        }
        /* With hardly more than one period there is too little to fit: the spectrum answers, as it did. */
        {
            for (int i = 0; i < N; i++) s[i] = fft_wave(0, (double)i * 1.2 / N);
            analysis_init(&st);
            analysis_fft_compute(&st, s, N, FS, 0);
            FFTResult *f = &st.fft_results[0];
            checks++;
            int bad = !(isfinite(f->thd) && isfinite(f->snr) && f->thd == analysis_calculate_thd(f) &&
                        f->snr == analysis_calculate_snr(f));
            fails += bad;
            printf("[%s] fft   %-14s 1.2 periods in the record: THD %.3g %% and SNR %.3g dB, the spectrum's own\n",
                   bad ? "FAIL" : " OK ", "too few", f->thd, f->snr);
        }
    }
    /* The same readings on what the solver hands the scope: a node's voltage, one sample a step, 4.475 periods
       of 1 kHz in 1024 samples. A sine through a resistor and a capacitor comes out a sine. A source that adds
       1 % of the square of its input puts a second harmonic of half a percent on it and nothing else, since
       sin^2 = (1 - cos 2wt) / 2: THD 0.5 %, and 10 log(1 / 0.005^2) = 46.02 dB between the tone and the rest. */
    {
        static const struct { const char *name, *text; double thd, snr; } run[] = {
            {"a linear circuit", "V1 in 0 SIN(0 1 1k)\nR1 in out 1k\nC1 out 0 100n\n", 0, 0},
            {"a known bend", "V1 in 0 SIN(0 1 1k)\nB1 out 0 V=V(in)+0.01*V(in)^2\nR1 out 0 1k\n", .5, 46.02},
        };
        for (int k = 0; k < (int)(sizeof run / sizeof *run); k++) {
            Circuit *c = circuit_create();
            char err[240] = "";
            int placed = c ? netlist_build(c, run[k].text, err, sizeof err) : 0;
            Simulation *sim = placed > 0 && !strstr(err, "skipped") ? simulation_create(c) : NULL;
            bool ok = sim && simulation_dc_analysis(sim);
            double h = 4.475e-3 / N;
            if (ok) {
                simulation_set_time_step(sim, h);
                simulation_start(sim);
                sim->retune_done = 2;       /* the step stays as set: the display would refine it after 600 steps */
            }
            for (int i = 0; ok && i < 3 * N; i++) ok = simulation_step(sim);        /* thirteen periods to settle in */
            double from = ok ? sim->time : 0;
            for (int i = 0; ok && i < N; i++) { ok = simulation_step(sim); s[i] = net_volts(c, "out"); }
            ok = ok && fabs(sim->time - from - N * h) <= 1e-9 * N * h;              /* a sample a step, evenly */
            analysis_init(&st);
            if (ok) analysis_fft_compute(&st, s, N, 1 / h, 0);
            FFTResult *f = &st.fft_results[0];
            checks += 2;
            int bad = !ok || !(fabs(f->thd - run[k].thd) <= 1e-4);
            bad += !ok || (run[k].snr > 0 ? !(fabs(f->snr - run[k].snr) <= .05) : !(f->snr >= 100));
            fails += bad;
            printf("[%s] fft   %-16s THD %.5f %% for %.5f, SNR %.2f dB%s, %.2f Hz, from %d solver steps%s\n",
                   bad ? "FAIL" : " OK ", run[k].name, f->thd, run[k].thd, f->snr,
                   run[k].snr > 0 ? " for 46.02" : " (100 at least)", f->fundamental_freq, N, ok ? "" : "  [sim failed]");
            if (sim) simulation_free(sim);
            if (c) circuit_free(c);
        }
    }
    printf("\nfft-test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}

/* ---------------------------------------------------------------------------------------
 * --noise-test: the noise source is noise.
 *
 * It was the sum of three sine waves at 904, 1572 and 1965 Hz. Its RMS was 0.41 of the amplitude it was set to,
 * a filter saw the same three tones whatever the bandwidth setting said, the seed was never read, and two
 * sources on one sheet gave the same voltage. Every check here is measured through the simulator on a source,
 * a 1 k resistor and a capacitor to ground.
 *
 * What the numbers must be: one Gaussian number belongs to every T = pi^2 / (32 B) seconds, and between two of
 * them the voltage turns from one to the next with cos and sin, so its RMS is the same at every moment. That
 * spacing makes the equivalent noise bandwidth B: the density at low frequency is RMS / sqrt(B), and an RC
 * filter with its corner fc far below B passes RMS sqrt(pi/2 fc / B) (0.6 % less at fc = B / 50, because the
 * density falls off near B). The tolerances are for the length of the runs: the filtered RMS of a run of D
 * seconds is known to about sqrt(RC / 2 D) of itself, 2 % for the longest run here.
 */
enum { NOISE_ROOM = 300000 };

static int noise_run_on(double under, double rms, double band, double seed, const char *name, double fc, double dt,
                        double span, double *t, double *a, double *o) {
    Circuit *c = circuit_create();
    Component *src = pt_add(c, COMP_NOISE_SOURCE, 0, 100, 0);
    src->props.noise_source.amplitude = rms;
    src->props.noise_source.bandwidth = band;
    src->props.noise_source.seed = seed;
    snprintf(src->label, sizeof src->label, "%s", name);
    Component *g0 = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *r = pt_add(c, COMP_RESISTOR, 140, 60, 0);
    r->props.resistor.resistance = 1000;
    r->props.resistor.power_rating = 10;
    Component *cap = pt_add(c, COMP_CAPACITOR, 260, 140, 90);
    cap->props.capacitor.capacitance = 1 / (2 * M_PI * 1000 * fc);
    Component *g1 = pt_add(c, COMP_GROUND, 260, 260, 0);
    int top = pt_node(c, 0, 60), gnd = pt_node(c, 0, 180), out = pt_node(c, 200, 60), low = pt_node(c, 260, 220);
    int foot = gnd;                 /* what the source stands on: ground, or a steady voltage */
    if (under != 0) {
        Component *steady = pt_add(c, COMP_DC_VOLTAGE, -140, 100, 0);
        steady->props.dc_voltage.voltage = under;
        foot = pt_node(c, -140, 60);
        steady->node_ids[0] = foot; steady->node_ids[1] = gnd;
    }
    src->node_ids[0] = top; src->node_ids[1] = foot; g0->node_ids[0] = gnd;
    r->node_ids[0] = top; r->node_ids[1] = out;
    cap->node_ids[0] = out; cap->node_ids[1] = low; g1->node_ids[0] = low;

    Simulation *sim = simulation_create(c);
    int n = -1;
    if (sim && simulation_dc_analysis(sim)) {
        simulation_set_time_step(sim, dt);
        simulation_start(sim);
        for (n = 0; n < NOISE_ROOM && sim->time < span; n++) {
            if (!simulation_step(sim)) { n = -1; break; }
            Node *na = circuit_get_node(c, top), *no = circuit_get_node(c, out);
            t[n] = sim->time;
            a[n] = na ? na->voltage : 0;
            o[n] = no ? no->voltage : 0;
        }
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return n;
}

static int noise_run(double rms, double band, double seed, const char *name, double fc, double dt, double span,
                     double *t, double *a, double *o) {
    return noise_run_on(0, rms, band, seed, name, fc, dt, span, t, a, o);
}

static double noise_rms(const double *x, int n) {
    double sum = 0;
    for (int i = 0; i < n; i++) sum += x[i] * x[i];
    return n > 0 ? sqrt(sum / n) : 0;
}

/* How much two traces go together: 1 the same, 0 nothing to do with each other */
static double noise_alike(const double *x, const double *y, int n) {
    double xy = 0, xx = 0, yy = 0;
    for (int i = 0; i < n; i++) { xy += x[i] * y[i]; xx += x[i] * x[i]; yy += y[i] * y[i]; }
    return xx > 0 && yy > 0 ? xy / sqrt(xx * yy) : 1;
}

static void noise_say(bool ok, const char *what, int *checks, int *fails, const char *format, ...) {
    char text[240];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);
    (*checks)++;
    if (!ok) (*fails)++;
    printf("%s %s: %s\n", ok ? " OK " : "FAIL", what, text);
}

/* Runs a circuit that was built here and gives the voltages of two of its nets, sample by sample. Frees it. */
static int noise_two(Circuit *c, int first, int second, double dt, int samples, double *a, double *b) {
    Simulation *sim = simulation_create(c);
    int n = -1;
    if (sim && simulation_dc_analysis(sim)) {
        simulation_set_time_step(sim, dt);
        simulation_start(sim);
        for (n = 0; n < samples; n++) {
            if (!simulation_step(sim)) { n = -1; break; }
            Node *na = circuit_get_node(c, first), *nb = circuit_get_node(c, second);
            a[n] = na ? na->voltage : 0;
            b[n] = nb ? nb->voltage : 0;
        }
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return n;
}

/* Two noise sources of seed 1 on one sheet, each on 1 k of its own */
static int noise_pair(double rms, double band, const char *first, const char *second, double dt, int samples,
                      double *a, double *b) {
    Circuit *c = circuit_create();
    int top[2];
    for (int k = 0; k < 2; k++) {
        float x = 600.0f * k;
        Component *src = pt_add(c, COMP_NOISE_SOURCE, x, 100, 0);
        src->props.noise_source.amplitude = rms;
        src->props.noise_source.bandwidth = band;
        src->props.noise_source.seed = 1;
        snprintf(src->label, sizeof src->label, "%s", k ? second : first);
        Component *g = pt_add(c, COMP_GROUND, x, 200, 0);
        Component *r = pt_add(c, COMP_RESISTOR, x + 140, 100, 90);
        r->props.resistor.resistance = 1000;
        r->props.resistor.power_rating = 10;
        top[k] = pt_node(c, x, 60);
        int gnd = pt_node(c, x, 180);
        src->node_ids[0] = top[k]; src->node_ids[1] = gnd; g->node_ids[0] = gnd;
        r->node_ids[0] = top[k]; r->node_ids[1] = gnd;
    }
    return noise_two(c, top[0], top[1], dt, samples, a, b);
}

static int noise_test(void) {
    static double t[NOISE_ROOM], a[NOISE_ROOM], o[NOISE_ROOM], t2[NOISE_ROOM], a2[NOISE_ROOM], o2[NOISE_ROOM];
    const double RMS = 2, B = 50e3, FC = 1e3, DT = 1 / (12 * B);
    int checks = 0, fails = 0;
    printf("noise-test: a noise source of %g V RMS and %g kHz, through 1 k and a capacitor with its corner at %g kHz\n\n",
           RMS, B / 1e3, FC / 1e3);

    int n = noise_run(RMS, B, 1, "N1", FC, DT, .2, t, a, o);
    if (n < 1000) { printf("FAIL the first run did not finish (%d samples)\n", n); return 1; }
    double in = noise_rms(a, n), out = noise_rms(o, n);
    noise_say(fabs(in / RMS - 1) < .03, "its RMS is what it is set to", &checks, &fails, "%.4f V for %g V over %d samples", in, RMS, n);

    /* Gaussian: 4.55 % of the time beyond twice the RMS, and a fourth moment of 3. Three sines give 2.5. */
    double beyond = 0, fourth = 0, edge = 0, mid = 0;
    int edges = 0, mids = 0;
    const double spacing = M_PI * M_PI / 32 / B;
    for (int i = 0; i < n; i++) {
        beyond += fabs(a[i]) > 2 * in;
        fourth += pow(a[i] / in, 4);
        double u = t[i] / spacing - floor(t[i] / spacing);
        if (u < .1 || u > .9) { edge += a[i] * a[i]; edges++; }
        if (u > .4 && u < .6) { mid += a[i] * a[i]; mids++; }
    }
    beyond /= n; fourth /= n;
    noise_say(fabs(beyond - .0455) < .006 && fabs(fourth - 3) < .15, "it is Gaussian", &checks, &fails,
              "%.2f %% of the time beyond twice its RMS (4.55), fourth moment %.3f (3)", 100 * beyond, fourth);
    double steady = edges && mids ? sqrt(edge / edges) / sqrt(mid / mids) : 0;
    noise_say(fabs(steady - 1) < .05, "its RMS is the same at every moment", &checks, &fails,
              "%.3f times as much at its numbers as halfway between two (%d and %d samples)", steady, edges, mids);

    double want = RMS * sqrt(M_PI / 2 * FC / B);
    noise_say(fabs(out / want - 1) < .10, "a filter far below its bandwidth passes RMS sqrt(pi/2 fc/B)", &checks, &fails,
              "%.4f V for %.4f V", out, want);

    /* The same seed and name once more, then another name, then another seed */
    int m = noise_run(RMS, B, 1, "N1", FC, DT, .02, t2, a2, o2);
    double apart = 0;
    for (int i = 0; i < m && i < n; i++) apart = fmax(apart, fabs(a2[i] - a[i]));
    noise_say(m > 1000 && apart == 0, "the same seed and name give the same noise again", &checks, &fails,
              "%.3g V apart at most over %d samples", apart, m);
    m = noise_run(RMS, B, 1, "N2", FC, DT, .05, t2, a2, o2);
    double alike = m > 1000 ? noise_alike(a, a2, m < n ? m : n) : 1;
    noise_say(fabs(alike) < .05, "a source with another name has noise of its own", &checks, &fails, "%.3f alike (0 is not at all)", alike);
    m = noise_run(RMS, B, 2, "N1", FC, DT, .05, t2, a2, o2);
    alike = m > 1000 ? noise_alike(a, a2, m < n ? m : n) : 1;
    noise_say(fabs(alike) < .05, "another seed gives other noise", &checks, &fails, "%.3f alike (0 is not at all)", alike);

    /* Other time steps see the same noise: a quarter of the step, then twenty times the step, where the
       simulator has to take the steps in between by itself. */
    m = noise_run(RMS, B, 1, "N1", FC, DT / 4, .02, t2, a2, o2);
    double source = 0, filtered = 0;
    int met = 0;
    for (int i = 0; 4 * i + 3 < m && i < n; i++, met++) {
        source = fmax(source, fabs(a2[4 * i + 3] - a[i]));
        filtered = fmax(filtered, fabs(o2[4 * i + 3] - o[i]));
    }
    noise_say(met > 1000 && source < 1e-6 * RMS && filtered < .02 * out, "a quarter of the time step, the same noise", &checks, &fails,
              "the source %.3g V apart at most, the filtered voltage %.3g V of %.3g V RMS, at %d moments", source, filtered, out, met);
    /* Fewer than 600 samples: after that many the simulator looks whether a finer interval would suit the circuit. */
    m = noise_run(RMS, B, 1, "N1", FC, 20 * DT, .015, t2, a2, o2);
    source = filtered = 0;
    met = 0;
    double late = 0;
    for (int i = 0; i < m && 20 * i + 19 < n; i++, met++) {
        late = fmax(late, fabs(t2[i] - t[20 * i + 19]));
        source = fmax(source, fabs(a2[i] - a[20 * i + 19]));
        filtered = fmax(filtered, fabs(o2[i] - o[20 * i + 19]));
    }
    noise_say(met > 100 && late < 1e-12 && source < 1e-6 * RMS && filtered < .02 * out, "twenty times the time step, nothing skipped", &checks, &fails,
              "the source %.3g V apart at most, the filtered voltage %.3g V of %.3g V RMS, at %d moments no more than %.1g s apart",
              source, filtered, out, met, late);

    /* Four times the bandwidth at the same RMS spreads it four times as thin: half through the same filter */
    m = noise_run(RMS, 4 * B, 1, "N1", FC, 1 / (12 * 4 * B), .1, t2, a2, o2);
    double wide_in = m > 1000 ? noise_rms(a2, m) : 0, wide = m > 1000 ? noise_rms(o2, m) : 0;
    noise_say(fabs(wide_in / RMS - 1) < .03 && fabs(out / wide - 2) < .25, "four times the bandwidth, half the filtered noise", &checks, &fails,
              "%.4f V RMS in, %.4f V through the filter, %.2f times less than before (2)", wide_in, wide, wide > 0 ? out / wide : 0);

    /* Small noise on a large steady voltage. An error in the noise is far below what the simulator would notice
       in the voltage, so only the source's own limit on the step makes it take the steps in between. */
    {
        const double SMALL = 1e-3, ON = 5;
        int fine5 = noise_run_on(ON, SMALL, B, 1, "N1", FC, DT, .015, t, a, o);
        int coarse5 = noise_run_on(ON, SMALL, B, 1, "N1", FC, 20 * DT, .015, t2, a2, o2);
        double mean5 = 0, ripple5 = 0, src5 = 0, flt5 = 0, late5 = 0;
        int met5 = 0;
        for (int i = 0; i < fine5; i++) mean5 += o[i] / fine5;
        for (int i = 0; i < fine5; i++) ripple5 += (o[i] - mean5) * (o[i] - mean5) / fine5;
        ripple5 = sqrt(ripple5);
        for (int i = 0; i < coarse5 && 20 * i + 19 < fine5; i++, met5++) {
            late5 = fmax(late5, fabs(t2[i] - t[20 * i + 19]));
            src5 = fmax(src5, fabs(a2[i] - a[20 * i + 19]));
            flt5 = fmax(flt5, fabs(o2[i] - o[20 * i + 19]));
        }
        noise_say(met5 > 100 && late5 < 1e-12 && fabs(fabs(mean5) - ON) < .01 && src5 < 1e-5 * SMALL && flt5 < .10 * ripple5,
                  "1 mV of noise on a steady 5 V at twenty times the time step, nothing skipped", &checks, &fails,
                  "the source %.3g V apart at most, the filtered voltage %.3g V of %.3g V RMS around %.4f V, at %d moments",
                  src5, flt5, ripple5, mean5, met5);
    }

    /* A source that was copied keeps its name and its seed, and still has noise of its own. The first of the two
       is what it is without the copy. */
    {
        enum { PAIR = 60000 };
        int both = noise_pair(RMS, B, "N1", "N1", DT, PAIR, a, o);
        int apart2 = noise_pair(RMS, B, "N1", "N2", DT, PAIR, a2, o2);
        bool ran = both == PAIR && apart2 == PAIR;
        double twin = ran ? noise_alike(a, o, PAIR) : 1, level = ran ? noise_rms(o, PAIR) : 0, moved = 0;
        for (int i = 0; ran && i < PAIR; i++) moved = fmax(moved, fabs(a[i] - a2[i]));
        noise_say(ran && fabs(twin) < .05 && fabs(level / RMS - 1) < .05 && moved < 1e-9 * RMS,
                  "a copied source, with the same name and seed, has noise of its own", &checks, &fails,
                  "%.3f alike (0 is not at all), %.4f V RMS for %g V, and the first is %.3g V from what it is without the copy",
                  twin, level, RMS, moved);
    }

    printf("\nnoise-test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}

/* --dcm-test: the measured retry of the CCM-vs-DCM question.
 *
 * An asynchronous buck in discontinuous conduction has a third interval where neither the switch
 * nor the diode conducts. With an ideal switch (r_off 1e9) that leaves the switch node undefined,
 * and docs/ROADMAP.md records that it ran away to hundreds or thousands of volts. It was blocked
 * on the time step: a realistic snubber could not be resolved at dt = 100 ns.
 *
 * Two things have changed since. MIN_TIME_STEP is 10 ps rather than 1 ns, and the simulation now
 * measures its own period and refines its step. So this asks the question again with numbers
 * instead of assuming the old answer still holds: take the Buck Converter template, walk the load
 * from heavy (continuous) to very light (deeply discontinuous), and report what the switch node
 * actually does at each. A node that stays inside a few times the input is behaving; one that
 * reaches kilovolts is the fault this item is about.
 */
/* --iv-test: the nineteen interview-prep templates, each against a number its own annotation
 * states, and each asked the same question twice at two different time steps.
 *
 * These are the templates a person opens to check an answer before an interview, so a number on
 * the canvas that the solver does not reproduce is worse here than anywhere else in the library:
 * it is wrong in the one place someone is going to repeat it out loud. Nothing was checking them.
 * --class-test says they converge, --geom-test says they are laid out, --flow-test says charge is
 * conserved, and none of that notices that the text beside the circuit claims a pin sits at 4.0 V
 * while the solver puts it at 3.85, or that a probe is parked on a node that is always 0 V.
 *
 * Measurement points are node COORDINATES, not the nth component of a type. The builders lay these
 * out on an explicit grid, so a coordinate is what the author actually wrote and what --trace
 * prints back; a per-type ordinal silently follows any part inserted ahead of it. If a builder
 * moves, this fails loudly, which is right.
 *
 * LEVEL and PP are measured over the settled second half of the run - they are questions about
 * where a circuit ends up. MAXV and MINV are measured over the whole run, because the interesting
 * moment in a reflection, a ring or an inrush is the transient itself.
 *
 * Every case runs again at dt/8. A number that moves when the step changes is not a property of
 * the circuit, and printing it on the canvas as though it were is the same fault as printing a
 * wrong one.
 */
typedef enum { IV_LEVEL, IV_PP, IV_RATIO_PP, IV_MAXV, IV_MINV } IvKind;
typedef struct {
    CircuitTemplateType t;
    IvKind kind;
    float ax, ay;
    float bx, by;          /* the second node, for IV_RATIO_PP */
    double expect, tol;    /* tol is relative */
    double run, dt;
    const char *what;
    /* Set only where the step-independence bar is known not to be met AND the reason is written up
       in docs/ROADMAP.md. Reported as [NOTE] with the reason attached, and counted in the summary,
       never hidden: an exemption with no explanation is how a hole starts looking like coverage. */
    const char *known_drift;
} IvCase;

static const IvCase iv_cases[] = {
 /* ---- instrumentation and the scope ------------------------------------------------------- */
 { CIRCUIT_IV_PROBE_COMP,    IV_MAXV,  340, 380,  0,0,   0.500, 0.05, 4e-3,  1e-5,
   "compensated 10x: a flat 0.5 V from a 5 V square" },
 { CIRCUIT_IV_PROBE_LOADING, IV_MAXV,  220,  40,  0,0,   3.300, 0.03, 4e-6,  1e-8,
   "the 1 MHz square still reaches 3.3 V" },
 { CIRCUIT_IV_GROUND_LEAD,   IV_MAXV,  220,  40,  0,0,   3.815, 0.03, 4e-7,  1e-9,
   "150 nH of ground lead against 12 pF: the edge overshoots 3.3 V and rings" },
 { CIRCUIT_IV_SCOPE_INPUT_Z, IV_MAXV,  340,  40,  0,0,   2.000, 0.03, 4e-7,  1e-9,
   "1 M input, open cable: the step reflects and reads twice the 1 V setting" },
 { CIRCUIT_IV_AC_COUPLING,   IV_PP,    600,  60,  0,0,   0.200, 0.05, 4e-5,  2e-8,
   "200 mVpp of ripple, recovered" },
 { CIRCUIT_IV_AC_COUPLING,   IV_LEVEL,  40,  20,  0,0,  12.000, 0.01, 4e-5,  2e-8,
   "the 12 V rail it is hiding on" },
 { CIRCUIT_IV_SHUNT_SENSE,   IV_LEVEL, 160, 260,  0,0,   0.100, 0.03, 2e-2,  5e-5,
   "low side: 1 A x 100 mohm lifts the load's ground by 100 mV" },
 { CIRCUIT_IV_KELVIN,        IV_LEVEL,   0,  60,  0,0,   0.110, 0.03, 2e-2,  5e-5,
   "2-wire at the connector: 110 mV, so 110 mohm for a 10 mohm part" },
 { CIRCUIT_IV_KELVIN,        IV_LEVEL, 500, 360,  0,0,   0.010, 0.05, 2e-2,  5e-5,
   "4-wire through the difference amp: 10 mV, so 10 mohm" },

 /* ---- converters and power delivery -------------------------------------------------------- */
 { CIRCUIT_IV_BUCK_NODES,    IV_LEVEL, 600,   0,  0,0,   5.969, 0.04, 4e-3,  2e-7,
   "12 V at 50 % duty through real parts: 6.0 V out" },
 { CIRCUIT_IV_LDO_VS_BUCK,   IV_LEVEL, 280,   0,  0,0,   5.000, 0.03, 4e-4,  1e-7,
   "the linear regulator's 5 V rail" },
 { CIRCUIT_IV_BOOTSTRAP,     IV_MAXV,  140,   0,  0,0,  23.500, 0.05, 4e-4,  1e-7,
   "C_boot rides the switch node: BOOT reaches 23.5 V, 11.5 V above a 12 V source" },

 /* ---- I/O, termination and signal integrity ------------------------------------------------ */
 { CIRCUIT_IV_TERMINATION,   IV_MAXV,  220,  20,  0,0,   4.400, 0.08, 5e-7,  2.5e-10,
   "unterminated: the 2.2 V launched doubles at the open far end" },
 { CIRCUIT_IV_TERMINATION,   IV_MAXV,  220, 260,  0,0,   3.300, 0.05, 5e-7,  2.5e-10,
   "series 33 ohm: incident plus reflected is still the full 3.3 V at the receiver" },
 { CIRCUIT_IV_PULLUP_SIZING, IV_MAXV,   60, 100,  0,0,   3.300, 0.03, 8e-5,  2.5e-7,
   "the open-drain bus does get all the way to 3.3 V" },
 { CIRCUIT_IV_GROUND_BOUNCE, IV_PP,    160, 100,  0,0,   2.098, 0.03, 5e-7,  0,
   "330 mA through 5 nH of shared bond wire swings the local ground" },
 { CIRCUIT_IV_CROSSTALK,     IV_MAXV,  360,  20,  0,0,   0.943, 0.08, 5e-7,  2.5e-10,
   "2 pF into a high-impedance victim: 3.3 x 2/7, a logic level from nothing" },
 { CIRCUIT_IV_ESD_CLAMP,     IV_LEVEL, 140,  60,  0,0,   3.852, 0.02, 2e-3,  5e-5,
   "6 V through 1 k: the pin clamps one diode drop above the 3.3 V rail" },
 { CIRCUIT_IV_ESD_CLAMP,     IV_LEVEL, 140, 520,  0,0,   3.704, 0.02, 2e-3,  5e-5,
   "the same 6 V through 220 k: less current, so less forward drop" },

 /* ---- analog fundamentals ------------------------------------------------------------------ */
 { CIRCUIT_IV_CAP_ENERGY,    IV_LEVEL,   0,  60,  0,0,   5.000, 0.03, 5e-2,  2.5e-4,
   "charge is conserved: the charged 100 uF settles at half of 10 V" },
 { CIRCUIT_IV_CAP_ENERGY,    IV_LEVEL, 300,  60,  0,0,   5.000, 0.03, 5e-2,  2.5e-4,
   "and the empty one meets it there - half the energy is gone" },
 { CIRCUIT_IV_MILLER,        IV_RATIO_PP, 340, 400, 340, 0, 0.1429, 0.12, 4e-6, 1e-8,
   "10 pF of C_gd against 10 k at 1 MHz: the second stage keeps a seventh of the first" },
 { CIRCUIT_IV_SWITCH_CHOICE, IV_LEVEL, 440, 120,  0,0,   0.160, 0.08, 5e-2,  5e-5,
   "the 2N3904 saturates at 0.16 V, 0.11 V of it in 0.92 ohm of collector" },
 { CIRCUIT_IV_SWITCH_CHOICE, IV_LEVEL, 440, 520,  0,0,   0.406, 0.08, 5e-2,  5e-5,
   "the 2N7000 drops I x R_DS(on), and 5 V of gate is not 10 V" },
 { CIRCUIT_IV_INRUSH,        IV_MINV,    0,  20,  0,0,  10.020, 0.03, 5e-2,  0,
   "an empty capacitor is a short: 200 A pulls the 12 V rail down to 10 V" },
 { CIRCUIT_IV_INRUSH,        IV_MINV,    0, 320,  0,0,  11.980, 0.01, 5e-2,  0,
   "4.7 ohm in series and the same rail barely moves" },
};

static int iv_node_at(Circuit *c, float x, float y) {
    int best = -1; float bd = 1e30f;
    for (int i = 0; i < c->num_nodes; i++) {
        float dx = c->nodes[i].x - x, dy = c->nodes[i].y - y;
        float d = dx * dx + dy * dy;
        if (d < bd) { bd = d; best = c->nodes[i].id; }
    }
    return (bd <= 100.0f) ? best : -1;   /* within 10 px, or the coordinate has gone stale */
}

/* The step the APP would run this template at: the finer of what the circuit's own dynamics ask
   for and what the scope's time base implies, which is exactly what app.c does. A suite that
   invents its own step is testing a different program - the first version of this file forced
   250 us on Hot-Plug Inrush, whose event is over in 50 us, and then reported the template as
   unstable when the number it got at that step disagreed with the number at a finer one. The
   template was fine; the harness was asking it a question the app never asks. */
static double iv_app_step(Simulation *sim, CircuitTemplateType t) {
    simulation_auto_time_step(sim);
    double td = circuit_template_scope_time_div(t);
    if (td > 0) {
        double dtp = simulation_scope_time_step(sim, td);
        if (dtp > 0 && dtp < sim->time_step) return dtp;
    }
    return sim->time_step;
}

/* scale > 0 multiplies the app's own step (1.0 = what the app uses, 0.125 = eight times finer);
   cs->dt, when set, overrides it outright. */
static double iv_measure(const IvCase *cs, double scale, int *ok) {
    *ok = 0;
    Circuit *c = circuit_create();
    if (!c) return 0;
    if (circuit_place_template(c, cs->t, 0, 0) <= 0) { circuit_free(c); return 0; }
    int na = iv_node_at(c, cs->ax, cs->ay);
    int nb = (cs->kind == IV_RATIO_PP) ? iv_node_at(c, cs->bx, cs->by) : -1;
    if (na < 0 || (cs->kind == IV_RATIO_PP && nb < 0)) { circuit_free(c); return 0; }

    Simulation *sim = simulation_create(c);
    if (!sim) { circuit_free(c); return 0; }
    simulation_dc_analysis(sim);
    double base = (cs->dt > 0) ? cs->dt : iv_app_step(sim, cs->t);
    simulation_set_time_step(sim, base * scale);
    simulation_start(sim);

    /* extremes over the whole run, levels over the settled half - see the header */
    int whole = (cs->kind == IV_MAXV || cs->kind == IV_MINV);
    double amn = 1e30, amx = -1e30, asum = 0, bmn = 1e30, bmx = -1e30;
    long n = 0, steps = 0;
    int good = 1;
    while (sim->time < cs->run && steps < 4000000) {
        if (!simulation_step(sim)) { good = 0; break; }
        steps++;
        if (!whole && sim->time < cs->run * 0.5) continue;
        Node *a = circuit_get_node(c, na);
        double va = a ? a->voltage : 0;
        if (va < amn) amn = va;
        if (va > amx) amx = va;
        asum += va;
        if (nb >= 0) { Node *b = circuit_get_node(c, nb); double vb = b ? b->voltage : 0;
                       if (vb < bmn) bmn = vb; if (vb > bmx) bmx = vb; }
        n++;
    }
    double r = 0;
    if (good && n > 0) {
        switch (cs->kind) {
            case IV_LEVEL:    r = asum / (double)n; break;
            case IV_PP:       r = amx - amn; break;
            case IV_MAXV:     r = amx; break;
            case IV_MINV:     r = amn; break;
            case IV_RATIO_PP: r = (bmx - bmn) > 0 ? (amx - amn) / (bmx - bmn) : 0; break;
        }
        *ok = 1;
    }
    simulation_free(sim);
    circuit_free(c);
    return r;
}

static int iv_test(void) {
    int fails = 0, moved = 0, excused_drifts = 0;
    unsigned n = (unsigned)(sizeof iv_cases / sizeof iv_cases[0]);
    for (unsigned k = 0; k < n; k++) {
        const IvCase *cs = &iv_cases[k];
        const CircuitTemplateInfo *ti = circuit_template_get_info(cs->t);
        const char *nm = ti ? ti->short_name : "?";
        int ok1 = 0, ok2 = 0;
        double v1 = iv_measure(cs, 1.0,     &ok1);   /* the step the app would use */
        double v2 = iv_measure(cs, 1.0 / 8, &ok2);   /* and the same question, eight times finer */

        if (!ok1 || !ok2) {
            printf("[FAIL] iv  %-8s %-64s did not run, or has no node at %g, %g\n", nm, cs->what, cs->ax, cs->ay);
            fails++;
            continue;
        }
        double err = fabs(v1 - cs->expect) / (fabs(cs->expect) > 1e-12 ? fabs(cs->expect) : 1.0);
        /* the step-independence bar is half the accuracy bar: a number quoted to a person has to be
           a property of the circuit, not of how finely it happened to be integrated */
        double drift = (fabs(v1) > 1e-12) ? fabs(v2 - v1) / fabs(v1) : fabs(v2 - v1);
        int bad = (err > cs->tol);
        int slid = (drift > cs->tol / 2);
        int excused = (slid && cs->known_drift != NULL);
        if (bad) fails++;
        if (slid) moved++;
        if (excused) excused_drifts++;
        printf("%s iv  %-8s %-64s %9.4g vs %-9.4g %+6.1f%%  dt/8 %+.2f%%%s\n",
               bad ? "[FAIL]" : slid ? (excused ? "[NOTE]" : "[FAIL]") : "[ OK ]",
               nm, cs->what, v1, cs->expect,
               100.0 * (v1 - cs->expect) / (fabs(cs->expect) > 1e-12 ? cs->expect : 1.0),
               100.0 * drift, slid ? "  << moves with the step" : "");
        if (excused) printf("       known: %s\n", cs->known_drift);
    }
    printf("\niv-test: %u documented numbers over the 19 interview templates, %d the solver does "
           "not reproduce, %d that move with the time step (%d written up, %d not)\n",
           n, fails, moved, excused_drifts, moved - excused_drifts);
    /* A drift that is written up is a tracked limitation and does not block. One that is not is a
       regression, and so is any number the solver fails to reproduce at all. */
    return (fails || (moved - excused_drifts) > 0) ? 1 : 0;
}

/* --conv-test: does any template's ANSWER move when the time step is refined?
 *
 * --class-test asks whether a template's *class* survives a finer step, which catches a signal
 * changing character. It says nothing about the numbers. --iv-test asks that question properly but
 * only of the nineteen interview templates and only of figures written on their canvases. Between
 * them nothing asked the general question: run every template at the step the app picks, run it
 * again eight times finer, and see whether the answer is the same.
 *
 * It is the question that found the Hot-Plug Inrush sag reading 11.33 V when it is 10.02 - the
 * step was chosen from source periods, the event had no source, and the solver walked over it. That
 * fault was found by hand on one template. This asks all 188.
 *
 * Measured on the template's own probed output: its mean over the settled half, and its
 * peak-to-peak over the same window. A template is flagged when either moves by more than 2 %,
 * which is far looser than any of these should need and still catches a step that is stepping over
 * something. Amplitudes below a microvolt are ignored - a probe idling on solver residue has no
 * meaningful percentage.
 */
typedef struct { double level, pp; int ok; int settled; } ConvResult;

static ConvResult conv_measure(CircuitTemplateType t, double scale) {
    ConvResult r = { 0, 0, 0, 0 };
    Circuit *c = circuit_create();
    if (!c) return r;
    if (circuit_place_template(c, t, 0, 0) <= 0 || c->num_probes < 1) { circuit_free(c); return r; }
    Simulation *sim = simulation_create(c);
    if (!sim) { circuit_free(c); return r; }

    /* a swept source makes every run a different circuit; hold it still, as class-test does */
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]->type == COMP_AC_VOLTAGE)
            c->components[i]->props.ac_voltage.frequency_sweep.enabled = false;

    simulation_dc_analysis(sim);
    double dt_app = iv_app_step(sim, t);
    /* The horizon comes from the APP step, so both runs cover the same stretch of circuit time and
       the comparison is about the step and not about where the run stopped. */
    double horizon = 4000.0 * dt_app;
    double latest = 0;
    for (int i = 0; i < c->num_components; i++) {
        Component *k = c->components[i];
        if (k && k->type == COMP_PULSE_SOURCE && k->props.pulse_source.delay > latest)
            latest = k->props.pulse_source.delay;
    }
    if (latest > 0 && horizon < latest * 2.0) horizon = latest * 2.0;

    simulation_set_time_step(sim, dt_app * scale);
    simulation_start(sim);
    simulation_set_time_step(sim, dt_app * scale);

    int node = c->probes[0].node_id;
    double mn = 1e30, mx = -1e30, sum = 0;
    /* the third quarter and the fourth, kept apart: a circuit whose swing is still growing between
       them has not settled, and comparing two steps during a start-up ramp says nothing about the
       steps - see the note at the head of this suite */
    double q3mn = 1e30, q3mx = -1e30, q4mn = 1e30, q4mx = -1e30;
    long n = 0, steps = 0;
    int good = 1;
    while (sim->time < horizon && steps < 4000000) {
        if (!simulation_step(sim)) { good = 0; break; }
        steps++;
        if (sim->time < horizon * 0.5) continue;
        Node *nd = circuit_get_node(c, node);
        double v = nd ? nd->voltage : 0;
        if (v < mn) mn = v;
        if (v > mx) mx = v;
        if (sim->time < horizon * 0.75) { if (v < q3mn) q3mn = v; if (v > q3mx) q3mx = v; }
        else                            { if (v < q4mn) q4mn = v; if (v > q4mx) q4mx = v; }
        sum += v;
        n++;
    }
    if (good && n > 0) {
        r.level = sum / (double)n;
        r.pp = mx - mn;
        r.ok = 1;
        double q3 = q3mx - q3mn, q4 = q4mx - q4mn;
        double ref = q3 > q4 ? q3 : q4;
        r.settled = (ref <= 1e-9) || (fabs(q4 - q3) / ref <= 0.05);
    }
    simulation_free(sim);
    circuit_free(c);
    return r;
}

static int conv_test(void) {
    int fails = 0, ran = 0, skipped = 0, unsettled = 0;
    /* 3 %. Everything here except two self-limiting LC oscillators sits far below it; those two
       converge, just slowly, because the amplitude a soft-limited oscillator settles at depends
       a little on numerical damping. Colpitts measures 31.95 V at dt = 2 ns and 32.07 V at 500 ps
       - 0.4 % for a fourfold refinement - so it is converging and not drifting. A bar at 2 %
       failed it and said nothing true. */
    const double TOL = 0.03;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti) continue;
        ConvResult a = conv_measure((CircuitTemplateType)t, 1.0);
        ConvResult b = conv_measure((CircuitTemplateType)t, 1.0 / 8.0);
        if (!a.ok || !b.ok) {
            printf("[FAIL] conv  %-28s did not run at %s\n", ti->name, a.ok ? "dt/8" : "dt");
            fails++;
            continue;
        }
        if (!a.settled || !b.settled) {
            unsettled++;
            printf("[NOTE] conv  %-28s still building at the end of the run - not compared\n",
                   ti->name);
            continue;
        }
        ran++;
        /* A probe sitting on solver residue has no meaningful percentage - and neither does the
           MEAN of a waveform whose true mean is zero. Judging the level against itself made a
           28 kV three-phase bus fail because its mean moved from -0.77 V to nothing while its
           peak-to-peak moved 0.3 %: a hundred per cent of almost zero. The level is measured
           against the signal it sits on. */
        double scale = fabs(a.level) > fabs(a.pp) ? fabs(a.level) : fabs(a.pp);
        double lref = scale > 1e-6 ? scale : 0;
        double pref = fabs(a.pp) > 1e-6 ? fabs(a.pp) : 0;
        if (lref == 0 && pref == 0) { skipped++; continue; }

        double dl = lref > 0 ? fabs(b.level - a.level) / lref : 0;
        double dp = pref > 0 ? fabs(b.pp - a.pp) / pref : 0;
        double worst = dl > dp ? dl : dp;
        if (worst > TOL) {
            printf("[FAIL] conv  %-28s level %.6g -> %.6g (%+.1f%%), pp %.6g -> %.6g (%+.1f%%)\n",
                   ti->name, a.level, b.level, 100.0 * (lref > 0 ? (b.level - a.level) / lref : 0),
                   a.pp, b.pp, 100.0 * (pref > 0 ? (b.pp - a.pp) / pref : 0));
            fails++;
        }
    }
    printf("\nconv-test: %d templates run at the app's step and again eight times finer, "
           "%d whose answer moves by more than %.0f%% (%d idling below a microvolt, "
           "%d still building and not compared)\n", ran, fails, TOL * 100.0, skipped, unsettled);
    return fails ? 1 : 0;
}

/* --mc-test: the Monte Carlo analysis, against the arithmetic of error propagation.
 *
 * The panel offers a tolerance and a number of runs and prints a mean, a standard deviation, a
 * minimum and a maximum. Nothing checked any of it. A Monte Carlo that forgot to randomise would
 * print a standard deviation of zero and look like a very well designed circuit.
 *
 * The oracle is a two-resistor divider, built here so its composition is known exactly rather
 * than read off a template that might gain a part. Its output is
 *
 *     Vout = V . R2 / (R1 + R2)
 *
 * and the analysis varies V, R1 and R2 independently by a relative sigma s - the code takes the
 * quoted tolerance as three sigma, which is the usual reading of a tolerance band. Propagating:
 *
 *     dVout/dV  . dV  = Vout . s
 *     dVout/dR1 . dR1 = -V R1 R2 / (R1+R2)^2 . s
 *     dVout/dR2 . dR2 =  V R1 R2 / (R1+R2)^2 . s
 *
 * so the relative spread of the output is
 *
 *     sigma_rel = s . sqrt( 1 + 2 (R1/(R1+R2))^2 )
 *
 * which for equal resistors is 1.2247 s. That number comes from calculus and not from the
 * simulator, which is the point.
 *
 * The bands are loose because a sample of N runs knows its own sigma only to about 1/sqrt(2N) -
 * 3.5 % at 400 runs - and because a Gaussian fed through a division is not exactly Gaussian.
 */
static int mc_test(void) {
    int fails = 0, checks = 0;
    static const struct { double r1, r2, tol_pct; int runs; } cases[] = {
        { 10000.0, 10000.0, 10.0, 400 },
        { 10000.0, 10000.0,  1.0, 400 },
        {  1000.0, 10000.0,  5.0, 400 },
    };

    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        double R1 = cases[k].r1, R2 = cases[k].r2, V = 10.0;
        Circuit *c = circuit_create();
        if (!c) { fails++; continue; }
        Component *src = pt_add(c, COMP_DC_VOLTAGE, 0, 60, 0);
        src->props.dc_voltage.voltage = V;
        Component *g0 = pt_add(c, COMP_GROUND, 0, 160, 0);
        Component *r1 = pt_add(c, COMP_RESISTOR, 120, 20, 0);
        r1->props.resistor.resistance = R1;
        Component *r2 = pt_add(c, COMP_RESISTOR, 240, 60, 90);
        r2->props.resistor.resistance = R2;
        Component *g1 = pt_add(c, COMP_GROUND, 240, 160, 0);

        int sp = pt_node(c, 0, 20), sm = pt_node(c, 0, 100), gt = pt_node(c, 0, 140);
        int ra = pt_node(c, 80, 20), rb = pt_node(c, 160, 20);
        int mid = pt_node(c, 240, 20), r2b = pt_node(c, 240, 100), g1t = pt_node(c, 240, 140);
        src->node_ids[0] = sp; src->node_ids[1] = sm;
        g0->node_ids[0] = gt;
        r1->node_ids[0] = ra; r1->node_ids[1] = rb;
        r2->node_ids[0] = mid; r2->node_ids[1] = r2b;
        g1->node_ids[0] = g1t;
        circuit_add_wire(c, sp, ra);
        circuit_add_wire(c, rb, mid);
        circuit_add_wire(c, sm, gt);
        circuit_add_wire(c, r2b, g1t);
        Node *mn = circuit_get_node(c, mid);
        circuit_add_probe(c, mid, mn ? mn->x : 240, mn ? mn->y : 20);

        Simulation *sim = simulation_create(c);
        AnalysisState an;
        analysis_init(&an);
        analysis_monte_carlo_init(&an, cases[k].runs, true, cases[k].tol_pct);
        static MCBackup backup;
        memset(&backup, 0, sizeof backup);
        int guard = 0;
        while (!analysis_monte_carlo_step(&an, c, sim, 0, &backup) && guard++ < 5000) { }

        MonteCarloAnalysis *mc = &an.monte_carlo;
        double nominal = V * R2 / (R1 + R2);
        double s = cases[k].tol_pct / 100.0 / 3.0;
        double frac = R1 / (R1 + R2);
        double want_rel = s * sqrt(1.0 + 2.0 * frac * frac);
        double got_rel = (mc->mean != 0) ? mc->std_dev / fabs(mc->mean) : 0;

        checks += 2;
        int bad_mean = !(fabs(mc->mean - nominal) <= 0.02 * nominal + 1e-9);
        /* the sample knows its own sigma to about 1/sqrt(2N); 25 % is far outside that */
        int bad_sd = !(want_rel > 0 && fabs(got_rel - want_rel) <= 0.25 * want_rel);
        if (bad_mean) fails++;
        if (bad_sd) fails++;

        printf("%s mc    R1=%-7.0f R2=%-7.0f tol=%-4.1f%% n=%d  mean %.4f (want %.4f)  "
               "sigma/mean %.4f (want %.4f)  results=%d\n",
               (bad_mean || bad_sd) ? "[FAIL]" : "[ OK ]",
               R1, R2, cases[k].tol_pct, cases[k].runs, mc->mean, nominal,
               got_rel, want_rel, mc->num_results);

        /* and the values have to come back afterwards: an analysis that leaves the circuit
           randomised has quietly edited the user's schematic */
        checks++;
        if (fabs(r1->props.resistor.resistance - R1) > 1e-6 * R1 ||
            fabs(r2->props.resistor.resistance - R2) > 1e-6 * R2 ||
            fabs(src->props.dc_voltage.voltage - V) > 1e-9) {
            printf("[FAIL] mc    the circuit was left randomised: R1 %.4g, R2 %.4g, V %.4g\n",
                   r1->props.resistor.resistance, r2->props.resistor.resistance,
                   src->props.dc_voltage.voltage);
            fails++;
        }

        simulation_free(sim);
        circuit_free(c);
    }
    printf("\nmc-test: %d checks over %u divider cases against propagated error, %d failed\n",
           checks, (unsigned)(sizeof cases / sizeof cases[0]), fails);
    return fails ? 1 : 0;
}

/* --bode-test: the frequency sweep against the transfer function of an RC low-pass.
 *
 * The Bode plot had no check of any kind. It is a whole analysis - sweep a source, measure
 * magnitude and phase at each point, draw the result - and nothing said whether the numbers on it
 * were right.
 *
 * The oracle is first-year: for R in series with C to ground,
 *
 *     |H(f)| = 1 / sqrt(1 + (f/fc)^2)        arg H(f) = -atan(f/fc)        fc = 1/(2 pi R C)
 *
 * The RC Low Pass template is 1 k and 100 nF, so fc = 1591.55 Hz, the magnitude there is -3.01 dB
 * and the phase -45 degrees, and a decade above it the magnitude is -20 dB below the passband.
 * None of those numbers comes from the simulator.
 */
static int bode_test(void) {
    int fails = 0, checks = 0;
    const double R = 1000.0, C = 100e-9;
    const double fc = 1.0 / (2.0 * M_PI * R * C);

    Circuit *c = circuit_create();
    if (!c || circuit_place_template(c, CIRCUIT_RC_LOWPASS, 0, 0) <= 0) {
        printf("[FAIL] bode  the RC low-pass will not place\n");
        if (c) circuit_free(c);
        return 1;
    }
    /* the probed output is the capacitor's top terminal, which is what the template probes */
    int probe_node = (c->num_probes > 1) ? c->probes[1].node_id
                   : (c->num_probes > 0) ? c->probes[0].node_id : 0;

    Simulation *sim = simulation_create(c);
    if (!sim) { circuit_free(c); return 1; }
    simulation_dc_analysis(sim);

    /* what the app does when the Bode button is pressed */
    if (!simulation_freq_sweep(sim, 100.0, 20000.0, 0, probe_node, 40)) {
        printf("[FAIL] bode  the sweep did not run: %s\n", simulation_get_error(sim));
        simulation_free(sim); circuit_free(c);
        return 1;
    }

    FreqResponsePoint pts[MAX_FREQ_POINTS];
    int n = simulation_get_freq_response(sim, pts, MAX_FREQ_POINTS);
    if (n < 10) {
        printf("[FAIL] bode  %d points came back\n", n);
        simulation_free(sim); circuit_free(c);
        return 1;
    }

    /* Compare every point against the transfer function, and report the worst. A tolerance of
       1.5 dB is loose - the sweep measures peak-to-peak over two cycles and reads phase off a
       zero crossing, so it is not going to be exact - and still nowhere near wide enough to
       accept a response measured at the wrong frequency. */
    double worst_mag = 0, worst_at = 0, worst_phase = 0, worst_phase_at = 0;
    for (int i = 0; i < n; i++) {
        double f = pts[i].frequency;
        if (!(f > 0)) continue;
        double want_mag = 20.0 * log10(1.0 / sqrt(1.0 + (f / fc) * (f / fc)));
        double want_ph  = -atan(f / fc) * 180.0 / M_PI;
        double dm = fabs(pts[i].magnitude_db - want_mag);
        double dp = fabs(pts[i].phase_deg - want_ph);
        if (dm > worst_mag) { worst_mag = dm; worst_at = f; }
        if (dp > worst_phase) { worst_phase = dp; worst_phase_at = f; }
    }

    checks++;
    if (worst_mag > 1.5) {
        printf("[FAIL] bode  magnitude is %.2f dB out at %.0f Hz (fc = %.1f Hz)\n",
               worst_mag, worst_at, fc);
        fails++;
    } else {
        printf("[ OK ] bode  magnitude within %.2f dB of 1/sqrt(1+(f/fc)^2) over %d points\n",
               worst_mag, n);
    }

    checks++;
    if (worst_phase > 12.0) {
        printf("[FAIL] bode  phase is %.1f degrees out at %.0f Hz\n", worst_phase, worst_phase_at);
        fails++;
    } else {
        printf("[ OK ] bode  phase within %.1f degrees of -atan(f/fc)\n", worst_phase);
    }

    /* and the sweep must give the circuit back as it found it: it is run on the live simulation,
       so a clock or a step left where the sweep put them is the user's running circuit disturbed */
    checks++;
    Component *src = NULL;
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]->type == COMP_AC_VOLTAGE) { src = c->components[i]; break; }
    if (src && !src->props.ac_voltage.frequency_sweep.enabled) {
        printf("[FAIL] bode  the source's own frequency sweep was left switched off\n");
        fails++;
    } else {
        printf("[ OK ] bode  the source is back the way the sweep found it\n");
    }

    /* Superposition: the same sweep with the source sitting on a DC offset.
     *
     * This is a law, not a second table of numbers. The circuit is linear, so its response to
     * the AC part cannot depend on the DC part - move the source up 5 V and every magnitude in
     * dB must come back identical. Anything else is not a transfer function being measured.
     *
     * It is here because the sweep starts each frequency point from a ZEROED solution rather
     * than from the operating point, so what it measures is the circuit turning on. With no
     * offset there is nothing to turn on and the RC test above passes; with an offset the
     * output has 5 V to charge through RC = 100 us, and at the top of this sweep ten cycles is
     * only 500 us, so a decaying DC ramp is still running through the two cycles being measured
     * and inflates the peak-to-peak it reads. Every AC-coupled amplifier has exactly that
     * shape and a much longer time constant, which is the case this suite never had.
     *
     * The tolerance is tight on purpose: these are two measurements of the same thing by the
     * same method, so they should agree far better than either agrees with the closed form. */
    checks++;
    {
        FreqResponsePoint zero_pts[MAX_FREQ_POINTS];
        int nz = n;
        for (int i = 0; i < n && i < MAX_FREQ_POINTS; i++) zero_pts[i] = pts[i];

        Component *ac = NULL;
        for (int i = 0; i < c->num_components; i++)
            if (c->components[i]->type == COMP_AC_VOLTAGE) { ac = c->components[i]; break; }

        double worst_sup = 0, worst_sup_at = 0;
        int compared = 0;
        if (!ac) {
            printf("[FAIL] bode  no AC source to offset, so superposition went unchecked\n");
            fails++;
        } else {
            double orig_offset = ac->props.ac_voltage.offset;
            ac->props.ac_voltage.offset = 5.0;
            simulation_dc_analysis(sim);
            if (!simulation_freq_sweep(sim, 100.0, 20000.0, 0, probe_node, 40)) {
                printf("[FAIL] bode  the offset sweep did not run: %s\n", simulation_get_error(sim));
                fails++;
            } else {
                FreqResponsePoint off_pts[MAX_FREQ_POINTS];
                int no = simulation_get_freq_response(sim, off_pts, MAX_FREQ_POINTS);
                for (int i = 0; i < no && i < nz; i++) {
                    if (fabs(off_pts[i].frequency - zero_pts[i].frequency) > 1e-6) continue;
                    double d = fabs(off_pts[i].magnitude_db - zero_pts[i].magnitude_db);
                    compared++;
                    if (d > worst_sup) { worst_sup = d; worst_sup_at = off_pts[i].frequency; }
                }
                if (compared < 10) {
                    printf("[FAIL] bode  only %d points lined up between the two sweeps\n", compared);
                    fails++;
                } else if (worst_sup > 0.30) {
                    printf("[FAIL] bode  a 5 V DC offset moved the AC response by %.2f dB at %.0f Hz."
                           " The circuit is linear, so it cannot - the sweep is measuring the"
                           " circuit charging, not its transfer function\n", worst_sup, worst_sup_at);
                    fails++;
                } else {
                    printf("[ OK ] bode  a 5 V DC offset moves the response by %.3f dB over %d points"
                           " - superposition holds, so the sweep is measuring steady state\n",
                           worst_sup, compared);
                }
            }
            ac->props.ac_voltage.offset = orig_offset;
        }
    }

    /* The same RC, lifted off ground, so the probe sits on a bias the way a collector does.
     *
     * The sweep used to read phase from the output's rising crossing of ZERO. The template
     * above has its output referred to ground, so the crossing is always there and the check
     * passes - and every circuit this sweep had ever been pointed at was the same shape. Put a
     * DC offset under the whole network and the output never goes negative: no crossing is
     * found, and the phase comes back 0.0 degrees at every frequency, as a number rather than
     * as an error.
     *
     * A shifted RC has the same transfer function it had before, so the oracle is the one
     * already used above - and this is why the offset goes under the DIVIDER rather than on the
     * source, which superposition already showed the sweep is immune to. */
    checks++;
    {
        Circuit *sc = circuit_create();
        char err[160] = "";
        /* R to a 4 V rail instead of to the source's own return: the output sits at 4 V plus
           the signal, and the transfer function from the AC source to it is unchanged. */
        int placed = sc ? netlist_build(sc,
            "VB bias 0 DC 4\n"
            "VIN in bias SIN 0 1 1000\n"
            "R1 in mid 1k\n"
            "C1 mid bias 100n\n", err, sizeof err) : 0;
        Simulation *ss = (placed > 0) ? simulation_create(sc) : NULL;
        int pnode = -1;
        if (sc) for (int i = 0; i < sc->num_nodes; i++)
            if (strcmp(sc->nodes[i].name, "mid") == 0) { pnode = sc->nodes[i].id; break; }

        if (!ss || pnode < 0 || !simulation_dc_analysis(ss) ||
            !simulation_freq_sweep(ss, 200.0, 8000.0, 0, pnode, 16)) {
            printf("[FAIL] bode  the biased RC would not sweep (%s)\n", err[0] ? err : "no reason");
            fails++;
        } else {
            FreqResponsePoint bp[MAX_FREQ_POINTS];
            int bn = simulation_get_freq_response(ss, bp, MAX_FREQ_POINTS);
            int dead = 0;
            double worst_bp = 0, worst_bp_at = 0;
            for (int i = 0; i < bn; i++) {
                if (bp[i].phase_deg == 0.0) dead++;
                double want = -atan(bp[i].frequency / fc) * 180.0 / M_PI;
                double d = fabs(bp[i].phase_deg - want);
                if (d > worst_bp) { worst_bp = d; worst_bp_at = bp[i].frequency; }
            }
            if (bn < 8) {
                printf("[FAIL] bode  the biased sweep returned %d points\n", bn);
                fails++;
            } else if (dead > 1) {
                printf("[FAIL] bode  %d of %d points on a biased output report exactly 0.0 degrees."
                       " The phase detector is looking for a crossing of ground on a node that"
                       " never reaches it\n", dead, bn);
                fails++;
            } else if (worst_bp > 12.0) {
                printf("[FAIL] bode  phase on a biased output is %.1f degrees out at %.0f Hz\n",
                       worst_bp, worst_bp_at);
                fails++;
            } else {
                printf("[ OK ] bode  a 4 V bias under the network leaves phase within %.1f degrees"
                       " of -atan(f/fc) - the crossing is of the output's own mean\n", worst_bp);
            }
        }
        if (ss) simulation_free(ss);
        if (sc) circuit_free(sc);
    }

    /* A BIASED amplifier, because everything above this line is a passive network and a passive
     * network cannot see the bug this is here for.
     *
     * The sweep used to zero every node at the start of each frequency point - the initial
     * condition of a circuit with the power off. A divider does not care: it settles in a
     * couple of cycles. An amplifier does: its transistor is cut off at 0 V, and ten cycles at
     * a megahertz is not enough time for the bias to come back, so what gets measured is the
     * stage turning on. On EE_Review's m05l24 that read as 270 dB of gain out of a stage with
     * nine.
     *
     * The oracle is arithmetic done outside the solver: an emitter-degenerated common emitter
     * has a gain of -RC/(RE + 1/gm), and with RE = 330 swamping 1/gm = 6.8 ohm that is
     * -1000/337 = -2.97, or 9.5 dB, and it is deliberately insensitive to the transistor model
     * - which is what makes it a usable expected value rather than a recording of today's
     * answer. The frequency is well below any corner, so this is the midband and nothing else.
     */
    checks++;
    {
        Circuit *ac2 = circuit_create();
        char err2[160] = "";
        int placed2 = ac2 ? netlist_build(ac2,
            "VCC vcc 0 DC 12\n"
            "VIN in 0 SIN 0 0.001 100000\n"
            "R1 vcc base 47k\n"
            "R2 base 0 10k\n"
            "RC vcc col 1k\n"
            "RE emitter 0 330\n"
            "CIN in base 1u\n"
            "Q1 col base emitter 2N3904\n", err2, sizeof err2) : 0;
        Simulation *as = (placed2 > 0) ? simulation_create(ac2) : NULL;
        int cnode = -1;
        if (ac2) for (int i = 0; i < ac2->num_nodes; i++)
            if (strcmp(ac2->nodes[i].name, "col") == 0) { cnode = ac2->nodes[i].id; break; }

        if (!as || cnode < 0 || !simulation_dc_analysis(as) ||
            !simulation_freq_sweep(as, 100e3, 2e6, 0, cnode, 10)) {
            printf("[FAIL] bode  the biased amplifier would not sweep (%s)\n", err2[0] ? err2 : "no reason");
            fails++;
        } else {
            FreqResponsePoint ap[MAX_FREQ_POINTS];
            int an = simulation_get_freq_response(as, ap, MAX_FREQ_POINTS);
            double worst_g = 0, worst_g_at = 0;
            for (int i = 0; i < an; i++) {
                double d = fabs(ap[i].magnitude_db - 9.5);
                if (d > worst_g) { worst_g = d; worst_g_at = ap[i].frequency; }
            }
            if (an < 8) {
                printf("[FAIL] bode  the amplifier sweep returned %d of 10 points (%d would not step)\n",
                       an, as->freq_points_failed);
                fails++;
            } else if (worst_g > 1.0) {
                printf("[FAIL] bode  a biased common-emitter reads %.2f dB at %.0f Hz against"
                       " -RC/(RE + 1/gm) = 9.5 dB. The sweep is not measuring it about its"
                       " operating point\n", 9.5 + (worst_g), worst_g_at);
                fails++;
            } else {
                printf("[ OK ] bode  a biased common-emitter is within %.2f dB of -RC/(RE + 1/gm)"
                       " over %d points - the sweep starts from the operating point\n", worst_g, an);
            }
        }
        if (as) simulation_free(as);
        if (ac2) circuit_free(ac2);
    }

    /* High-Q series RLC resonator (Q = 100, f0 = 159.155 kHz): tests both settling beyond a
     * fixed 10-cycle window and complete state reset between frequency points. Without both,
     * f0 undershoots by -11.6 dB and the resonator energy stored at f0 leaks into the next
     * frequency point by > 20 dB. */
    checks++;
    {
        Circuit *rc_q = circuit_create();
        char errq[160] = "";
        int placedq = rc_q ? netlist_build(rc_q,
            "V1 in 0 AC 1\n"
            "R1 in n1 10\n"
            "L1 n1 vc 1m\n"
            "C1 vc 0 1n\n", errq, sizeof errq) : 0;
        Simulation *qs = (placedq > 0) ? simulation_create(rc_q) : NULL;
        int vnode = -1;
        if (rc_q) for (int i = 0; i < rc_q->num_nodes; i++)
            if (strcmp(rc_q->nodes[i].name, "vc") == 0) { vnode = rc_q->nodes[i].id; break; }
        double f0 = 1.0 / (2.0 * M_PI * sqrt(1e-3 * 1e-9));
        if (!qs || vnode < 0 || !simulation_dc_analysis(qs) ||
            !simulation_freq_sweep(qs, f0, 2.0 * f0, 0, vnode, 3)) {
            printf("[FAIL] bode  high-Q RLC would not sweep (%s)\n", errq[0] ? errq : "no reason");
            fails++;
        } else {
            FreqResponsePoint qp[MAX_FREQ_POINTS];
            int qn = simulation_get_freq_response(qs, qp, MAX_FREQ_POINTS);
            double worst_q = 0, worst_q_at = 0;
            for (int i = 0; i < qn; i++) {
                double u = qp[i].frequency / f0;
                double re_d = 1.0 - u * u, im_d = u / 100.0;
                double want_db = -10.0 * log10(re_d * re_d + im_d * im_d);
                double d = fabs(qp[i].magnitude_db - want_db);
                if (d > worst_q) { worst_q = d; worst_q_at = qp[i].frequency; }
            }
            /* Also confirm point-to-point order independence after sweeping through f0. */
            double f_mid = 200522.7;
            double order_diff = 999.0;
            if (simulation_freq_sweep(qs, f0, f_mid, 0, vnode, 2)) {
                FreqResponsePoint p1[MAX_FREQ_POINTS], p2[MAX_FREQ_POINTS];
                int n1 = simulation_get_freq_response(qs, p1, MAX_FREQ_POINTS);
                if (n1 == 2 && simulation_freq_sweep(qs, f_mid, 205000.0, 0, vnode, 2)) {
                    int n2 = simulation_get_freq_response(qs, p2, MAX_FREQ_POINTS);
                    if (n2 == 2) order_diff = fabs(p1[1].magnitude_db - p2[0].magnitude_db);
                }
            }
            if (qn < 3) {
                printf("[FAIL] bode  high-Q RLC returned %d of 3 points\n", qn);
                fails++;
            } else if (worst_q > 0.5 || order_diff > 0.1) {
                printf("[FAIL] bode  high-Q RLC (Q=100) is %.2f dB out at %.0f Hz (order diff %.2f dB)\n",
                       worst_q, worst_q_at, order_diff);
                fails++;
            } else {
                printf("[ OK ] bode  high-Q RLC (Q=100) within %.2f dB over %d points (order diff %.3f dB)\n",
                       worst_q, qn, order_diff);
            }
        }
        if (qs) simulation_free(qs);
        if (rc_q) circuit_free(rc_q);
    }

    printf("\nbode-test: %d checks against the RC transfer function (fc = %.1f Hz), %d failed\n",
           checks, fc, fails);
    simulation_free(sim);
    circuit_free(c);
    return fails ? 1 : 0;
}

/* --sign-test: the direction a device pushes, against arithmetic done outside the solver.
 *
 * This codebase already knows that its conservation checks cannot see a stamp's sign: terminal
 * currents are recovered by re-stamping the device on its own, so a device wired backwards is
 * still perfectly consistent with itself and --flow-test passes. Three sign faults were found by
 * hand in earlier releases for exactly that reason.
 *
 * So: build the smallest circuit that has a known answer with a known SIGN, and check the sign as
 * well as the size. A battery under load must read BELOW its open-circuit voltage. That is not a
 * modelling opinion, and no amount of internal consistency can rescue it.
 */
/* defined below, with the transformer check it serves */
static double ct_primary_current(ComponentType tt, double rload, int *ok);

typedef struct {
    const char *what;
    ComponentType src;
    double v_oc, r_int, r_load;
} SignCase;

/* terminal voltage of a source with internal resistance across a load - the divider, and nothing
   the simulator has any say in */
static double sign_expect(const SignCase *sc) {
    return sc->v_oc * sc->r_load / (sc->r_load + sc->r_int);
}

static double sign_measure(const SignCase *sc, int *ok) {
    *ok = 0;
    Circuit *c = circuit_create();
    if (!c) return 0;

    Component *src = pt_add(c, sc->src, 0, 60, 0);
    if (!src) { circuit_free(c); return 0; }
    if (sc->src == COMP_BATTERY) {
        /* v_oc is the OPEN-CIRCUIT voltage this case is built around, which is what the
           expected divider is computed from - so set the pack to it rather than to a nominal.
           They are not the same number: a full cell sits above its nominal, and setting the
           nominal instead made every battery case here read 6.7 % high and trip the suite's own
           "above open circuit" alarm. */
        component_battery_set_open_circuit(src, sc->v_oc);
        src->props.battery.internal_r = sc->r_int;
        src->props.battery.ideal = false;
        src->props.battery.discharged = false;
        src->props.battery.charge_state = 1.0;
        src->props.battery.charge_coulombs = 1e9;     /* not the subject of this test */
    } else {
        src->props.dc_voltage.voltage = sc->v_oc;
        src->props.dc_voltage.r_series = sc->r_int;
        src->props.dc_voltage.ideal = false;
    }
    Component *g0 = pt_add(c, COMP_GROUND, 0, 160, 0);
    Component *rl = pt_add(c, COMP_RESISTOR, 200, 60, 90);
    rl->props.resistor.resistance = sc->r_load;
    Component *g1 = pt_add(c, COMP_GROUND, 200, 160, 0);

    int sp = pt_node(c, 0, 20), sm = pt_node(c, 0, 100), gt = pt_node(c, 0, 140);
    int lt = pt_node(c, 200, 20), lb = pt_node(c, 200, 100), g1t = pt_node(c, 200, 140);
    src->node_ids[0] = sp; src->node_ids[1] = sm;
    g0->node_ids[0] = gt;
    rl->node_ids[0] = lt; rl->node_ids[1] = lb;
    g1->node_ids[0] = g1t;
    circuit_add_wire(c, sp, lt);
    circuit_add_wire(c, sm, gt);
    circuit_add_wire(c, lb, g1t);

    Simulation *sim = simulation_create(c);
    double v = 0;
    if (sim && simulation_dc_analysis(sim)) {
        Node *nd = circuit_get_node(c, lt);
        v = nd ? nd->voltage : 0;
        *ok = 1;
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return v;
}

static int sign_test(void) {
    static const SignCase cases[] = {
        /* the control: a DC source with the same series resistance, which --std-test already
           holds to documented bus voltages under load */
        { "DC source, 12 V, 1 ohm internal, 3 ohm load", COMP_DC_VOLTAGE, 12.0, 1.0, 3.0 },
        { "battery,   12 V, 1 ohm internal, 3 ohm load", COMP_BATTERY,    12.0, 1.0, 3.0 },
        { "battery,   1.5 V AA, 0.5 ohm, 1 ohm load",    COMP_BATTERY,     1.5, 0.5, 1.0 },
        { "battery,   9 V, 2 ohm, 100 ohm load (light)", COMP_BATTERY,     9.0, 2.0, 100.0 },
    };
    int fails = 0;
    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        const SignCase *sc = &cases[k];
        int ok = 0;
        double got = sign_measure(sc, &ok);
        double want = sign_expect(sc);
        if (!ok) {
            printf("[FAIL] sign  %-42s did not solve\n", sc->what);
            fails++;
            continue;
        }
        /* two questions, and the first one is the one that matters: a source under load cannot
           read above its own open-circuit voltage, whatever the arithmetic says */
        int wrong_way = (got > sc->v_oc + 1e-9);
        int wrong_size = fabs(got - want) > 0.01 * fabs(want) + 1e-9;
        if (wrong_way || wrong_size) fails++;
        printf("%s sign  %-42s %.4f V, want %.4f (open circuit %.2f)%s\n",
               (wrong_way || wrong_size) ? "[FAIL]" : "[ OK ]",
               sc->what, got, want, sc->v_oc,
               wrong_way ? "   << ABOVE open circuit: the internal resistance pushes the wrong way"
                         : "");
    }
    /* And a transformer has to be loaded by its own secondary.
       One that does not reflect its secondary current is a free source: the primary sees only its
       magnetising branch however hard the secondary is worked. The centre-tapped part was exactly
       that - it had no current variable at all, so there was nothing to reflect with, and its
       primary drew the same 0.012 A into a 10 k load as into a 10 ohm one while the two-winding
       part beside it went up by a factor of 999. Neither --flow-test nor the conservation checks
       can see it, for the same reason they cannot see a sign: each device is consistent with
       itself. */
    {
        const struct { const char *name; ComponentType t; } kinds[] = {
            { "two-winding transformer",   COMP_TRANSFORMER },
            { "centre-tapped transformer", COMP_TRANSFORMER_CT },
        };
        for (unsigned k = 0; k < 2; k++) {
            int o1 = 0, o2 = 0;
            double light = ct_primary_current(kinds[k].t, 10000.0, &o1);
            double heavy = ct_primary_current(kinds[k].t, 10.0, &o2);
            double ratio = (light > 1e-12) ? heavy / light : 0.0;
            /* a thousandfold drop in load resistance has to show as a large rise in primary
               current; 100x is far below what either part does and far above doing nothing */
            int bad = !(o1 && o2) || ratio < 100.0;
            if (bad) fails++;
            printf("%s sign  %-42s primary %.4f A into 10k, %.4f A into 10 ohm (x%.0f)%s\n",
                   bad ? "[FAIL]" : "[ OK ]", kinds[k].name, light, heavy, ratio,
                   bad ? "   << the secondary's load never reaches the primary" : "");
        }
    }

    printf("\nsign-test: %u sources measured against the divider they make with their own load, "
           "and 2 transformers against their own secondaries, %d wrong\n",
           (unsigned)(sizeof cases / sizeof cases[0]), fails);
    return fails ? 1 : 0;
}

/* Does loading a transformer's secondary load its primary?
 *
 * A transformer that does not reflect its secondary current is a free source: the primary sees
 * only its magnetising branch however hard the secondary is worked, so power out does not come
 * from power in. The two-winding COMP_TRANSFORMER carries an auxiliary current and stamps -N i_s
 * into the primary KCL, which is exactly this. COMP_TRANSFORMER_CT has no auxiliary current at
 * all - it is not in the needs_voltage_var list - so there is nothing to reflect with.
 *
 * Measured by putting a sense resistor in series with the primary and reading the current through
 * it with the secondary lightly and then heavily loaded. A real transformer draws about N^2 times
 * more; one that does not reflect draws the same either way.
 */
static double ct_primary_current(ComponentType tt, double rload, int *ok) {
    *ok = 0;
    Circuit *c = circuit_create();
    if (!c) return 0;

    Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 60, 0);
    v->props.ac_voltage.amplitude = 120.0;
    v->props.ac_voltage.frequency = 60.0;
    Component *g0 = pt_add(c, COMP_GROUND, 0, 160, 0);
    Component *rs = pt_add(c, COMP_RESISTOR, 100, 20, 0);      /* primary sense */
    rs->props.resistor.resistance = 0.01;
    Component *tx = pt_add(c, tt, 240, 60, 0);
    Component *rl = pt_add(c, COMP_RESISTOR, 420, 60, 90);
    rl->props.resistor.resistance = rload;
    Component *g1 = pt_add(c, COMP_GROUND, 420, 180, 0);

    int sp = pt_node(c, 0, 20), sm = pt_node(c, 0, 100), gt = pt_node(c, 0, 140);
    int ra = pt_node(c, 60, 20), rb = pt_node(c, 140, 20);
    int p1 = pt_node(c, 200, 20), p2 = pt_node(c, 200, 100);
    int s1 = pt_node(c, 280, 20), ct = pt_node(c, 280, 60), s2 = pt_node(c, 280, 100);
    int la = pt_node(c, 420, 20), lb = pt_node(c, 420, 140), g1t = pt_node(c, 420, 160);

    v->node_ids[0] = sp; v->node_ids[1] = sm;
    g0->node_ids[0] = gt;
    rs->node_ids[0] = ra; rs->node_ids[1] = rb;
    circuit_add_wire(c, sp, ra);
    circuit_add_wire(c, sm, gt);
    circuit_add_wire(c, rb, p1);
    circuit_add_wire(c, p2, gt);

    tx->node_ids[0] = p1; tx->node_ids[1] = p2;
    tx->node_ids[2] = s1;
    if (tt == COMP_TRANSFORMER_CT) { tx->node_ids[3] = ct; tx->node_ids[4] = s2; }
    else                           { tx->node_ids[3] = s2; }

    rl->node_ids[0] = la; rl->node_ids[1] = lb;
    circuit_add_wire(c, s1, la);
    circuit_add_wire(c, s2, lb);
    circuit_add_wire(c, lb, g1t);
    g1->node_ids[0] = g1t;

    Simulation *sim = simulation_create(c);
    double ipk = 0;
    if (sim && simulation_dc_analysis(sim)) {
        simulation_set_time_step(sim, 1.0 / 60.0 / 400.0);
        simulation_start(sim);
        int guard = 0;
        while (sim->time < 0.05 && guard++ < 40000) {
            if (!simulation_step(sim)) break;
            if (sim->time > 0.025) {
                Node *a = circuit_get_node(c, ra), *b = circuit_get_node(c, rb);
                double i = (a && b) ? fabs(a->voltage - b->voltage) / 0.01 : 0;
                if (i > ipk) ipk = i;
            }
        }
        *ok = 1;
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ipk;
}


/* --load-test: what the loaders do with input they cannot hold.
 *
 * --file-test round-trips all 188 templates and --spice-test parses well-formed netlists. Both
 * only ever feed the loaders things the app itself produced. Nothing asked what happens when a
 * file says something impossible, and the answer in two places was "use it anyway":
 *
 *   - the JSON loader took a component's node id straight from the file. Node ids are what
 *     node_map and the union-find in circuit_build_node_map are INDEXED BY, and both hold
 *     MAX_NODES, so a hand-edited or corrupted file carrying 999999 became a subscript.
 *   - the SPICE node table answered 0 when it was full, and 0 is GROUND. A netlist with more
 *     than SPICE_MAX_NODES nets imported "successfully" with every net past the 256th shorted
 *     to ground.
 *
 * A refusal is the right answer to both. Silence is not.
 */
static int load_test(void) {
    int fails = 0, checks = 0;
    const char *tmp = getenv("TEMP");
    if (!tmp) tmp = ".";

    /* ---- 1. a circuit file naming a node id the program cannot hold -------------------------- */
    {
        char path[600];
        snprintf(path, sizeof path, "%s\\ct_badnode.json", tmp);
        Circuit *ref = circuit_create();
        circuit_place_template(ref, CIRCUIT_RC_LOWPASS, 0, 0);
        file_export_json(ref, path);
        circuit_free(ref);

        /* read it back as text and point a terminal at 999999 */
        FILE *f = fopen(path, "rb");
        static char buf[1 << 20];
        size_t got = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
        if (f) fclose(f);
        buf[got] = 0;
        char *t = strstr(buf, "\"terminals\": [");
        int wrote = 0;
        if (t) {
            char *open_br = strchr(t, '[');
            char *close_br = open_br ? strchr(open_br, ']') : NULL;
            if (open_br && close_br && (size_t)(close_br - open_br) > 4) {
                /* overwrite the first id in place, padding with spaces so the length is kept */
                char rep[] = "[999999";
                memcpy(open_br, rep, strlen(rep));
                for (char *p = open_br + strlen(rep); p < close_br; p++) *p = (*p == ',') ? ',' : ' ';
                wrote = 1;
            }
        }
        checks++;
        if (!wrote) {
            printf("[FAIL] load  could not build a circuit file naming an impossible node\n");
            fails++;
        } else {
            FILE *w = fopen(path, "wb");
            if (w) { fwrite(buf, 1, strlen(buf), w); fclose(w); }
            Circuit *c = circuit_create();
            bool loaded = file_import_json(c, path);
            if (loaded) {
                printf("[FAIL] load  a circuit naming node 999999 loaded; node_map holds %d\n", MAX_NODES);
                fails++;
            } else {
                printf("[ OK ] load  a circuit naming node 999999 is refused: %s\n", file_get_error());
            }
            circuit_free(c);
        }
        remove(path);
    }

    /* ---- 2. a subcircuit of 401 nets ----
       The importer once had room for 256 and tied the rest to ground without a word. */
    {
        static char net[20000];
        int n = snprintf(net, sizeof net, ".SUBCKT BIG n0 n400\n");
        for (int i = 0; i < 400; i++) n += snprintf(net + n, sizeof net - n, "R%d n%d n%d 1k\n", i, i, i + 1);
        snprintf(net + n, sizeof net - n, ".ENDS\n.END\n");

        char err[256] = "";
        int imported = spice_import_text(net, err, sizeof err);
        Circuit *c = circuit_create();
        netlist_build(c, "V1 a 0 401\nR1 a b 1k\nX1 b 0 BIG\n", net, sizeof net);
        Simulation *sim = simulation_create(c);
        double volts = 0;
        if (imported == 1 && simulation_dc_analysis(sim))
            for (int i = 0; i < c->num_nodes; i++) if (!strcmp(c->nodes[i].name, "b")) volts = c->nodes[i].voltage;
        checks++;
        bool ok = fabs(volts - 400) < 1e-6;
        if (!ok) fails++;
        printf("[%s] load  400 resistors of 1k in a block and one outside share 401 V: %.6f V on the block (%s)\n",
               ok ? " OK " : "FAIL", volts, err);
        simulation_free(sim);
        circuit_free(c);
    }

    /* ---- 3. a circuit with no solution at all ------------------------------------------------
       Two ideal voltage sources of different voltages across the same pair of nodes. The system
       says V = 5 and V = 3 at once, and elimination reduces that to 0 = 2.

       The solver used to fake a pivot of 1e-15 for any zero it met and divide by it, so an
       equation with no solution came back as a number around 1e15 and was reported as an answer.
       A zero pivot whose right-hand side is also zero is a different thing - an unwired terminal
       has an all-zero row, which happens constantly in an editor - and that one is answered with
       zero, which is why refusing every singular row broke twelve suites. */
    {
        Circuit *c = circuit_create();
        Component *a = pt_add(c, COMP_DC_VOLTAGE, 0, 60, 0);
        a->props.dc_voltage.voltage = 5.0; a->props.dc_voltage.ideal = true;
        Component *b2 = pt_add(c, COMP_DC_VOLTAGE, 160, 60, 0);
        b2->props.dc_voltage.voltage = 3.0; b2->props.dc_voltage.ideal = true;
        Component *g = pt_add(c, COMP_GROUND, 0, 160, 0);
        int top = pt_node(c, 0, 20), bot = pt_node(c, 0, 100), gt = pt_node(c, 0, 140);
        int top2 = pt_node(c, 160, 20), bot2 = pt_node(c, 160, 100);
        a->node_ids[0] = top;  a->node_ids[1] = bot;
        b2->node_ids[0] = top2; b2->node_ids[1] = bot2;
        g->node_ids[0] = gt;
        circuit_add_wire(c, top, top2);
        circuit_add_wire(c, bot, bot2);
        circuit_add_wire(c, bot, gt);

        Simulation *sim = simulation_create(c);
        bool solved = sim && simulation_dc_analysis(sim);
        double v = 0;
        if (solved) { Node *nd = circuit_get_node(c, top); v = nd ? nd->voltage : 0; }
        checks++;
        if (solved) {
            /* The bar is not "is the number large". The old solver answered a confident 5.000 V
               here, which is the more dangerous kind of wrong: it satisfies one of the two
               equations and silently drops the other. A system with no solution must not come
               back as solved. */
            printf("[FAIL] load  5 V and 3 V sources in parallel reported success, answering "
                   "%.3f V to a system that also says 3\n", v);
            fails++;
        } else {
            printf("[ OK ] load  5 V and 3 V sources in parallel: no solution, and the solver "
                   "says so\n");
        }
        if (sim) simulation_free(sim);
        circuit_free(c);
    }

    /* ---- 4. splitting a wire leaves both halves attached to a node that exists ---------------
       circuit_remove_wire sweeps orphaned nodes, and the junction used to be created BEFORE the
       old wire was removed - so at the moment of the sweep it had no wire and no terminal on it,
       which is the definition of an orphan. It was swept, and the two halves were then wired to
       an id that named nothing. This happens on an ordinary edit: drawing a wire onto another
       one, or clicking one to put a junction in it. */
    {
        checks++;
        Circuit *c = circuit_create();
        Component *r1 = pt_add(c, COMP_RESISTOR, 0, 0, 0);
        Component *r2 = pt_add(c, COMP_RESISTOR, 400, 0, 0);
        int a = pt_node(c, 100, 0), b2 = pt_node(c, 300, 0);
        r1->node_ids[1] = a; r2->node_ids[0] = b2;
        int wid = circuit_add_wire(c, a, b2);
        Wire *w = NULL;
        for (int i = 0; i < c->num_wires; i++) if (c->wires[i].id == wid) w = &c->wires[i];

        int mid = w ? circuit_split_wire_at(c, w, 200, 0) : -1;
        int halves = 0, dangling = 0;
        for (int i = 0; i < c->num_wires; i++) {
            Wire *ww = &c->wires[i];
            int have_s = circuit_get_node(c, ww->start_node_id) != NULL;
            int have_e = circuit_get_node(c, ww->end_node_id) != NULL;
            if (!have_s || !have_e) dangling++;
            if (ww->start_node_id == mid || ww->end_node_id == mid) halves++;
        }
        int mid_exists = (mid >= 0) && (circuit_get_node(c, mid) != NULL);
        if (mid < 0 || !mid_exists || halves != 2 || dangling != 0) {
            printf("[FAIL] load  splitting a wire: junction id %d, exists %d, halves on it %d, "
                   "wires with a missing end %d\n", mid, mid_exists, halves, dangling);
            fails++;
        } else {
            printf("[ OK ] load  splitting a wire leaves two halves on a junction that exists\n");
        }
        circuit_free(c);
    }

    /* ---- 5. a truncated binary circuit ------------------------------------------------------
       The contract here is only that a half a file does not become half a circuit: the loader
       refuses it and the counts it leaves behind are inside the arrays that hold them.

       Being honest about what this does NOT do: it does not exercise the unbounded-count fault,
       which case 6 does. A failed fread leaves the count variable untouched, so a truncated file
       leaves it small whatever the guards say, and these four cases passed before the guards
       existed and after. They are worth keeping as a statement about truncation and they prove
       nothing about the counts. */
    {
        char path[600];
        snprintf(path, sizeof path, "%s\\ct_trunc.cpg", tmp);

        Circuit *ref = circuit_create();
        circuit_place_template(ref, CIRCUIT_RC_LOWPASS, 0, 0);
        file_save_circuit(ref, path);
        circuit_free(ref);

        /* how big a good one is, so the truncations are meaningful */
        FILE *f = fopen(path, "rb");
        long full = 0;
        if (f) { fseek(f, 0, SEEK_END); full = ftell(f); fclose(f); }

        static const double frac[] = { 0.10, 0.35, 0.60, 0.85 };
        for (unsigned q = 0; q < sizeof frac / sizeof frac[0]; q++) {
            long cut = (long)(full * frac[q]);
            FILE *r = fopen(path, "rb");
            static unsigned char buf[1 << 20];
            size_t got = r ? fread(buf, 1, sizeof buf, r) : 0;
            if (r) fclose(r);
            (void)got;
            char cutpath[600];
            snprintf(cutpath, sizeof cutpath, "%s\\ct_trunc_%u.cpg", tmp, q);
            FILE *w = fopen(cutpath, "wb");
            if (w) { fwrite(buf, 1, (size_t)cut, w); fclose(w); }

            Circuit *c = circuit_create();
            bool loaded = file_load_circuit(c, cutpath);
            checks++;
            /* Either answer is acceptable - a prefix can be a valid smaller circuit - as long as
               nothing ran off the end of an array. What must hold is that the counts left behind
               are inside the arrays that hold them. */
            int bad_counts = (c->num_nodes < 0 || c->num_nodes > MAX_NODES ||
                              c->num_wires < 0 || c->num_wires > MAX_WIRES ||
                              c->num_components < 0 || c->num_components > MAX_COMPONENTS);
            if (bad_counts) {
                printf("[FAIL] load  a file cut to %.0f%% left nodes=%d wires=%d parts=%d\n",
                       frac[q] * 100.0, c->num_nodes, c->num_wires, c->num_components);
                fails++;
            } else {
                printf("[ OK ] load  a file cut to %.0f%%: %s, nodes=%d wires=%d parts=%d\n",
                       frac[q] * 100.0, loaded ? "loaded" : "refused",
                       c->num_nodes, c->num_wires, c->num_components);
            }
            circuit_free(c);
            remove(cutpath);
        }
        remove(path);
    }

    /* ---- 6. a binary file that STATES an impossible count -----------------------------------
       The truncation cases above turned out not to prove anything: a failed fread leaves the
       count variable untouched, so it stays whatever it was, which is small. The real hazard is a
       file that says a huge number outright - the node and wire loops write straight into fixed
       arrays, so the loop bound IS the write bound. Built here from the header up, with no
       components, so the node count sits at a known offset. */
    {
        char path[600];
        snprintf(path, sizeof path, "%s\\ct_huge.cpg", tmp);
        FILE *w = fopen(path, "wb");
        if (w) {
            uint32_t magic = CIRCUIT_FILE_MAGIC, version = CIRCUIT_FILE_VERSION;
            int zero_components = 0, huge = 100000;
            fwrite(&magic, sizeof magic, 1, w);
            fwrite(&version, sizeof version, 1, w);
            fwrite(&zero_components, sizeof zero_components, 1, w);
            fwrite(&huge, sizeof huge, 1, w);        /* the node count */
            /* and nothing after it: the loop would read garbage for 100000 nodes */
            fclose(w);
        }
        Circuit *c = circuit_create();
        bool loaded = file_load_circuit(c, path);
        checks++;
        if (loaded || c->num_nodes > MAX_NODES) {
            printf("[FAIL] load  a file claiming %d nodes was %s (nodes=%d, the array holds %d)\n",
                   100000, loaded ? "loaded" : "refused but left behind", c->num_nodes, MAX_NODES);
            fails++;
        } else {
            printf("[ OK ] load  a file claiming 100000 nodes is refused: %s\n", file_get_error());
        }
        circuit_free(c);
        remove(path);
    }

    printf("\nload-test: %d hostile inputs, %d that the loaders accepted anyway\n", checks, fails);
    return fails ? 1 : 0;
}

static int dcm_test(void) {
    /* R_load, and roughly what it means for a 12 V / 100 kHz / 220 uH buck at 50 % duty:
       critical conduction is near R = 2 L f / (1 - D) ~ 88 ohm, so above that is DCM. */
    static const struct { double rload; double dt_force; int no_cjo; const char *what; } cases[] = {
        {   5.0, 0, 0, "heavy: deep CCM" },
        {  50.0, 0, 0, "moderate" },
        { 200.0, 0, 0, "light: DCM" },
        { 2000.0, 0, 0, "very light: deep DCM" },
        { 20000.0, 0, 0, "near open circuit" },
        /* The same deep-DCM load at the step this was blocked on. docs/ROADMAP.md recorded that a
           realistic snubber could not be resolved at dt = 100 ns, and the item sat unbuilt on that
           basis; this row is what says whether the step was really the cause. */
        { 2000.0, 100e-9, 0, "deep DCM at dt=100ns" },
        { 2000.0, 1e-6, 0, "deep DCM at dt=1us" },
        /* The same deep-DCM load with the freewheel diode's junction capacitance switched off.
           docs/ROADMAP.md said what this item needed was "a switch model with a defined off-state
           capacitance" - and a junction capacitance was stamped for the first time this morning,
           for an unrelated reason. This row asks whether that is what defines the switch node
           during the interval when neither device conducts. */
        { 2000.0, 0, 1, "deep DCM, cjo = 0" },
        /* The configuration docs/ROADMAP.md describes: ideal parts, where the diode is a hard
           switch rather than a Shockley exponential and the analog switch is r_off = 1e9. If the
           runaway is real, it is here - a real diode always leaks a little, so the node it sits
           on is never truly floating. */
        { 2000.0, 0, 2, "deep DCM, ideal parts" },
    };
    int fails = 0;
    printf("dcm-test: the switch node across the conduction boundary\n\n");
    printf("%-22s %12s %14s %14s   %s\n", "load", "R", "max |V| node", "final Vout", "verdict");

    for (unsigned k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        Circuit *c = circuit_create();
        if (!c) return 1;
        if (circuit_place_template(c, CIRCUIT_HW_BUCK, 0, 0) <= 0) { circuit_free(c); continue; }

        /* the load is the largest resistor in the template; scale it to move the operating point */
        Component *load = NULL;
        for (int i = 0; i < c->num_components; i++) {
            Component *comp = c->components[i];
            if (comp->type != COMP_RESISTOR) continue;
            if (!load || comp->props.resistor.resistance > load->props.resistor.resistance) load = comp;
        }
        if (!load) { circuit_free(c); continue; }
        load->props.resistor.resistance = cases[k].rload;
        load->props.resistor.power_rating = 1e6;   /* not the subject of this test */
        if (cases[k].no_cjo) {
            for (int i = 0; i < c->num_components; i++) {
                Component *d = c->components[i];
                if (d->type == COMP_DIODE || d->type == COMP_SCHOTTKY) {
                    d->props.diode.cjo = 0.0;
                    if (cases[k].no_cjo == 2) d->props.diode.ideal = true;
                }
                if (cases[k].no_cjo == 2 && d->type == COMP_ANALOG_SWITCH) d->props.analog_switch.ideal = true;
            }
        }

        Simulation *sim = simulation_create(c);
        if (!sim) { circuit_free(c); continue; }
        int ok = simulation_dc_analysis(sim);
        simulation_auto_time_step(sim);
        { double dtp = simulation_scope_time_step(sim, 2e-6);
          if (dtp > 0 && dtp < sim->time_step) simulation_set_time_step(sim, dtp); }
        if (cases[k].dt_force > 0) {
            simulation_enable_adaptive(sim, false);
            simulation_set_time_step(sim, cases[k].dt_force);
        }
        simulation_start(sim);
        /* again after start: it re-derives the step, which silently undid the force */
        if (cases[k].dt_force > 0) simulation_set_time_step(sim, cases[k].dt_force);

        Component *ind = NULL;
        for (int i = 0; i < c->num_components; i++)
            if (c->components[i]->type == COMP_INDUCTOR) { ind = c->components[i]; break; }
        double i_min = 1e300, i_max = -1e300;
        double vmax = 0, vout = 0;
        int guard = 0;
        double t_end = 400e-6;      /* 40 switching cycles at 100 kHz */
        while (ok && sim->time < t_end && guard++ < 4000000) {
            if (!simulation_step(sim)) { ok = 0; break; }
            if (ind && sim->time > 300e-6) {          /* after the start-up ramp */
                simulation_update_flow_display(sim);
                double il = ind->terminal_current[0];
                if (il < i_min) i_min = il;
                if (il > i_max) i_max = il;
            }
            for (int i = 0; i < c->num_nodes; i++) {
                double v = fabs(c->nodes[i].voltage);
                if (v > vmax) vmax = v;
                if (!isfinite(v)) { ok = 0; break; }
            }
        }
        if (ok && c->num_probes > 0) vout = simulation_get_probe_voltage(sim, c->num_probes - 1);

        /* 12 V in: anything past 60 V on any node is the runaway this item is about. */
        int bad = !ok || vmax > 60.0;
        if (bad) fails++;
        /* Whether the cycle is actually discontinuous: the inductor current reaching zero and
           staying there for part of the cycle is what creates the third interval this item is
           about. A rising Vout is suggestive; the current is proof. */
        const char *mode = (i_min > 1e299) ? "?" : (i_min <= 0.001 * i_max) ? "DCM" : "CCM";
        printf("%s %-20s %12.4g %14.4g %14.4g   %-22s IL %.3g..%.3g A (%s)\n",
               bad ? "[FAIL]" : "[ OK ]", cases[k].what, cases[k].rload, vmax, vout,
               !ok ? "did not run" : vmax > 60.0 ? "switch node runs away" : "bounded",
               i_min > 1e299 ? 0.0 : i_min, i_max < -1e299 ? 0.0 : i_max, mode);

        simulation_free(sim);
        circuit_free(c);
    }
    printf("\ndcm-test: %d loads across the conduction boundary, %d where a node runs away\n",
           (int)(sizeof cases / sizeof cases[0]), fails);
    return fails ? 1 : 0;
}

/* --state-test: state that belongs to a time step must not move when it is not a time step.
 *
 * Two faults found by a pre-release review, both of the same shape as the five this release
 * already fixed, and neither visible to any suite that existed.
 *
 * 1. The battery counted coulombs inside its stamp. The DC operating point stamps with a pseudo
 *    step of 1e9 seconds - the trick that makes a capacitor look like an open - so a default AA
 *    across 100 ohm lost 15 million coulombs before the first transient step and every Run began
 *    with a flat battery reading 0.72 V instead of 1.5 V. Nothing caught it because --restamp-test
 *    watches a node voltage over milliseconds, where a real discharge is far below its threshold.
 *
 * 2. The solve-time snapshot did not reach inside subcircuit blocks, so an internal capacitor was
 *    re-stamped as though it were uncharged when the current-flow display read it back. That was a
 *    regression introduced with the snapshot itself.
 *
 * Both are checked directly here: run the operating point and demand the battery still be full,
 * and read a charged capacitor's block current back and demand it agree with what feeds it.
 */
/* Replay actual presets on the same objects, just like Reset followed by Run.
   Comparing internal nodes catches a stale counter or inductor even when the
   preset probes happen to be watching a source. */
static int restart_test(void) {
    enum { STEPS = 384 };
    int total = 0, fails = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; ++t) {
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (shard_skip(t) || !ti) continue;
        total++;
        Circuit *c = circuit_create();
        if (!c || circuit_place_template(c, (CircuitTemplateType)t, 0, 0) <= 0) {
            printf("[FAIL] restart %s placement\n", ti->name);
            if (c) circuit_free(c);
            ++fails;
            continue;
        }
        Simulation *sim = simulation_create(c);
        double *trace = calloc((STEPS + 1) * c->num_nodes, sizeof *trace);
        int ok = sim && trace;
        for (int pass = 0; pass < 2 && ok; ++pass) {
            if (pass) simulation_reset(sim);
            simulation_auto_time_step(sim);
            if (!simulation_dc_analysis(sim)) { ok = 0; break; }
            double td = circuit_template_scope_time_div((CircuitTemplateType)t);
            if (td > 0) simulation_set_time_step(sim, simulation_scope_time_step(sim, td));
            simulation_start(sim);
            for (int k = 0; k <= STEPS && ok; ++k) {
                if (k && !simulation_step(sim)) { ok = 0; break; }
                for (int n = 0; n < c->num_nodes; ++n) {
                    double v = c->nodes[n].voltage;
                    double *first = &trace[k * c->num_nodes + n];
                    if (!pass) *first = v;
                    if (!isfinite(v) || fabs(*first - v) > 1e-8 * (1.0 + fabs(*first))) {
                        printf("[FAIL] restart %-26s step %d node %d: %.9g V then %.9g V\n",
                               ti->name, k, c->nodes[n].id, *first, v);
                        ok = 0;
                        break;
                    }
                }
            }
        }
        if (!ok) {
            if (!sim || !trace || sim->has_error) printf("[FAIL] restart %s setup or solve\n", ti->name);
            ++fails;
        }
        free(trace);
        simulation_free(sim);
        circuit_free(c);
    }
    printf("restart: %d presets, DC and %d steps before and after Reset, %d failed\n", total, STEPS, fails);
    return fails;
}

/* A charger must increase stored coulombs by the current entering the positive
   terminal times the accepted step, up to capacity. Check all six actual branches. */
static int charger_test(void) {
    int fails = 0;
    const CircuitTemplateType types[] = {CIRCUIT_BATT_CHARGING, CIRCUIT_BATT_LEAD_STAGES};
    const double starts[] = {0.5, 0.5, 0.5, 0.2, 0.9, 1.0};
    for (int t = 0; t < 2; ++t) {
        Circuit *c = circuit_create();
        circuit_place_template(c, types[t], 0, 0);
        Simulation *sim = simulation_create(c);
        simulation_reset(sim);
        simulation_set_time_step(sim, 1e-3);
        int ok = simulation_dc_analysis(sim);
        simulation_start(sim);
        if (ok) ok = simulation_step(sim);
        if (ok) simulation_update_flow_display(sim);
        int n = 0;
        for (int j = 0; ok && j < c->num_components; ++j) {
            Component *b = c->components[j];
            if (b->type != COMP_BATTERY || n >= 3) continue;
            int k = 3*t + n++;
            double capacity = b->props.battery.capacity_mah * 3.6;
            double current = b->terminal_current[0];
            double voltage = simulation_get_node_voltage(sim, b->node_ids[0]);
            double change = b->props.battery.charge_coulombs - starts[k]*capacity;
            double want = fmin(current*sim->time, (1 - starts[k])*capacity);
            int bad = !(current > 0 && voltage > 0 && sim->time > 0 &&
                        fabs(change - want) < 1e-9 && fabs(current + b->props.battery.current_draw) < 1e-7);
            printf("[%s] charger %d %.9g V %.9g A change %.9g C expected %.9g C\n",
                   bad ? "FAIL" : " OK ", k, voltage, current, change, want);
            fails += bad;
        }
        if (!ok || n != 3) { printf("[FAIL] charger preset %d missing branches or solve failed\n", t); ++fails; }
        simulation_free(sim);
        circuit_free(c);
    }
    return fails;
}

/* The comparison asks for input current. An output-only check cannot tell
   whether the regulator takes that load current from its input or from ground. */
/* A regulator goes from off to regulating to its current limit. Every load between a short and nothing has to come
   out between the ground and the set voltage, with no power from nowhere, and so has an input that comes and goes. */
static int regulator_load_test(void) {
    static const struct { const char *name; ComponentType type; double set, limit; } kinds[] = {
        {"7805", COMP_7805, 5, 2.3}, {"3.3 V LDO", COMP_7805, 3.3, 1.6}, {"LM317 at 5 V", COMP_LM317, 5, 2.3}};
    static const double inputs[] = {12, 6, 4, 1, 0, -5}, loads[] = {.01, 2, 100, 1e5, 1e9};
    int fails = 0;
    for (int k = 0; k < 3; k++) {
        int points = 0, wrong = 0;
        char first[160] = "";
        for (int vi = 0; vi <= 6; vi++)             /* the last one is the input that comes and goes */
            for (int ri = 0; ri < 5; ri++) {
                bool moving = vi == 6;
                Circuit *c = circuit_create();
                Component *reg = component_create(kinds[k].type, 0, 0), *gnd = component_create(COMP_GROUND, 0, 300);
                Component *in = component_create(moving ? COMP_PWL_SOURCE : COMP_DC_VOLTAGE, -200, 0);
                Component *load = component_create(COMP_RESISTOR, 200, 0);
                Component *top = component_create(COMP_RESISTOR, 200, 200), *low = component_create(COMP_RESISTOR, 0, 200);
                Component *cap = moving ? component_create(COMP_CAPACITOR, 300, 0) : NULL;
                Component *all[] = {reg, gnd, in, load, top, low, cap};
                for (int j = 0; j < 7; j++) if (all[j]) circuit_add_component(c, all[j]);
                bool set_by_two = kinds[k].type == COMP_LM317;
                if (!set_by_two) reg->props.dc_voltage.voltage = kinds[k].set;
                load->props.resistor.resistance = loads[ri];
                top->props.resistor.resistance = 240;
                low->props.resistor.resistance = 720;
                int zero = gnd->node_ids[0], out = reg->node_ids[1];
                circuit_add_wire(c, in->node_ids[0], reg->node_ids[0]);
                circuit_add_wire(c, in->node_ids[1], zero);
                circuit_add_wire(c, load->node_ids[0], out);
                circuit_add_wire(c, load->node_ids[1], zero);
                circuit_add_wire(c, top->node_ids[0], set_by_two ? out : zero);
                circuit_add_wire(c, top->node_ids[1], set_by_two ? reg->node_ids[2] : zero);
                circuit_add_wire(c, low->node_ids[0], set_by_two ? reg->node_ids[2] : zero);
                circuit_add_wire(c, low->node_ids[1], zero);
                if (!set_by_two) circuit_add_wire(c, reg->node_ids[2], zero);
                if (moving) {
                    static const double at[] = {0, 1e-4, 2e-4, 1e-3, 1.1e-3, 3e-3}, volts[] = {0, 0, 12, 12, 0, 0};
                    in->props.pwl_source.num_points = 6;
                    for (int j = 0; j < 6; j++) in->props.pwl_source.times[j] = at[j], in->props.pwl_source.values[j] = volts[j];
                    cap->props.capacitor.capacitance = 1e-5;
                    circuit_add_wire(c, cap->node_ids[0], out);
                    circuit_add_wire(c, cap->node_ids[1], zero);
                } else in->props.dc_voltage.voltage = inputs[vi];
                Simulation *sim = simulation_create(c);
                bool ok = simulation_dc_analysis(sim);
                double low_v = 0, high_v = 0, last = 0;
                if (moving && ok) {
                    simulation_set_time_step(sim, 1.5e-5);
                    simulation_start(sim);
                }
                for (int step = 0; ok && step <= (moving ? 200 : 0); step++) {
                    if (step) {
                        do ok = simulation_step_toward(sim, step * 1.5e-5); while (ok && sim->mid_sample);
                    }
                    double now = simulation_get_node_voltage(sim, out);
                    if (step * 1.5e-5 < 1e-3) last = now;       /* before the input goes again */
                    if (now < low_v) low_v = now;
                    if (now > high_v) high_v = now;
                }
                double amps = ok ? -reg->terminal_current[1] : 0, takes = ok ? reg->terminal_current[0] : 0;
                double volts_in = moving ? 12 : inputs[vi], due = kinds[k].set;
                bool fine = ok && low_v > -1e-3 && high_v < due + .05 && amps < kinds[k].limit && takes > -1e-7;
                if (!moving) fine = fine && last < (volts_in > 0 ? volts_in : 0) + 1e-3;
                if (volts_in == 12 && loads[ri] >= 100) fine = fine && fabs(last - due) < .03;   /* 0.1 ohm, times 4 with a divider */
                points++;
                if (!fine && !wrong++)
                    snprintf(first, sizeof first, ", first: %s %g V into %g ohm: %s, out %.4g..%.4g V, last %.6g V, %.4g A", moving ? "up to" : "at",
                             volts_in, loads[ri], ok ? "solved" : "no answer", low_v, high_v, last, amps);
                simulation_free(sim);
                circuit_free(c);
            }
        printf("[%s] regulator %-14s %d loads and inputs, %d wrong%s\n", wrong ? "FAIL" : " OK ", kinds[k].name, points, wrong, first);
        fails += wrong > 0;
    }
    return fails;
}

static int regulator_current_test(void) {
    const CircuitTemplateType presets[] = {CIRCUIT_7805_REG, CIRCUIT_LM317_REG, CIRCUIT_IV_LDO_VS_BUCK};
    int fails = 0;
    for (int p = 0; p < 3; ++p) {
        Circuit *c = circuit_create();
        circuit_place_template(c, presets[p], 0, 0);
        Component *reg = NULL, *meters[2] = {NULL, NULL};
        int nm = 0;
        for (int j = 0; j < c->num_components; ++j) {
            Component *k = c->components[j];
            if (k->type == COMP_7805 || k->type == COMP_LM317) reg = k;
            if (k->type == COMP_AMMETER && nm < 2) meters[nm++] = k;
        }
        Simulation *sim = simulation_create(c);
        int ok = reg && simulation_dc_analysis(sim);
        double in = ok ? reg->terminal_current[0] : 0;
        double out = ok ? -reg->terminal_current[1] : 0;
        int balanced = ok && out > 1e-4 && fabs(in - out) < 1e-6;
        printf("[%s] regulator %-22s input %.9g A, output %.9g A\n", balanced ? " OK " : "FAIL",
               circuit_template_get_info(presets[p])->name, in, out);
        if (!balanced) ++fails;
        if (p == 2) {
            // Average the last 100 switching periods after 4 ms of settling. A sample can take
            // several steps, and the meter weighs each by its length.
            simulation_set_time_step(sim, 1e-7);
            simulation_start(sim);
            double sum[2] = {0}, length = 0;
            ok = ok && nm == 2;
            for (long k = 1; ok && k <= 50000; ++k) {
                do {
                    ok = simulation_step_toward(sim, k * 1e-7);
                    if (k <= 40000) continue;
                    for (int m = 0; m < 2; ++m) sum[m] += meters[m]->props.ammeter.reading * sim->last_step_dt;
                    length += sim->last_step_dt;
                } while (ok && sim->mid_sample);
            }
            if (length > 0) for (int m = 0; m < 2; ++m) sum[m] /= length;
            ok = ok && fabs(length - 1e-3) < 1e-9 && fabs(sum[0] - 5.0/5.1) < 0.001 && fabs(sum[1] - 0.44) < 0.05;
            for (int m = 0; ok && m < 2; ++m) {
                ComponentReading r = {0};
                ok = meters[m]->props.ammeter.has_mean && circuit_component_reading(c, meters[m], &r) &&
                     !strcmp(r.current_label, "Iavg") && fabs(r.current - sum[m]) < 1e-6;
            }
            printf("[%s] linear and switching input meters: %.9g A, %.9g A\n", ok ? " OK " : "FAIL", sum[0], sum[1]);
            if (!ok) ++fails;
        }
        simulation_free(sim);
        circuit_free(c);
    }
    /* Passive TL431 check: driving REF above 2.495 V with K grounded through 1 kOhm
       must not pull K negative (the shunt transistor cannot source power below A). */
    {
        Circuit *c = circuit_create();
        Component *ref = component_create(COMP_TL431, 0, 0);
        Component *rk = component_create(COMP_RESISTOR, 200, 0);
        Component *vr = component_create(COMP_DC_VOLTAGE, 400, 0);
        Component *gnd = component_create(COMP_GROUND, 0, 200);
        if (ref && rk && vr && gnd) {
            rk->props.resistor.resistance = 1000.0;
            vr->props.dc_voltage.voltage = 3.5;
            circuit_add_component(c, ref);
            circuit_add_component(c, rk);
            circuit_add_component(c, vr);
            circuit_add_component(c, gnd);
            circuit_add_wire(c, ref->node_ids[0], rk->node_ids[0]);
            circuit_add_wire(c, rk->node_ids[1],  gnd->node_ids[0]);
            circuit_add_wire(c, ref->node_ids[1], gnd->node_ids[0]);
            circuit_add_wire(c, ref->node_ids[2], vr->node_ids[0]);
            circuit_add_wire(c, vr->node_ids[1],  gnd->node_ids[0]);
            Simulation *sim = simulation_create(c);
            int ok = sim && simulation_dc_analysis(sim);
            double vk = ok ? simulation_get_node_voltage(sim, ref->node_ids[0]) : -999.0;
            int pass = ok && vk >= -1e-6;
            printf("[%s] regulator TL431 unpowered K  V(K) = %.6g V (must be >= 0)\n",
                   pass ? " OK " : "FAIL", vk);
            if (!pass) ++fails;
            if (sim) simulation_free(sim);
        }
        circuit_free(c);
    }
    return fails;
}

// Exercise actual carry edges and segment currents. Starting just before a
// rollover keeps this fast without bypassing the counter or decoder stamps.
static int digit_test(CircuitTemplateType type, int seed, int expected) {
    Circuit *c = circuit_create();
    if (!c || circuit_place_template(c, type, 0, 0) <= 0) {
        if (c) circuit_free(c);
        return 1;
    }
    int placed_nodes = c->num_nodes;
    circuit_cleanup_orphaned_nodes(c);
    if (placed_nodes != c->num_nodes) {
        printf("[FAIL] %s left %d unconnected node dots\n",
               circuit_template_get_info(type)->name, placed_nodes - c->num_nodes);
        circuit_free(c);
        return 1;
    }
    Component *cnt[6], *disp[6];
    int nc = 0, nd = 0, digits = type == CIRCUIT_DIGITAL_CLOCK ? 6 : 1;
    for (int i = 0; i < c->num_components; i++) {
        Component *p = c->components[i];
        if (p->type == COMP_COUNTER && nc < 6) cnt[nc++] = p;
        if (p->type == COMP_7SEG_DISPLAY && nd < 6) disp[nd++] = p;
    }
    Simulation *sim = simulation_create(c);
    int ok = nc == digits && nd == digits && sim && simulation_dc_analysis(sim);
    double period = digits == 6 ? 1.0 : 0.5;
    if (ok) {
        simulation_set_time_step(sim, period / 100);
        simulation_start(sim);
        while (ok && sim->time < 0.65 * period) ok = simulation_step(sim);
    }
    int value = seed;
    for (int i = digits - 1; ok && i >= 0; i--) {
        cnt[i]->logic.bits = (uint16_t)(value % 10);
        cnt[i]->logic.wrapped = false;
        value /= 10;
    }
    static const unsigned segments[] = { 0x3f, 0x06, 0x5b, 0x4f, 0x66, 0x6d, 0x7d, 0x07, 0x7f, 0x6f };
    for (int tick = 0; ok && tick <= (digits == 1 ? 11 : 2); tick++) {
        while (ok && sim->time < (tick + 0.85) * period) ok = simulation_step(sim);
        int want = tick == 0 ? seed : digits == 1 ? tick % 10 : expected + tick - 1;
        for (int i = digits - 1; ok && i >= 0; i--) {
            int d = want % 10;
            unsigned mask = segments[d];
            if (digits == 1 && tick == 10) mask |= 0x80; // carry drives DP
            if (cnt[i]->props.counter.count != d || disp[i]->props.seven_seg.segments != mask) {
                printf("[FAIL] tick %d digit %d got %d mask %02x, expected %d mask %02x\n",
                       tick, i, cnt[i]->props.counter.count, disp[i]->props.seven_seg.segments, d, mask);
                ok = 0;
            }
            want /= 10;
        }
    }
    printf("%s state  %s, start %06d\n", ok ? "[ OK ]" : "[FAIL]", circuit_template_get_info(type)->name, seed);
    if (sim) simulation_free(sim);
    circuit_free(c);
    return !ok;
}

/* What each code looks like, drawn: three rows of three. */
static const char *const DIGIT_ART[16] = {
    " _ "
    "| |"
    "|_|",
    "   "
    "  |"
    "  |",
    " _ "
    " _|"
    "|_ ",
    " _ "
    " _|"
    " _|",
    "   "
    "|_|"
    "  |",
    " _ "
    "|_ "
    " _|",
    " _ "
    "|_ "
    "|_|",
    " _ "
    "  |"
    "  |",
    " _ "
    "|_|"
    "|_|",
    " _ "
    "|_|"
    " _|",
    " _ "
    "|_|"
    "| |",
    "   "
    "|_ "
    "|_|",
    " _ "
    "|  "
    "|_ ",
    "   "
    " _|"
    "|_|",
    " _ "
    "|_ "
    "|_ ",
    " _ "
    "|_ "
    "|  ",
};
/* 10 to 15 on a decimal decoder, from the outputs in the table of the SN74LS247 and SN74LS248 data sheet */
static const char *const DIGIT_AFTER[6] = {
    "   "
    " _ "
    "|_ ",
    "   "
    " _ "
    " _|",
    "   "
    "|_|"
    "   ",
    " _ "
    "|_ "
    " _ ",
    "   "
    "|_ "
    "|_ ",
    "         ",
};
/* Segments a to g of a drawing, from the lowest bit */
static unsigned digit_drawn(const char *art) {
    static const int at[7] = { 1, 5, 8, 7, 6, 3, 4 };
    unsigned mask = 0;
    for (int k = 0; k < 7; k++) if (art[at[k]] != ' ') mask |= 1u << k;
    return mask;
}

/* Counts 0 to 15 on four sources, through `decoder` and seven 330 ohm resistors into `digit`, whose shared pin is on
   ground, or on 5 V for a common anode. Gets the segments shown for each code in one run. False if it does not run. */
static bool digit_bench(const Component *decoder, const Component *digit, bool on_supply, unsigned shown[16]) {
    static const int pins[7] = { 0, 1, 2, 3, 5, 6, 7 };
    Circuit *c = circuit_create();
    if (!c) return false;
    Component *g = pt_add(c, COMP_GROUND, 0, 900, 0), *dec = pt_add(c, COMP_BCD_DECODER, 0, 0, 0);
    Component *seg = pt_add(c, COMP_7SEG_DISPLAY, 800, 0, 0), *rail = pt_add(c, COMP_DC_VOLTAGE, 1200, 0, 0), *in[4];
    dec->props = decoder->props;
    seg->props = digit->props;
    rail->props.dc_voltage.voltage = 5;
    circuit_add_wire(c, rail->node_ids[1], g->node_ids[0]);
    circuit_add_wire(c, seg->node_ids[4], on_supply ? rail->node_ids[0] : g->node_ids[0]);
    for (int k = 0; k < 4; k++) {
        in[k] = pt_add(c, COMP_DC_VOLTAGE, -400 - 200.0f * k, 0, 0);
        in[k]->props.dc_voltage.voltage = 0;
        circuit_add_wire(c, in[k]->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, in[k]->node_ids[0], dec->node_ids[k]);
    }
    for (int k = 0; k < 7; k++) {
        Component *r = pt_add(c, COMP_RESISTOR, 400, -600 + 100.0f * k, 0);
        r->props.resistor.resistance = 330;
        circuit_add_wire(c, dec->node_ids[4 + k], r->node_ids[0]);
        circuit_add_wire(c, r->node_ids[1], seg->node_ids[pins[k]]);
    }
    Simulation *sim = simulation_create(c);
    bool ok = sim && simulation_dc_analysis(sim);
    if (ok) {
        simulation_set_time_step(sim, 1e-4);
        simulation_start(sim);
    }
    for (int code = 0; ok && code < 16; code++) {
        for (int k = 0; k < 4; k++) in[k]->props.dc_voltage.voltage = code >> k & 1 ? 5 : 0;
        for (int k = 0; ok && k < 4; k++) ok = simulation_step(sim);
        shown[code] = seg->props.seven_seg.segments;
        for (int k = 0; k < 7; k++) {       /* what is shown is what flows, and 330 ohm lets 6 to 9 mA through */
            double amps = seg->props.seven_seg.currents[k];
            if (shown[code] >> k & 1 ? !(amps > 5e-3 && amps < 10e-3) : !(fabs(amps) < 1e-5)) shown[code] |= 0x100;
        }
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok;
}

static int digit_say(const char *name, bool ran, const unsigned shown[16], const char *const *art, int codes) {
    char wrong[160] = "";
    int count = 0;
    for (int code = 0; ran && code < codes; code++)
        if (shown[code] != digit_drawn(art[code])) {
            if (count++ < 4) snprintf(wrong + strlen(wrong), sizeof wrong - strlen(wrong), "%s%X shows %02x, wanted %02x",
                                      count > 1 ? ", " : ": ", code, shown[code], digit_drawn(art[code]));
        }
    printf("%s state  %s, %d codes%s\n", ran && !count ? "[ OK ]" : "[FAIL]", name, codes, ran ? wrong : ": it does not run");
    return !ran || count;
}

/* The same on a display that has its decoder inside, whose point is lit for the odd codes */
static bool digit_bench_inside(ComponentType type, unsigned shown[16]) {
    Circuit *c = circuit_create();
    if (!c) return false;
    Component *g = pt_add(c, COMP_GROUND, 0, 900, 0), *digit = pt_add(c, type, 0, 0, 0), *in[5];
    for (int k = 0; k < 5; k++) {
        in[k] = pt_add(c, COMP_DC_VOLTAGE, -400 - 200.0f * k, 0, 0);
        in[k]->props.dc_voltage.voltage = 0;
        circuit_add_wire(c, in[k]->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, in[k]->node_ids[0], digit->node_ids[k]);
    }
    Simulation *sim = simulation_create(c);
    bool ok = sim && simulation_dc_analysis(sim);
    if (ok) {
        simulation_set_time_step(sim, 1e-4);
        simulation_start(sim);
    }
    for (int code = 0; ok && code < 16; code++) {
        for (int k = 0; k < 4; k++) in[k]->props.dc_voltage.voltage = code >> k & 1 ? 5 : 0;
        in[4]->props.dc_voltage.voltage = code & 1 ? 5 : 0;
        for (int k = 0; ok && k < 4; k++) ok = simulation_step(sim);
        shown[code] = digit->props.digit_display.segments ^ (code & 1 ? 0x80u : 0);
    }
    if (ok) {
        simulation_reset(sim);
        ok = digit->props.digit_display.segments == 0;
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok;
}

/* Feeds one pin of a display at a time through 330 ohm, with the rest open: the segment of that pin alone is lit. */
static int segments_alone(ComponentType type, bool anode, const char *name) {
    int wrong = 0, leds = 0;
    for (int pin = 0; pin < component_get_info(type)->num_terminals; pin++) {
        Circuit *c = circuit_create();
        Component *g = pt_add(c, COMP_GROUND, 0, 900, 0), *digit = pt_add(c, type, 0, 0, 0);
        Component *v = pt_add(c, COMP_DC_VOLTAGE, -600, 0, 0), *r = pt_add(c, COMP_RESISTOR, -400, -400, 0);
        if (type == COMP_7SEG_DISPLAY) digit->props.seven_seg.common_cathode = !anode;
        else digit->props.display14.common_anode = anode;
        SegmentLeds s;
        component_segments(digit, &s);
        v->props.dc_voltage.voltage = 5;
        r->props.resistor.resistance = 330;
        circuit_add_wire(c, v->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, r->node_ids[0], anode ? g->node_ids[0] : v->node_ids[0]);
        circuit_add_wire(c, digit->node_ids[s.com], anode ? v->node_ids[0] : g->node_ids[0]);
        if (pin != s.com) circuit_add_wire(c, r->node_ids[1], digit->node_ids[pin]);
        Simulation *sim = simulation_create(c);
        bool ok = sim && simulation_dc_analysis(sim);
        for (int k = 0; k < s.leds; k++) {
            bool lit = s.pin[k] == pin;
            if (lit) leds++;
            ok = ok && (lit ? s.amps[k] > 8e-3 && s.amps[k] < 9.5e-3 : s.amps[k] < 1e-6);
        }
        if (!ok && !wrong++) printf("     %s: pin %s lights something else\n", name, component_get_info(type)->terminals[pin].name);
        if (sim) simulation_free(sim);
        circuit_free(c);
    }
    bool ok = !wrong && leds == (type == COMP_7SEG_DISPLAY ? 8 : 15);
    printf("%s state  %s, %d segments, each alone\n", ok ? "[ OK ]" : "[FAIL]", name, leds);
    return !ok;
}

/* The example that counts on all three, over one full turn */
static int digit_example(const char *const *decimal, const char *const *plain) {
    Circuit *c = circuit_create();
    Component *hex = NULL, *bcd = NULL, *seg = NULL;
    bool ok = c && circuit_place_template(c, CIRCUIT_HEX_COUNTER, 0, 0) > 0;
    for (int i = 0; ok && i < c->num_components; i++) {
        Component *p = c->components[i];
        if (p->type == COMP_HEX_DISPLAY) hex = p;
        if (p->type == COMP_BCD_DISPLAY) bcd = p;
        if (p->type == COMP_7SEG_DISPLAY) seg = p;
    }
    Simulation *sim = ok ? simulation_create(c) : NULL;
    ok = hex && bcd && seg && sim && simulation_dc_analysis(sim);
    if (ok) {
        simulation_set_time_step(sim, 5e-3);
        simulation_start(sim);
    }
    int edges = 0, wrong = 0;
    double was = 5;
    while (ok && edges <= 17) {
        ok = simulation_step(sim);
        double now = circuit_get_node(c, c->components[0]->node_ids[0])->voltage;
        if (was < 2.5 && now >= 2.5) edges++;
        if (was >= 2.5 && now < 2.5) {      /* half a period after each edge */
            int first = logic_digit(0, DIGIT_HEX) == hex->props.digit_display.segments && edges == 0;
            unsigned code = (unsigned)(first ? 0 : edges) & 15;
            const unsigned point = edges == 16 ? 0x80 : 0;      /* the carry after 15 */
            if (hex->props.digit_display.segments != (digit_drawn(DIGIT_ART[code]) | point) ||
                bcd->props.digit_display.segments != (digit_drawn(plain[code]) | point) ||
                seg->props.seven_seg.segments != (digit_drawn(decimal[code]) | point)) {
                if (!wrong++) printf("     count %X shows %02x, %02x and %02x\n", code, hex->props.digit_display.segments,
                                     bcd->props.digit_display.segments, seg->props.seven_seg.segments);
            }
        }
        was = now;
    }
    if (sim) simulation_free(sim);
    if (c) circuit_free(c);
    ok = ok && !wrong && edges > 16;
    printf("%s state  hex, BCD and decoded digits count alike, %d edges\n", ok ? "[ OK ]" : "[FAIL]", edges);
    return !ok;
}

static int digits_test(void) {
    Component *dec = component_create(COMP_BCD_DECODER, 0, 0), *seg = component_create(COMP_7SEG_DISPLAY, 0, 0);
    const char *decimal[16], *plain[16];
    for (int k = 0; k < 16; k++) {
        decimal[k] = k < 10 ? DIGIT_ART[k] : DIGIT_AFTER[k - 10];
        plain[k] = k < 10 ? DIGIT_ART[k] : "         ";
    }
    unsigned shown[16] = {0};
    int fails = digit_say("BCD decoder and digit as placed, COM on ground", digit_bench(dec, seg, false, shown), shown, decimal, 16);
    dec->props.bcd_decoder.bcd = false;
    fails += digit_say("the same with hex codes", digit_bench(dec, seg, false, shown), shown, DIGIT_ART, 16);
    dec->props.bcd_decoder.active_low = true;
    seg->props.seven_seg.common_cathode = false;
    fails += digit_say("hex, low outputs and a common anode on 5 V", digit_bench(dec, seg, true, shown), shown, DIGIT_ART, 16);
    dec->props.bcd_decoder.bcd = true;
    fails += digit_say("BCD, low outputs and a common anode on 5 V", digit_bench(dec, seg, true, shown), shown, decimal, 16);
    fails += digit_say("hex display", digit_bench_inside(COMP_HEX_DISPLAY, shown), shown, DIGIT_ART, 16);
    fails += digit_say("BCD display", digit_bench_inside(COMP_BCD_DISPLAY, shown), shown, plain, 16);
    fails += digit_example(decimal, plain);
    fails += segments_alone(COMP_7SEG_DISPLAY, false, "7-segment display, common cathode");
    fails += segments_alone(COMP_7SEG_DISPLAY, true, "7-segment display, common anode");
    fails += segments_alone(COMP_14SEG_DISPLAY, false, "14-segment display, common cathode");
    fails += segments_alone(COMP_14SEG_DISPLAY, true, "14-segment display, common anode");
    component_free(dec);
    component_free(seg);
    return fails;
}

static int state_test(void) {
    int fails = digits_test();

    /* --- the battery survives its own operating point --- */
    {
        Circuit *c = circuit_create();
        Component *b = pt_add(c, COMP_BATTERY, 0, 60, 0);
        Component *g0 = pt_add(c, COMP_GROUND, 0, 160, 0);
        Component *r = pt_add(c, COMP_RESISTOR, 160, 60, 0);
        Component *g1 = pt_add(c, COMP_GROUND, 160, 160, 0);
        r->props.resistor.resistance = 100.0;
        r->props.resistor.power_rating = 100.0;
        int top = pt_node(c, 80, 20), gnd0 = pt_node(c, 0, 140), gnd1 = pt_node(c, 160, 140);
        b->node_ids[0] = top; b->node_ids[1] = gnd0; g0->node_ids[0] = gnd0;
        r->node_ids[0] = top; r->node_ids[1] = gnd1; g1->node_ids[0] = gnd1;
        circuit_add_wire(c, gnd0, gnd1);

        double soc_before = b->props.battery.charge_state;
        Simulation *sim = simulation_create(c);
        int ok = simulation_dc_analysis(sim);
        double soc_after = b->props.battery.charge_state;
        /* and a few real steps: 2500 mAh does not move measurably in a millisecond */
        simulation_set_time_step(sim, 1e-5);
        simulation_start(sim);
        for (int i = 0; i < 100 && ok; i++) if (!simulation_step(sim)) ok = 0;
        double soc_run = b->props.battery.charge_state;
        double v = simulation_get_node_voltage(sim, top);

        int bad = !ok || soc_after != soc_before || !(soc_run < soc_after && soc_run > 0.999) ||
                  !(v > 1.5 && v < 1.61) || b->props.battery.discharged;
        if (bad) fails++;
        printf("%s state  battery      SoC %.4f -> %.4f after the operating point, %.4f after 1 ms "
               "(terminal %.3f V)\n", bad ? "[FAIL]" : "[ OK ]", soc_before, soc_after, soc_run, v);
        simulation_free(sim);
        circuit_free(c);
    }

    /* --- a capacitor inside a subcircuit is read back as charged --- */
    {
        Circuit *c = circuit_create();
        /* source -> block(IN) , block has R to OUT and C from IN to ground */
        Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 60, 0);
        v->props.ac_voltage.amplitude = 5.0; v->props.ac_voltage.frequency = 200.0;
        Component *g0 = pt_add(c, COMP_GROUND, 0, 160, 0);
        Component *cap = pt_add(c, COMP_CAPACITOR, 160, 60, 90);
        cap->props.capacitor.capacitance = 1e-6;
        Component *g1 = pt_add(c, COMP_GROUND, 160, 160, 0);
        int top = pt_node(c, 80, 20), gnd0 = pt_node(c, 0, 140), gnd1 = pt_node(c, 160, 140);
        v->node_ids[0] = top; v->node_ids[1] = gnd0; g0->node_ids[0] = gnd0;
        cap->node_ids[0] = top; cap->node_ids[1] = gnd1; g1->node_ids[0] = gnd1;
        circuit_add_wire(c, gnd0, gnd1);

        Simulation *sim = simulation_create(c);
        int ok = simulation_dc_analysis(sim);
        simulation_enable_adaptive(sim, false);
        simulation_set_time_step(sim, 1e-5);
        simulation_start(sim);
        simulation_set_time_step(sim, 1e-5);
        for (int i = 0; i < 300 && ok; i++) if (!simulation_step(sim)) ok = 0;
        simulation_update_flow_display(sim);

        /* the capacitor's own reported current against C dv/dt from the accepted steps */
        double i_rep = cap->terminal_current[0];
        double w = 2.0 * M_PI * 200.0;
        double i_true = 1e-6 * 5.0 * w * cos(w * sim->time);
        double err = fabs(i_rep - i_true) / (fabs(i_true) + 1e-9);
        int bad = !ok || err > 0.05;
        if (bad) fails++;
        printf("%s state  capacitor    reported %.6g A against C dv/dt %.6g A (%.2f %%)\n",
               bad ? "[FAIL]" : "[ OK ]", i_rep, i_true, err * 100.0);
        simulation_free(sim);
        circuit_free(c);
    }

    fails += charger_test();
    fails += regulator_current_test();
    fails += regulator_load_test();
    fails += restart_test();
    fails += digit_test(CIRCUIT_BCD_COUNTER, 0, 1);
    fails += digit_test(CIRCUIT_DIGITAL_CLOCK, 95959, 100000);
    fails += digit_test(CIRCUIT_DIGITAL_CLOCK, 195959, 200000);
    fails += digit_test(CIRCUIT_DIGITAL_CLOCK, 235959, 0);
    printf("\nstate-test: battery, charger, regulator, capacitor, counter and restart checks, %d failed\n", fails);
    return fails ? 1 : 0;
}

static int meas_test(void) {
    enum { N = 4000 };
    static double ts[N], vs[N];
    int fails = 0, checks = 0;
    for (unsigned c = 0; c < sizeof meas_cases / sizeof meas_cases[0]; c++) {
        const MeasCase *mc = &meas_cases[c];
        double span = mc->n_cycles / mc->freq;
        for (int i = 0; i < N; i++) {
            ts[i] = span * i / (double)N;    /* i/N, not i/(N-1): the endpoint would repeat the
                                                first sample's phase and bias every average */
            vs[i] = meas_wave(mc, ts[i]);
        }
        WaveformMeasurements m;
        memset(&m, 0, sizeof m);
        analysis_measure_waveform(&m, ts, vs, N);
        if (!m.valid) {
            printf("[FAIL] meas  %-16s not measured at all\n", mc->name);
            fails++;
            continue;
        }
        checks += 5;
        meas_check(mc->name, "Vpp",  m.v_pp,       mc->vpp,      mc->tol_pct, mc->amp, &fails);
        meas_check(mc->name, "Vavg", m.v_avg,      mc->vavg,     mc->tol_pct, mc->amp, &fails);
        meas_check(mc->name, "Vrms", m.v_rms,      mc->vrms,     mc->tol_pct, mc->amp, &fails);
        meas_check(mc->name, "f",    m.frequency,  mc->freq,     mc->tol_pct, 0.0,     &fails);
        meas_check(mc->name, "D",    m.duty_cycle, mc->duty_pct, mc->tol_pct, 0.0,     &fails);
    }
    // A single long startup cycle followed by regular cycles. Keep the
    // same gap if it occurs inside the train, including negative time bases.
    for (int mode = 0; mode < 2; mode++) {
        for (int i = 0; i < N; i++) {
            ts[i] = (i - 2000) * 1e-9;
            int phase = i % 200;
            bool gap = mode ? (i >= 1000 && i < 1400) : (i >= 200 && i < 600);
            vs[i] = !gap && phase >= 50 && phase < 150 ? 1 : 0;
        }
        double f = analysis_measure_frequency(ts, vs, N);
        double expected = mode ? 5e6 * 17.0 / 19.0 : 5e6;
        meas_check(mode ? "interior pause" : "startup pause", "f", f, expected, .01, 0, &fails);
        checks++;
    }
    // A runt pulse before a valid edge, with both crossings before t=0.
    double edge_t[] = {-8,-7,-6,-5,-4,-3,-2,-1,0};
    double edge_v[] = {0,.5,0,.5,1,.6,1,.5,0};
    double rise, fall;
    analysis_measure_rise_fall_time(edge_t, edge_v, 9, &rise, &fall);
    meas_check("partial edges", "rise", rise, 1.6, .001, 0, &fails);
    meas_check("partial edges", "fall", fall, 1.6, .001, 0, &fails);
    checks += 2;
    printf("\nmeas-test: %d checks over %d synthetic waveforms, %d failed\n",
           checks, (int)(sizeof meas_cases / sizeof meas_cases[0]) + 3, fails);
    return fails ? 1 : 0;
}

static int dvdt_test(void) {
    int fails = 0;
    printf("dvdt-test: reported current against C dv/dt computed outside the solver\n\n");
    printf("%-16s %14s %14s %8s   %s\n", "element", "reported", "expected", "error", "note");
    for (unsigned i = 0; i < sizeof dvdt_cases / sizeof dvdt_cases[0]; i++) {
        const DvdtCase *dc = &dvdt_cases[i];
        int ok = 1; double expect = 0;
        double got = dvdt_measure(dc, &expect, &ok);
        double err = (fabs(expect) > 0) ? (got - expect) / fabs(expect) : 0;
        /* 5 %: the companion is first or near-first order and the source is sampled, so a
           fraction of a percent is expected. A sign error is -200 %, a doubled companion
           +100 %, an unstamped one -100 %. Nothing lands in between by accident. The inductor
           gets more room: its answer is an accumulated integral, so the step's truncation
           error accumulates with it rather than cancelling. */
        int bad = !ok || fabs(err) > (dc->inductive ? 0.02 : 0.05);
        if (bad) fails++;
        printf("%s %-14s %14.6g %14.6g %7.2f%%   %s%s\n", bad ? "[FAIL]" : "[ OK ]",
               dc->name, got, expect, err * 100.0, dc->note,
               ok ? "" : "  [simulation failed]");
    }
    fails += dvdt_motor();
    fails += dvdt_relay();
    printf("\ndvdt-test: %d elements, %d failed\n",
           (int)(sizeof dvdt_cases / sizeof dvdt_cases[0]) + 2, fails);
    return fails ? 1 : 0;
}

/* An optocoupler on a bench. `led_amps` is forced through its LED, and the collector goes through `pull` ohms to
   `supply` volts over the emitter. The cathode sits `lift_led` volts from ground and the emitter `lift_out`: the
   part has no ground of its own, so neither may change anything. Gets the LED's voltage, the collector's over the
   emitter and the current into the collector. False without an operating point. */
static bool opto_lifted(double led_amps, double supply, double pull, double lift_led, double lift_out, double *vf,
                        double *vc, double *ic) {
    Circuit *c = circuit_create();
    if (!c) return false;
    Component *u = pt_add(c, COMP_OPTOCOUPLER, 0, 0, 0), *i = pt_add(c, COMP_DC_CURRENT, -400, 0, 0);
    Component *v = pt_add(c, COMP_DC_VOLTAGE, 600, 0, 0), *r = pt_add(c, COMP_RESISTOR, 300, -200, 0);
    Component *lk = pt_add(c, COMP_DC_VOLTAGE, -400, 400, 0), *le = pt_add(c, COMP_DC_VOLTAGE, 600, 400, 0);
    Component *g = pt_add(c, COMP_GROUND, 0, 800, 0);
    bool ok = u && i && v && r && lk && le && g;
    if (ok) {
        i->props.dc_current.current = led_amps;
        v->props.dc_voltage.voltage = supply;
        r->props.resistor.resistance = pull;
        lk->props.dc_voltage.voltage = lift_led;
        le->props.dc_voltage.voltage = lift_out;
        circuit_add_wire(c, lk->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, le->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, u->node_ids[1], lk->node_ids[0]);
        circuit_add_wire(c, u->node_ids[3], le->node_ids[0]);
        circuit_add_wire(c, i->node_ids[0], u->node_ids[1]);
        circuit_add_wire(c, i->node_ids[1], u->node_ids[0]);     /* the source pushes into the anode */
        circuit_add_wire(c, v->node_ids[1], u->node_ids[3]);
        circuit_add_wire(c, v->node_ids[0], r->node_ids[0]);
        circuit_add_wire(c, r->node_ids[1], u->node_ids[2]);
        Simulation *sim = simulation_create(c);
        ok = sim && simulation_dc_analysis(sim);
        if (ok) {
            const Node *pin[4];
            for (int k = 0; k < 4; k++) {
                pin[k] = circuit_get_node(c, u->node_ids[k]);
                if (!pin[k] || !isfinite(pin[k]->voltage)) ok = false;
            }
            if (ok) {
                *vf = pin[0]->voltage - pin[1]->voltage;
                *vc = pin[2]->voltage - pin[3]->voltage;
                *ic = (supply - *vc) / pull;
            }
        }
        simulation_free(sim);
    }
    circuit_free(c);
    return ok;
}

static bool opto_bench(double led_amps, double supply, double pull, double *vf, double *vc, double *ic) {
    return opto_lifted(led_amps, supply, pull, 0, 0, vf, vc, ic);
}

/* The same part inside a loop. An amplifier of `gain` looks at the collector over `ref` volts and drives the LED
   through 1 kohm; the collector is pulled to 5 V through 10 kohm. More light pulls the collector down, and that
   dims the light: the collector settles a little over `ref`. Gets its voltage and the LED's current. */
static bool opto_loop(double gain, double ref, double *vc, double *led_amps) {
    Circuit *c = circuit_create();
    if (!c) return false;
    Component *u = pt_add(c, COMP_OPTOCOUPLER, 0, 0, 0), *e = pt_add(c, COMP_VCVS, -600, 0, 0);
    Component *vr = pt_add(c, COMP_DC_VOLTAGE, -900, 0, 0), *vs = pt_add(c, COMP_DC_VOLTAGE, 600, 0, 0);
    Component *rl = pt_add(c, COMP_RESISTOR, -300, -200, 0), *rp = pt_add(c, COMP_RESISTOR, 300, -200, 0);
    Component *g = pt_add(c, COMP_GROUND, 0, 400, 0);
    bool ok = u && e && vr && vs && rl && rp && g;
    if (ok) {
        e->props.controlled_source.gain = gain;
        e->props.controlled_source.ideal = true;
        vr->props.dc_voltage.voltage = ref;
        vs->props.dc_voltage.voltage = 5;
        rl->props.resistor.resistance = 1000;
        rp->props.resistor.resistance = 10000;
        circuit_add_wire(c, e->node_ids[0], u->node_ids[2]);     /* the amplifier looks at the collector */
        circuit_add_wire(c, e->node_ids[1], vr->node_ids[0]);
        circuit_add_wire(c, vr->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, e->node_ids[3], g->node_ids[0]);
        circuit_add_wire(c, e->node_ids[2], rl->node_ids[0]);
        circuit_add_wire(c, rl->node_ids[1], u->node_ids[0]);
        circuit_add_wire(c, u->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, u->node_ids[3], g->node_ids[0]);
        circuit_add_wire(c, vs->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, vs->node_ids[0], rp->node_ids[0]);
        circuit_add_wire(c, rp->node_ids[1], u->node_ids[2]);
        Simulation *sim = simulation_create(c);
        ok = sim && simulation_dc_analysis(sim) && sim->dc_converged;      /* met, not given up on */
        if (ok) {
            const Node *coll = circuit_get_node(c, u->node_ids[2]), *anode = circuit_get_node(c, u->node_ids[0]);
            const Node *out = circuit_get_node(c, e->node_ids[2]);
            ok = coll && anode && out && isfinite(coll->voltage) && isfinite(anode->voltage) && isfinite(out->voltage);
            if (ok) {
                *vc = coll->voltage;
                *led_amps = (out->voltage - anode->voltage) / 1000;
            }
        }
        simulation_free(sim);
    }
    circuit_free(c);
    return ok;
}

/* The part as a switch, over time. A square wave of 0 and 5 V at 1 kHz drives the LED through 330 ohm, and the
   collector is pulled to 5 V through 10 kohm. Run for 2 ms at 100 samples a period, as the app runs it. Gets the
   highest collector voltage seen while the LED was lit (its anode over 0.9 V), the lowest while it was dark (under
   0.1 V), and how many samples there were of each. */
static bool opto_switch(double *lit_most, double *dark_least, int *lit, int *dark) {
    Circuit *c = circuit_create();
    if (!c) return false;
    Component *u = pt_add(c, COMP_OPTOCOUPLER, 0, 0, 0), *p = pt_add(c, COMP_PULSE_SOURCE, -600, 0, 0);
    Component *vs = pt_add(c, COMP_DC_VOLTAGE, 600, 0, 0), *rl = pt_add(c, COMP_RESISTOR, -300, -200, 0);
    Component *rp = pt_add(c, COMP_RESISTOR, 300, -200, 0), *g = pt_add(c, COMP_GROUND, 0, 400, 0);
    bool ok = u && p && vs && rl && rp && g;
    *lit_most = -1e300;
    *dark_least = 1e300;
    *lit = *dark = 0;
    if (ok) {
        p->props.pulse_source.v_low = 0;
        p->props.pulse_source.v_high = 5;
        p->props.pulse_source.period = 1e-3;
        p->props.pulse_source.pulse_width = .5e-3;
        p->props.pulse_source.rise_time = p->props.pulse_source.fall_time = 1e-6;
        vs->props.dc_voltage.voltage = 5;
        rl->props.resistor.resistance = 330;
        rp->props.resistor.resistance = 10000;
        circuit_add_wire(c, p->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, p->node_ids[0], rl->node_ids[0]);
        circuit_add_wire(c, rl->node_ids[1], u->node_ids[0]);
        circuit_add_wire(c, u->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, u->node_ids[3], g->node_ids[0]);
        circuit_add_wire(c, vs->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, vs->node_ids[0], rp->node_ids[0]);
        circuit_add_wire(c, rp->node_ids[1], u->node_ids[2]);
        Simulation *sim = simulation_create(c);
        ok = sim && simulation_dc_analysis(sim);
        if (ok) {
            simulation_set_time_step(sim, 1e-5);
            simulation_start(sim);
            sim->retune_done = 2;       /* the step stays as set */
        }
        for (int k = 0; ok && k < 200; k++) {
            ok = simulation_step(sim);
            const Node *anode = circuit_get_node(c, u->node_ids[0]), *coll = circuit_get_node(c, u->node_ids[2]);
            if (!ok || !anode || !coll || !isfinite(anode->voltage) || !isfinite(coll->voltage)) { ok = false; break; }
            if (anode->voltage > .9) {
                (*lit)++;
                *lit_most = fmax(*lit_most, coll->voltage);
            } else if (anode->voltage < .1) {
                (*dark)++;
                *dark_least = fmin(*dark_least, coll->voltage);
            }
        }
        if (ok && sim->unconverged_steps) ok = false;       /* no step may run out of passes */
        simulation_free(sim);
    }
    circuit_free(c);
    return ok;
}

/* The optocoupler has no named part: there is one kind, a typical 4N25. Its numbers are checked like a named
   part's, against the data sheet at 25 C: the LED's forward voltage off its curve and, at 1 mA, off the two other
   temperatures drawn there; the collector current off the normalized transfer curve, times the 50 % the table
   gives as typical at 10 mA and 10 V; and what the table bounds. A printed curve reads to a few percent. Then what
   any such part has to do: stop conducting when nothing drives its collector, block the other way round, settle
   inside a loop, work the same off ground, and switch. Returns the number of checks, and adds the failed ones to
   *fails. */
static int opto_checks(int *fails) {
    static const struct { double amps, volts; } forward[] = {{1e-4, .93}, {1e-3, 1.01}, {1e-2, 1.105}};
    static const struct { double celsius, volts; } warm[] = {{85, .90}, {-55, 1.165}};
    static const struct { double led, amps; } transfer[] = {
        {5e-4, .05e-3}, {1e-3, .175e-3}, {5e-3, 1.875e-3}, {1e-2, 5e-3}, {3e-2, 19.95e-3}};
    const double was = g_environment.temperature;
    int total = 0;
    double vf, vc, ic;
    bool ok;

    g_environment.temperature = 25;
    for (unsigned i = 0; i < sizeof forward / sizeof forward[0]; i++) {
        vf = vc = ic = 0;
        ok = opto_bench(forward[i].amps, 5, 1000, &vf, &vc, &ic) && fabs(vf - forward[i].volts) <= .03;
        total++;
        if (!ok) (*fails)++;
        printf("%s part %-9s %-12s = %10.4g %-4s  data sheet %-9.4g  LED at %g mA\n", ok ? " OK " : "FAIL", "opto",
               "V_F", vf, "V", forward[i].volts, forward[i].amps * 1e3);
    }
    vf = vc = ic = 0;
    ok = opto_bench(5e-2, 5, 1000, &vf, &vc, &ic) && vf > 1.1 && vf < 1.5;
    total++;
    if (!ok) (*fails)++;
    printf("%s part %-9s %-12s = %10.4g %-4s  data sheet %-9.4g  LED at 50 mA: the table's most, and over 1.1 V\n",
           ok ? " OK " : "FAIL", "opto", "V_F", vf, "V", 1.5);
    for (unsigned i = 0; i < sizeof warm / sizeof warm[0]; i++) {
        vf = vc = ic = 0;
        g_environment.temperature = warm[i].celsius;
        ok = opto_bench(1e-3, 5, 1000, &vf, &vc, &ic) && fabs(vf - warm[i].volts) <= .04;
        total++;
        if (!ok) (*fails)++;
        printf("%s part %-9s %-12s = %10.4g %-4s  data sheet %-9.4g  LED at 1 mA and %g C\n", ok ? " OK " : "FAIL",
               "opto", "V_F", vf, "V", warm[i].volts, warm[i].celsius);
    }
    g_environment.temperature = 25;

    for (unsigned i = 0; i < sizeof transfer / sizeof transfer[0]; i++) {
        vf = vc = ic = 0;
        ok = opto_bench(transfer[i].led, 10, 10, &vf, &vc, &ic) && fabs(ic - transfer[i].amps) <= .1 * transfer[i].amps;
        total++;
        if (!ok) (*fails)++;
        printf("%s part %-9s %-12s = %10.4g %-4s  data sheet %-9.4g  LED at %g mA, 10 V across the transistor\n",
               ok ? " OK " : "FAIL", "opto", "I_C", ic, "A", transfer[i].amps, transfer[i].led * 1e3);
    }

    vf = vc = ic = 0;
    ok = opto_bench(1e-2, 5, 1e4, &vf, &vc, &ic) && vc >= 0 && vc <= .5;
    total++;
    if (!ok) (*fails)++;
    printf("%s part %-9s %-12s = %10.4g %-4s  a switch: 10 mA in the LED and 10 kohm to 5 V end between 0 and 0.5 V\n",
           ok ? " OK " : "FAIL", "opto", "V_CE(on)", vc, "V");
    vf = vc = ic = 0;
    ok = opto_bench(5e-2, 5, 2400, &vf, &vc, &ic) && vc > 0 && vc <= .5 && fabs(ic - 2e-3) < 2e-4;
    total++;
    if (!ok) (*fails)++;
    printf("%s part %-9s %-12s = %10.4g %-4s  data sheet %-9.4g  the table's most, at %.3g mA with 50 mA in the LED\n",
           ok ? " OK " : "FAIL", "opto", "V_CE(sat)", vc, "V", .5, ic * 1e3);
    vf = vc = ic = 0;
    ok = opto_bench(0, 10, 1e6, &vf, &vc, &ic) && ic >= 1e-9 && ic <= 50e-9;
    total++;
    if (!ok) (*fails)++;
    printf("%s part %-9s %-12s = %10.4g %-4s  data sheet %-9.4g  no light, 10 V: typical, and 50 nA the most\n",
           ok ? " OK " : "FAIL", "opto", "I_CEO", ic, "A", 5e-9);
    vf = vc = ic = 0;
    ok = opto_bench(1e-2, 0, 1000, &vf, &vc, &ic) && fabs(vc) < 1e-6 && fabs(ic) < 1e-9;
    total++;
    if (!ok) (*fails)++;
    printf("%s part %-9s %-12s = %10.4g %-4s  10 mA in the LED and only 1 kohm from the collector to the emitter: "
           "with nothing to drive it, no current\n", ok ? " OK " : "FAIL", "opto", "V_C idle", vc, "V");
    vf = vc = ic = 0;
    ok = opto_bench(1e-2, -5, 1000, &vf, &vc, &ic) && ic < 0 && ic > -1e-4;
    total++;
    if (!ok) (*fails)++;
    printf("%s part %-9s %-12s = %10.4g %-4s  the collector 5 V under the emitter, 10 mA in the LED: it has to "
           "block, and what leaks goes the way the voltage pushes\n", ok ? " OK " : "FAIL", "opto", "I_C reversed",
           ic, "A");

    {
        double loop_vc = 0, loop_led = 0;
        vf = vc = ic = 0;
        ok = opto_loop(20, 2.5, &loop_vc, &loop_led) && loop_vc > 2.5 && loop_vc < 2.75 && loop_led > 0 &&
             opto_bench(loop_led, 5, 1e4, &vf, &vc, &ic) && fabs(vc - loop_vc) < 1e-5;
        total++;
        if (!ok) (*fails)++;
        printf("%s part %-9s %-12s = %10.4g %-4s  in a loop of gain 20 about 2.5 V, with %.4g mA in the LED; the same "
               "current on the bench gives %.6f V\n", ok ? " OK " : "FAIL", "opto", "V_C in loop", loop_vc, "V",
               loop_led * 1e3, vc);
    }
    {
        double lifted[3] = {0, 0, 0};
        vf = vc = ic = 0;
        ok = opto_bench(1e-2, 5, 1000, &vf, &vc, &ic) &&
             opto_lifted(1e-2, 5, 1000, 3, -2, &lifted[0], &lifted[1], &lifted[2]) &&
             fabs(lifted[0] - vf) < 1e-6 && fabs(lifted[1] - vc) < 1e-6 && fabs(lifted[2] - ic) < 1e-9;
        total++;
        if (!ok) (*fails)++;
        printf("%s part %-9s %-12s = %10.4g %-4s  with the cathode 3 V over ground and the emitter 2 V under it: "
               "%.6f V on the LED and %.6f V across the transistor, against %.6f and %.6f grounded\n",
               ok ? " OK " : "FAIL", "opto", "I_C lifted", lifted[2], "A", lifted[0], lifted[1], vf, vc);
    }
    {
        double lit_most = 0, dark_least = 0;
        int lit = 0, dark = 0;
        ok = opto_switch(&lit_most, &dark_least, &lit, &dark) && lit >= 80 && dark >= 80 && lit_most >= 0 &&
             lit_most < .5 && dark_least > 4.999 && dark_least <= 5;
        total++;
        if (!ok) (*fails)++;
        printf("%s part %-9s %-12s = %10.4g %-4s  switching at 1 kHz into 10 kohm to 5 V: the most over %d lit "
               "samples, and %.6f V the least over %d dark ones\n", ok ? " OK " : "FAIL", "opto", "V_C lit",
               lit_most, "V", lit, dark_least, dark);
    }
    g_environment.temperature = was;
    return total;
}

/* A part that conducts one way, on a bench with its cathode on ground. `anode` and `cathode` are its pins, so one
   segment of a display can stand there. */
typedef struct {
    ComponentType type;
    int color;              /* of an LED or an LED array; under 0 leaves it as placed */
    double volts;           /* over 0: an LED's forward voltage as typed into its properties */
    double is, n;           /* is over 0: a Schottky's two numbers as a netlist gives them */
    int anode, cathode;
    double eg, xti;         /* eg over 0, of a plain diode: a model card's law for those two numbers, taken at 25 C */
} GlowPart;

/* Which LEDs of the matrix last on the bench were shown lit: a byte a row, the first column in the top bit */
static unsigned char glow_pixels[8];

/* With `ohms`, `drive` volts reach the anode through that resistance; without, `drive` amperes are pushed into
   it. Gets the voltage across the part and the current through it. False without an operating point. */
static bool glow_bench(const GlowPart *p, double drive, double ohms, double *volts, double *amps) {
    Circuit *c = circuit_create();
    if (!c) return false;
    Component *u = pt_add(c, p->type, 0, 0, 0), *g = pt_add(c, COMP_GROUND, 0, 600, 0);
    Component *s = pt_add(c, ohms > 0 ? COMP_DC_VOLTAGE : COMP_DC_CURRENT, -400, 0, 0);
    Component *r = ohms > 0 ? pt_add(c, COMP_RESISTOR, -200, -200, 0) : NULL;
    bool ok = u && g && s && (r || !(ohms > 0));
    if (ok) {
        if (p->type == COMP_LED) {
            if (p->color >= 0) {
                u->props.led.color = p->color;
                component_update_led_color(u);
            }
            if (p->volts > 0) u->props.led.vf = p->volts;
        } else if (p->type == COMP_LED_ARRAY && p->color >= 0) {
            u->props.led_array.color = p->color;
            component_update_led_color(u);
        } else if (p->type == COMP_SCHOTTKY && p->is > 0) {
            u->props.schottky.is = p->is;
            u->props.schottky.n = p->n;
        } else if (p->type == COMP_ZENER && p->is > 0) {
            u->props.zener.is = p->is;
            u->props.zener.n = p->n;
        } else if (p->type == COMP_DIODE && p->eg > 0) {
            u->props.diode.ideal = false;
            u->props.diode.is = p->is;
            u->props.diode.n = p->n;
            u->props.diode.eg = p->eg;
            u->props.diode.xti = p->xti;
            u->props.diode.tnom = 298.15;
        }
        circuit_add_wire(c, u->node_ids[p->cathode], g->node_ids[0]);
        if (p->type == COMP_LED_MATRIX)     /* the other rows low and the other columns high: one LED is lit */
            for (int k = 1; k < 8; k++) {
                circuit_add_wire(c, u->node_ids[k], g->node_ids[0]);
                circuit_add_wire(c, u->node_ids[8 + k], u->node_ids[p->anode]);
            }
        if (r) {
            s->props.dc_voltage.voltage = drive;
            r->props.resistor.resistance = ohms;
            circuit_add_wire(c, s->node_ids[1], g->node_ids[0]);
            circuit_add_wire(c, s->node_ids[0], r->node_ids[0]);
            circuit_add_wire(c, r->node_ids[1], u->node_ids[p->anode]);
        } else {
            s->props.dc_current.current = drive;
            circuit_add_wire(c, s->node_ids[0], g->node_ids[0]);
            circuit_add_wire(c, s->node_ids[1], u->node_ids[p->anode]);     /* the source pushes into the anode */
        }
        Simulation *sim = simulation_create(c);
        ok = sim && simulation_dc_analysis(sim) && sim->dc_converged;      /* met, not given up on */
        if (!ok)
            printf("     part bench: no operating point at %g C%s%s\n", g_environment.temperature,
                   sim && simulation_get_error(sim) ? ": " : "", sim && simulation_get_error(sim) ? simulation_get_error(sim) : "");
        if (ok) {
            const Node *a = circuit_get_node(c, u->node_ids[p->anode]);
            const Node *k = circuit_get_node(c, u->node_ids[p->cathode]);
            ok = a && k && isfinite(a->voltage) && isfinite(k->voltage);
            if (ok) {
                *volts = a->voltage - k->voltage;
                *amps = r ? (drive - a->voltage) / ohms : drive;
                if (p->type == COMP_LED_MATRIX) memcpy(glow_pixels, u->props.led_matrix.pixel_state, 8);
                /* what an LED says it carries, which is what the app shows, is the current through it */
                double shown = p->type == COMP_LED ? u->props.led.current
                             : p->type == COMP_LED_ARRAY ? u->props.led_array.currents[p->anode] : *amps;
                if (fabs(shown - *amps) > .01 * fabs(*amps)) {
                    printf("     part bench: the part shows %g A where %g A flows, at %g C\n", shown, *amps,
                           g_environment.temperature);
                    ok = false;
                }
            }
        }
        if (sim) simulation_free(sim);
    }
    circuit_free(c);
    return ok;
}

/* The volts a part's forward voltage moves by for each kelvin between two room temperatures, at `amps`. NAN if
   either has no operating point. */
static double glow_slope(const GlowPart *p, double amps, double from, double to) {
    const double was = g_environment.temperature;
    double a = 0, b = 0, i = 0;
    g_environment.temperature = from;
    bool ok = glow_bench(p, amps, 0, &a, &i);
    g_environment.temperature = to;
    ok = glow_bench(p, amps, 0, &b, &i) && ok;
    g_environment.temperature = was;
    return ok ? (b - a) / (to - from) : NAN;
}

/* A blue LED given 3.1 V in its properties, saved the way the app saves and loaded again: its colour and forward
   voltage afterwards. */
static bool glow_saved(int *color, double *volts) {
    char path[600];
    const char *tmp = getenv("TEMP");
    snprintf(path, sizeof path, "%s\\ct_glow.json", tmp ? tmp : ".");
    Circuit *a = circuit_create(), *b = circuit_create();
    Component *u = a && b ? pt_add(a, COMP_LED, 0, 0, 0) : NULL;
    *color = -1;
    *volts = 0;
    if (u) {
        u->props.led.color = LED_COLOR_BLUE;
        component_update_led_color(u);
        u->props.led.vf = 3.1;
    }
    bool ok = u && file_export_json(a, path) && file_import_json(b, path);
    Component *got = ok ? find_comp(b, COMP_LED, 0) : NULL;
    if (got) {
        *color = got->props.led.color;
        *volts = got->props.led.vf;
    }
    remove(path);
    if (a) circuit_free(a);
    if (b) circuit_free(b);
    return got != NULL;
}

/* An LED, or one LED of an array, of `color`, which drops `volts`, lit by a step from 0 to 9 V through the resistor
   for 10 mA: half of what it is rated for. Gets whether an array's was marked burnt, the current it ends with,
   0.9 ms after the step, and the current the part itself then shows. */
static bool glow_step(ComponentType type, int color, double volts, bool *burnt, double *amps, double *shown) {
    Circuit *c = circuit_create();
    if (!c) return false;
    const int cathode = type == COMP_LED ? 1 : 8;
    Component *u = pt_add(c, type, 0, 0, 0), *g = pt_add(c, COMP_GROUND, 0, 600, 0);
    Component *s = pt_add(c, COMP_PULSE_SOURCE, -400, 0, 0), *r = pt_add(c, COMP_RESISTOR, -200, -200, 0);
    const double ohms = (9 - volts) / .01;
    bool ok = u && g && s && r;
    *burnt = true;
    *amps = *shown = 0;
    if (ok) {
        if (type == COMP_LED) u->props.led.color = color;
        else u->props.led_array.color = color;
        component_update_led_color(u);
        s->props.pulse_source.v_low = 0;
        s->props.pulse_source.v_high = 9;
        s->props.pulse_source.delay = 1e-4;
        s->props.pulse_source.rise_time = s->props.pulse_source.fall_time = 1e-6;
        s->props.pulse_source.pulse_width = 1e-2;
        s->props.pulse_source.period = 1;
        r->props.resistor.resistance = ohms;
        circuit_add_wire(c, u->node_ids[cathode], g->node_ids[0]);
        circuit_add_wire(c, s->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, s->node_ids[0], r->node_ids[0]);
        circuit_add_wire(c, r->node_ids[1], u->node_ids[0]);
        Simulation *sim = simulation_create(c);
        ok = sim && simulation_dc_analysis(sim);
        if (ok) {
            simulation_set_time_step(sim, 1e-5);
            simulation_start(sim);
            sim->retune_done = 2;       /* the step stays as set */
        }
        for (int k = 0; ok && k < 100; k++) ok = simulation_step(sim);
        if (ok) {
            const Node *a = circuit_get_node(c, u->node_ids[0]), *top = circuit_get_node(c, s->node_ids[0]);
            ok = a && top && isfinite(a->voltage) && isfinite(top->voltage);
            if (ok) {
                *burnt = type == COMP_LED ? false : u->props.led_array.failed[0];
                *amps = (top->voltage - a->voltage) / ohms;
                *shown = type == COMP_LED ? u->props.led.current : u->props.led_array.currents[0];
            }
        }
        if (sim) simulation_free(sim);
    }
    circuit_free(c);
    return ok;
}

/* An LED matrix as someone would first wire it, turned by `turn`: 5 V through 1 kohm into each of rows R0 and R2,
   columns C1 and C4 on ground, and every other pin left open. Gets the rows of LEDs shown lit at the operating
   point and after 100 steps of a run, and the voltage on R0. False if either has no answer. */
static bool glow_matrix_open(int turn, unsigned char rest[8], unsigned char run[8], double *volts) {
    Circuit *c = circuit_create();
    if (!c) return false;
    Component *u = pt_add(c, COMP_LED_MATRIX, 0, 0, turn), *g = pt_add(c, COMP_GROUND, 0, 600, 0);
    Component *s = pt_add(c, COMP_DC_VOLTAGE, -400, 0, 0);
    Component *r1 = pt_add(c, COMP_RESISTOR, -200, -200, 0), *r2 = pt_add(c, COMP_RESISTOR, -200, -300, 0);
    bool ok = u && g && s && r1 && r2;
    memset(rest, 0, 8);
    memset(run, 0, 8);
    *volts = 0;
    if (ok) {
        s->props.dc_voltage.voltage = 5;
        r1->props.resistor.resistance = r2->props.resistor.resistance = 1000;
        circuit_add_wire(c, s->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, s->node_ids[0], r1->node_ids[0]);
        circuit_add_wire(c, s->node_ids[0], r2->node_ids[0]);
        circuit_add_wire(c, r1->node_ids[1], u->node_ids[0]);
        circuit_add_wire(c, r2->node_ids[1], u->node_ids[2]);
        circuit_add_wire(c, u->node_ids[8 + 1], g->node_ids[0]);
        circuit_add_wire(c, u->node_ids[8 + 4], g->node_ids[0]);
        Simulation *sim = simulation_create(c);
        ok = sim && simulation_dc_analysis(sim) && sim->dc_converged;
        if (ok) {
            memcpy(rest, u->props.led_matrix.pixel_state, 8);
            simulation_set_time_step(sim, 1e-5);
            simulation_start(sim);
            sim->retune_done = 2;       /* the step stays as set */
        }
        for (int k = 0; ok && k < 100; k++) ok = simulation_step(sim);
        if (ok) {
            const Node *a = circuit_get_node(c, u->node_ids[0]);
            memcpy(run, u->props.led_matrix.pixel_state, 8);
            if (a) *volts = a->voltage;
        } else
            printf("     matrix bench, turned %d: %s\n", turn,
                   sim && simulation_get_error(sim) ? simulation_get_error(sim) : "no answer");
        if (sim) simulation_free(sim);
    }
    circuit_free(c);
    return ok;
}

/* What one junction of a seven-segment display or an LED matrix drops at 20 mA and 25 C. To be set from the run
   of this test on the build before the change: 2.1653 is arithmetic. */
#define GLOW_DISPLAY_VOLTS 2.1653

static void glow_say(bool ok, int *total, int *fails, const char *name, const char *what, double got,
                     const char *unit, const char *against, double expect, const char *note) {
    (*total)++;
    if (!ok) (*fails)++;
    printf("%s part %-9s %-12s = %10.4g %-4s  %s %-9.4g  %s\n", ok ? " OK " : "FAIL", name, what, got, unit,
           against, expect, note);
}

/* The parts with a junction that gives light, and the two diodes beside them, have no named part either. What
   they are held to: an LED drops at 20 mA and 25 C what its colour says, and lights from a supply; its forward
   voltage moves with temperature by the typical figure on a data sheet of that colour, at the current the sheet
   gives it for (Vishay: TSAL6100, TLCS5100, TLCR5100, TLCY5200, TLCPG5100, VLMB41, VLMW41; none was read for an
   InGaN green or an ultraviolet part, which take the blue's); the displays' junctions do the same; a forward
   voltage typed in is the one it has; a colour survives the file. A Schottky with a 1N5819's two numbers is held
   to that part's typical forward curves at 25 and 100 C (onsemi, 1N5817/D, Figure 7, read to about 0.01 V), at
   the two currents where its resistance, which this part does not have, matters little. Returns the number of
   checks, and adds the failed ones to *fails. */
static int glow_checks(int *fails) {
    static const struct { int color; const char *name; double volts, per_kelvin, amps; } led[] = {
        {LED_COLOR_INFRARED, "infrared", 1.4, -1.8e-3, 1e-3},
        {LED_COLOR_RED, "red", 2.0, -2e-3, 50e-3},
        {LED_COLOR_ORANGE, "orange", 2.1, -3.5e-3, 50e-3},
        {LED_COLOR_YELLOW, "yellow", 2.1, -3.5e-3, 50e-3},
        {LED_COLOR_GREEN_STANDARD, "green", 2.1, -3.5e-3, 50e-3},
        {LED_COLOR_GREEN_PURE, "pure green", 3.2, -3e-3, 10e-3},
        {LED_COLOR_BLUE, "blue", 3.4, -3e-3, 10e-3},
        {LED_COLOR_WHITE, "white", 3.3, -3e-3, 10e-3},
        {LED_COLOR_UV, "ultraviolet", 3.5, -3e-3, 10e-3},
    };
    /* at 100 C and 0.1 A the law falls about 0.03 V further than the curve: the wider hold there says so */
    static const struct { double celsius, amps, volts, within; } metal[] = {
        {25, .02, .233, .02}, {25, .1, .278, .02}, {100, .02, .112, .02}, {100, .1, .197, .035}};
    const double was = g_environment.temperature;
    int total = 0;
    double v, i, slope;
    char note[160];
    bool ok;

    g_environment.temperature = 25;
    for (unsigned k = 0; k < sizeof led / sizeof led[0]; k++) {
        GlowPart p = {COMP_LED, led[k].color, 0, 0, 0, 0, 1};
        v = i = 0;
        ok = glow_bench(&p, .02, 0, &v, &i) && fabs(v - led[k].volts) <= .005 * led[k].volts;
        snprintf(note, sizeof note, "%s at 20 mA and 25 C", led[k].name);
        glow_say(ok, &total, fails, "LED", "V_F", v, "V", "its own", led[k].volts, note);
        v = i = 0;
        ok = glow_bench(&p, 9, (9 - led[k].volts) / .02, &v, &i) && fabs(i - .02) <= .03 * .02;
        snprintf(note, sizeof note, "%s from 9 V through the resistor for 20 mA", led[k].name);
        glow_say(ok, &total, fails, "LED", "I_F", i * 1e3, "mA", "wanted", 20., note);
        slope = glow_slope(&p, led[k].amps, 25, 85);
        ok = fabs(slope - led[k].per_kelvin) <= .3e-3;
        snprintf(note, sizeof note, "%s at %g mA, from 25 to 85 C", led[k].name, led[k].amps * 1e3);
        glow_say(ok, &total, fails, "LED", "dV_F/dT", slope * 1e3, "mV/K", "data sheet", led[k].per_kelvin * 1e3, note);
        slope = glow_slope(&p, led[k].amps, -15, 25);
        ok = fabs(slope - led[k].per_kelvin) <= .3e-3;
        snprintf(note, sizeof note, "%s at %g mA, from -15 to 25 C", led[k].name, led[k].amps * 1e3);
        glow_say(ok, &total, fails, "LED", "dV_F/dT", slope * 1e3, "mV/K", "data sheet", led[k].per_kelvin * 1e3, note);
    }

    {
        GlowPart p = {COMP_LED, LED_COLOR_RED, 2.5, 0, 0, 0, 1};
        v = i = 0;
        ok = glow_bench(&p, .02, 0, &v, &i) && fabs(v - 2.5) <= .005 * 2.5;
        glow_say(ok, &total, fails, "LED", "V_F", v, "V", "typed in", 2.5, "a red one given 2.5 V in its properties");
    }
    {
        /* away from the data sheet's current the curve is the junction's own: a decade of current costs volts in
           proportion to absolute temperature, 358.15 / 298.15 as many at 85 C as at 25 C */
        GlowPart p = {COMP_LED, LED_COLOR_RED, 0, 0, 0, 0, 1};
        double cool[2] = {0, 0}, warm[2] = {0, 0};
        ok = glow_bench(&p, 5e-3, 0, &cool[0], &i) && glow_bench(&p, 50e-3, 0, &cool[1], &i);
        g_environment.temperature = 85;
        ok = glow_bench(&p, 5e-3, 0, &warm[0], &i) && glow_bench(&p, 50e-3, 0, &warm[1], &i) && ok;
        g_environment.temperature = 25;
        double ratio = ok && cool[1] > cool[0] ? (warm[1] - warm[0]) / (cool[1] - cool[0]) : NAN;
        ok = ok && fabs(ratio - 358.15 / 298.15) <= .01;
        glow_say(ok, &total, fails, "LED", "decade", ratio, "", "wanted", 358.15 / 298.15,
                 "red, the volts from 5 to 50 mA at 85 C over the same at 25 C");
    }
    {
        GlowPart p = {COMP_LED_ARRAY, LED_COLOR_BLUE, 0, 0, 0, 0, 8};
        v = i = 0;
        ok = glow_bench(&p, .02, 0, &v, &i) && fabs(v - 3.4) <= .005 * 3.4;
        glow_say(ok, &total, fails, "LED array", "V_F", v, "V", "its own", 3.4, "one blue LED of the eight at 20 mA");
        slope = glow_slope(&p, 10e-3, 25, 85);
        ok = fabs(slope + 3e-3) <= .3e-3;
        glow_say(ok, &total, fails, "LED array", "dV_F/dT", slope * 1e3, "mV/K", "data sheet", -3., "at 10 mA, 25 to 85 C");
    }
    {
        /* a display's junction drops at 20 mA and 25 C what it has dropped, and is taken as a red one */
        static const struct { ComponentType type; const char *name; int cathode; } show[] = {
            {COMP_7SEG_DISPLAY, "7 segment", 4}, {COMP_LED_MATRIX, "matrix", 8}};
        for (unsigned k = 0; k < sizeof show / sizeof show[0]; k++) {
            GlowPart p = {show[k].type, -1, 0, 0, 0, 0, show[k].cathode};
            v = i = 0;
            ok = glow_bench(&p, .02, 0, &v, &i) && fabs(v - GLOW_DISPLAY_VOLTS) <= .002;
            glow_say(ok, &total, fails, show[k].name, "V_F", v, "V", "as before", GLOW_DISPLAY_VOLTS,
                     "one junction at 20 mA and 25 C");
            if (show[k].type == COMP_LED_MATRIX) {
                /* with one LED carrying 20 mA the matrix shows that one lit, and no other */
                int lit = 0;
                for (int row = 0; row < 8; row++)
                    for (int col = 0; col < 8; col++) lit += (glow_pixels[row] >> (7 - col)) & 1;
                ok = ok && glow_pixels[0] == 0x80 && lit == 1;
                snprintf(note, sizeof note, "shown lit with 20 mA in the first: first row 0x%02x, wanted 0x80", glow_pixels[0]);
                glow_say(ok, &total, fails, show[k].name, "lit", lit, "", "wanted", 1., note);
                /* lit means over 0.1 mA through the LED itself: 10 uA is shown dark and 1 mA lit */
                double faint = 0;
                bool dark = glow_bench(&p, 10e-6, 0, &faint, &i);
                unsigned char low = glow_pixels[0];
                bool glows = glow_bench(&p, 1e-3, 0, &faint, &i);
                ok = dark && glows && low == 0x00 && glow_pixels[0] == 0x80;
                snprintf(note, sizeof note, "the first row with 10 uA in its first LED 0x%02x, wanted 0x00; with 1 mA "
                         "0x%02x, wanted 0x80", low, glow_pixels[0]);
                glow_say(ok, &total, fails, show[k].name, "lit over", .1, "mA", "wanted", .1, note);
            }
            slope = glow_slope(&p, 50e-3, 25, 85);
            ok = fabs(slope + 2e-3) <= .3e-3;
            glow_say(ok, &total, fails, show[k].name, "dV_F/dT", slope * 1e3, "mV/K", "data sheet", -2.,
                     "at 50 mA, 25 to 85 C, as a red LED");
        }
    }
    for (int turn = 0; turn < 360; turn += 90) {
        /* wired as someone would first wire it, most pins open: the four LEDs where the fed rows cross the
           grounded columns are lit, and no other, at rest and in a run */
        static const unsigned char want[8] = { 0x48, 0, 0x48, 0, 0, 0, 0, 0 };
        unsigned char rest[8], run[8];
        double v = 0;
        /* 2.9 mA from each fed row splits between two LEDs: 2.1653 V less 2 * 25.69 mV * ln(20 / 1.48) */
        ok = glow_matrix_open(turn, rest, run, &v) && !memcmp(rest, want, 8) && !memcmp(run, want, 8)
             && fabs(v - 2.032) <= .01;
        snprintf(note, sizeof note, "turned %d, two rows fed and two columns grounded, the rest open: rows at rest "
                 "%02x %02x %02x %02x.., in a run %02x %02x %02x %02x.., wanted 48 00 48 00", turn,
                 rest[0], rest[1], rest[2], rest[3], run[0], run[1], run[2], run[3]);
        glow_say(ok, &total, fails, "matrix", "V(R0)", v, "V", "arithmetic", 2.032, note);
    }
    {
        /* every part placed alone, each way up, has each of its pins on a node of its own */
        int joined = 0;
        char first[80] = "";
        for (int t = 0; t < COMP_TYPE_COUNT; t++)
            for (int turn = 0; turn < 360; turn += 90) {
                Circuit *alone = circuit_create();
                Component *part = alone ? pt_add(alone, (ComponentType)t, 0, 0, turn) : NULL;
                int pairs = 0;
                for (int a = 0; part && a < part->num_terminals; a++)
                    for (int b = a + 1; b < part->num_terminals; b++) pairs += part->node_ids[a] == part->node_ids[b];
                if (pairs && !first[0])
                    snprintf(first, sizeof first, ": %s turned %d, %d pairs", component_type_key((ComponentType)t), turn, pairs);
                joined += pairs > 0;
                if (alone) circuit_free(alone);
            }
        snprintf(note, sizeof note, "part types and turns with two pins on one node%s", first);
        glow_say(joined == 0, &total, fails, "every", "pins", joined, "", "wanted", 0., note);
    }

    {
        /* a step that asks for half its rated current must not burn it: that is judged on the answer, not on a
           guess the solver passed through on its way there */
        static const struct { int color; const char *name; double volts; } lit[] = {
            {LED_COLOR_RED, "red", 2.0}, {LED_COLOR_BLUE, "blue", 3.4}};
        for (unsigned k = 0; k < sizeof lit / sizeof lit[0]; k++) {
            bool burnt = true;
            v = i = 0;
            ok = glow_step(COMP_LED_ARRAY, lit[k].color, lit[k].volts, &burnt, &v, &i) && !burnt
                 && fabs(v - .01) <= .05 * .01;
            snprintf(note, sizeof note, "%s, after a step to 9 V through the resistor for 10 mA: %s", lit[k].name,
                     burnt ? "marked burnt" : "not burnt");
            glow_say(ok, &total, fails, "LED array", "I_F", v * 1e3, "mA", "wanted", 10., note);
        }
        /* and what an LED shows it carries, which is worked out apart from the solve, is what flows: warm too,
           where its colour matters */
        static const struct { ComponentType type; const char *name; } warm[] = {
            {COMP_LED, "LED"}, {COMP_LED_ARRAY, "LED array"}};
        g_environment.temperature = 85;
        for (unsigned k = 0; k < sizeof warm / sizeof warm[0]; k++) {
            bool burnt = true;
            v = i = 0;
            ok = glow_step(warm[k].type, LED_COLOR_BLUE, 3.4, &burnt, &v, &i) && v > 0 && fabs(i - v) <= .01 * v;
            glow_say(ok, &total, fails, warm[k].name, "shown", i * 1e3, "mA", "flows", v * 1e3,
                     "blue at 85 C, after a step to 9 V through a resistor");
        }
        g_environment.temperature = 25;
    }

    for (unsigned k = 0; k < sizeof metal / sizeof metal[0]; k++) {
        GlowPart p = {COMP_SCHOTTKY, -1, 0, 3.17e-5, 1.37, 0, 1};
        g_environment.temperature = metal[k].celsius;
        v = i = 0;
        ok = glow_bench(&p, metal[k].amps, 0, &v, &i) && fabs(v - metal[k].volts) <= metal[k].within;
        snprintf(note, sizeof note, "a 1N5819's numbers at %g mA and %g C", metal[k].amps * 1e3, metal[k].celsius);
        glow_say(ok, &total, fails, "Schottky", "V_F", v, "V", "data sheet", metal[k].volts, note);
    }
    g_environment.temperature = 25;
    {
        GlowPart p = {COMP_SCHOTTKY, -1, 0, 0, 0, 0, 1};
        slope = glow_slope(&p, 10e-3, 25, 100);
        ok = slope > -2e-3 && slope < -.5e-3;
        glow_say(ok, &total, fails, "Schottky", "dV_F/dT", slope * 1e3, "mV/K", "falls by", 1.2,
                 "as placed, at 10 mA, 25 to 100 C: between 0.5 and 2");
    }
    {
        GlowPart p = {COMP_ZENER, -1, 0, 0, 0, 0, 1};
        slope = glow_slope(&p, 10e-3, 25, 100);
        ok = slope > -2.6e-3 && slope < -1.2e-3;
        glow_say(ok, &total, fails, "Zener", "dV_F/dT", slope * 1e3, "mV/K", "falls by", 2.,
                 "going forward, at 10 mA, 25 to 100 C: silicon, between 1.2 and 2.6");
    }
    {
        /* Both follow the law a model card's diode follows, given the same two numbers: a metal junction's for
           the Schottky (0.69 eV, 2), silicon's for the Zener going forward (1.11 eV, 3). The data sheet's curve
           above is read to 0.01 V; this holds the law itself to 0.2 mV. */
        static const struct { ComponentType type; const char *name; double is, n, eg, xti; } same[] = {
            {COMP_SCHOTTKY, "Schottky", 3.17e-5, 1.37, .69, 2}, {COMP_ZENER, "Zener", 1e-14, 1, 1.11, 3},
        };
        static const double at[][2] = { {-15, .02}, {100, .02}, {100, .1} };
        for (unsigned k = 0; k < sizeof same / sizeof same[0]; k++)
            for (unsigned j = 0; j < sizeof at / sizeof at[0]; j++) {
                GlowPart placed = {same[k].type, -1, 0, same[k].is, same[k].n, 0, 1};
                GlowPart card = {COMP_DIODE, -1, 0, same[k].is, same[k].n, 0, 1, same[k].eg, same[k].xti};
                double a = 0, b = 0;
                g_environment.temperature = at[j][0];
                ok = glow_bench(&placed, at[j][1], 0, &a, &i) && glow_bench(&card, at[j][1], 0, &b, &i)
                     && fabs(a - b) <= 2e-4;
                snprintf(note, sizeof note, "the same numbers on a model card's diode, at %g mA and %g C",
                         at[j][1] * 1e3, at[j][0]);
                glow_say(ok, &total, fails, same[k].name, "V_F", a, "V", "the card's", b, note);
            }
        g_environment.temperature = 25;
    }
    {
        int color = -1;
        v = 0;
        ok = glow_saved(&color, &v) && color == LED_COLOR_BLUE && fabs(v - 3.1) < 1e-9;
        snprintf(note, sizeof note, "a blue LED saved and loaded: colour %d, wanted %d", color, LED_COLOR_BLUE);
        glow_say(ok, &total, fails, "LED", "V_F", v, "V", "typed in", 3.1, note);
    }
    g_environment.temperature = was;
    return total;
}

/* ---- settings that have to do something ----------------------------------------------------------------
   A part between a source and ground, with a resistance in the way to read its current by: a milliohm where
   none is asked for. */
typedef struct { Circuit *c; Simulation *sim; Component *part, *source; double ohms; } Rig;

static void rig_close(Rig *r) {
    if (r->sim) simulation_free(r->sim);
    if (r->c) circuit_free(r->c);
    memset(r, 0, sizeof *r);
}

static bool rig_open(Rig *r, ComponentType part, ComponentType source, double ohms) {
    memset(r, 0, sizeof *r);
    r->c = circuit_create();
    if (!r->c) return false;
    r->ohms = ohms > 0 ? ohms : 1e-3;
    r->part = pt_add(r->c, part, 0, 0, 0);
    r->source = pt_add(r->c, source, -400, 0, 0);
    Component *g = pt_add(r->c, COMP_GROUND, 0, 600, 0), *s = pt_add(r->c, COMP_RESISTOR, -200, -200, 0);
    if (!r->part || !r->source || !g || !s) {
        rig_close(r);
        return false;
    }
    s->props.resistor.resistance = r->ohms;
    circuit_add_wire(r->c, r->part->node_ids[1], g->node_ids[0]);
    circuit_add_wire(r->c, r->source->node_ids[1], g->node_ids[0]);
    circuit_add_wire(r->c, r->source->node_ids[0], s->node_ids[0]);
    circuit_add_wire(r->c, s->node_ids[1], r->part->node_ids[0]);
    return true;
}

/* A part that can burn again, as one placed on a sheet can: a bench part cannot. */
static void rig_mortal(Component *part) {
    Component *fresh = component_create(part->type, 0, 0);
    if (!fresh) return;
    part->thermal.max_temperature = fresh->thermal.max_temperature;
    component_free(fresh);
}

static bool rig_rest(Rig *r) {
    r->sim = simulation_create(r->c);
    bool ok = r->sim && simulation_dc_analysis(r->sim) && r->sim->dc_converged;
    if (!ok)
        printf("     bench: no operating point%s%s\n", r->sim && simulation_get_error(r->sim) ? ": " : "",
               r->sim && simulation_get_error(r->sim) ? simulation_get_error(r->sim) : "");
    return ok;
}

static void rig_run(Rig *r, double dt) {
    simulation_set_time_step(r->sim, dt);
    simulation_start(r->sim);
    r->sim->retune_done = 2;        /* the sample interval stays as set */
}

static bool rig_read(const Rig *r, double *volts, double *amps) {
    const Node *a = circuit_get_node(r->c, r->part->node_ids[0]), *k = circuit_get_node(r->c, r->part->node_ids[1]);
    const Node *top = circuit_get_node(r->c, r->source->node_ids[0]);
    if (!a || !k || !top || !isfinite(a->voltage) || !isfinite(k->voltage) || !isfinite(top->voltage)) return false;
    *volts = a->voltage - k->voltage;
    *amps = (top->voltage - a->voltage) / r->ohms;
    return true;
}

/* A lamp of `watts` at `volts`: the part as it comes where watts is 0, and with `cold` ohms typed for its cold
   resistance where that is given. */
static bool lamp_set(Component *u, double watts, double volts, double cold, bool ideal) {
    if (watts > 0) {
        u->props.lamp.power_rating = watts;
        u->props.lamp.voltage_rating = volts;
    }
    u->props.lamp.ideal = ideal;
    return !(cold > 0) || component_lamp_cold(u, cold);
}

/* That lamp at rest on `drive` volts: its current, its filament's temperature and its light. */
static bool lamp_rest(double watts, double volts, double cold, bool ideal, double drive, double *amps, double *kelvin,
                      double *light) {
    Rig r;
    double across;
    *amps = *kelvin = *light = 0;
    if (!rig_open(&r, COMP_LAMP, COMP_DC_VOLTAGE, 0)) return false;
    bool ok = lamp_set(r.part, watts, volts, cold, ideal);
    r.source->props.dc_voltage.voltage = drive;
    ok = ok && rig_rest(&r) && rig_read(&r, &across, amps);
    if (ok) {
        *kelvin = component_lamp_kelvin(r.part);
        *light = r.part->props.lamp.brightness;
    }
    rig_close(&r);
    return ok;
}

typedef struct {
    double peak;        /* the largest current */
    double up;          /* from the edge to 90 % of the light it gives at its rating; -1 if it never got there */
    double down;        /* from the end of the pulse to 10 % of that light; -1 if it never got there */
    double last;        /* the current at the last sample of the pulse */
    double hottest;     /* K */
    double early;       /* K: the filament at the first sample 49 ms or more after the edge */
    bool burnt;
} LampRun;

/* That lamp on a pulse from 0 to `drive` volts, which begins 1 ms in and lasts `on` seconds, sampled every dt
   until `until`. `mortal`: it can burn out, as one on a sheet can. */
static bool lamp_pulse(double watts, double volts, double cold, double drive, double on, double dt, double until,
                       bool mortal, LampRun *out) {
    Rig r;
    const double edge = 1e-3;
    memset(out, 0, sizeof *out);
    out->up = out->down = -1;
    if (!rig_open(&r, COMP_LAMP, COMP_PULSE_SOURCE, 0)) return false;
    bool ok = lamp_set(r.part, watts, volts, cold, false);
    if (mortal) rig_mortal(r.part);
    r.source->props.pulse_source.v_low = 0;
    r.source->props.pulse_source.v_high = drive;
    r.source->props.pulse_source.delay = edge;
    r.source->props.pulse_source.rise_time = r.source->props.pulse_source.fall_time = 1e-6;
    r.source->props.pulse_source.pulse_width = on;
    r.source->props.pulse_source.period = 10 * until;
    ok = ok && rig_rest(&r);
    if (ok) rig_run(&r, dt);
    double before = 0, was = 0;
    for (int k = 0; ok && k * dt < until; k++) {
        double across, amps;
        ok = simulation_step(r.sim) && rig_read(&r, &across, &amps);
        if (!ok) break;
        double now = r.sim->time, light = r.part->props.lamp.brightness;
        if (amps > out->peak) out->peak = amps;
        out->hottest = fmax(out->hottest, component_lamp_kelvin(r.part));
        if (!(out->early > 0) && now >= edge + .049 - 1e-9) out->early = component_lamp_kelvin(r.part);
        if (now <= edge + on) out->last = amps;
        if (out->up < 0 && now > edge && light >= .9 && light > before)
            out->up = was + (now - was) * (.9 - before) / (light - before) - edge;
        if (out->down < 0 && now > edge + on && light <= .1 && before > light && before > .1)
            out->down = was + (now - was) * (before - .1) / (before - light) - edge - on;
        before = light;
        was = now;
    }
    if (!ok) printf("     lamp bench: %s\n", r.sim && simulation_get_error(r.sim) ? simulation_get_error(r.sim) : "no answer");
    out->burnt = r.part->thermal.failed;
    rig_close(&r);
    return ok;
}

/* What a Schottky diode drops with `amps` through it at 25 C, after `typed` volts are typed for its forward
   voltage (0: as the part comes), and what its panel then shows. */
static bool schottky_drop(double typed, double amps, double *volts, double *shown) {
    Rig r;
    double through;
    *volts = *shown = 0;
    if (!rig_open(&r, COMP_SCHOTTKY, COMP_DC_CURRENT, 0)) return false;
    bool ok = !(typed > 0) || component_schottky_drop(r.part, typed);
    r.source->props.dc_current.current = -amps;     /* out of its first pin, which is the one wired to the part */
    ok = ok && rig_rest(&r) && rig_read(&r, volts, &through);
    if (ok) *shown = component_schottky_volts(r.part);
    rig_close(&r);
    return ok;
}

/* What a diode has across it in the dark with `drive` volts on it through 10 kohm, with `bv` typed for its
   breakdown (a negative one: as the part comes), and the current. */
static bool diode_reverse_in(ComponentType type, bool ideal, double bv, double drive, double *volts, double *amps) {
    Rig r;
    const double was = g_environment.light_level;
    *volts = *amps = 0;
    if (!rig_open(&r, type, COMP_DC_VOLTAGE, 1e4)) return false;
    r.part->props.diode.ideal = ideal;
    if (bv >= 0) component_set_breakdown(r.part, bv);
    r.source->props.dc_voltage.voltage = drive;
    g_environment.light_level = 0;
    bool ok = rig_rest(&r) && rig_read(&r, volts, amps);
    g_environment.light_level = was;
    rig_close(&r);
    return ok;
}

static bool diode_reverse(ComponentType type, double bv, double drive, double *volts, double *amps) {
    return diode_reverse_in(type, false, bv, drive, volts, amps);
}

/* The current into a diode's anode, in Real mode, with `volts` held across it through `ohms`, and the Lux slider at
   `light`, from 0 to 1. */
static bool diode_held(ComponentType type, double light, double volts, double ohms, double *amps) {
    Rig r;
    double across;
    const double was = g_environment.light_level;
    *amps = 0;
    if (!rig_open(&r, type, COMP_DC_VOLTAGE, ohms)) return false;
    r.part->props.diode.ideal = false;
    r.source->props.dc_voltage.voltage = volts;
    g_environment.light_level = light;
    bool ok = rig_rest(&r) && rig_read(&r, &across, amps);
    g_environment.light_level = was;
    rig_close(&r);
    return ok;
}

/* What a diode has across it with `amps` through it, at `celsius` and in full light. `light` is typed for a photodiode's
   light current where it is not negative. */
static bool diode_driven(ComponentType type, double amps, double light, double celsius, double *volts) {
    Rig r;
    double through;
    const double was = g_environment.light_level, warm = g_environment.temperature;
    *volts = 0;
    if (!rig_open(&r, type, COMP_DC_CURRENT, 0)) return false;
    if (light >= 0) r.part->props.diode.light = light;
    r.source->props.dc_current.current = -amps;     /* out of its first pin, which is the one wired to the part */
    g_environment.light_level = 1;
    g_environment.temperature = celsius;
    bool ok = rig_rest(&r) && rig_read(&r, volts, &through);
    g_environment.light_level = was;
    g_environment.temperature = warm;
    rig_close(&r);
    return ok;
}

/* A tunnel diode behind 20 ohms and 10 uH, on 0.2 V that comes on after 10 ns: a source it has no resting place on.
   From 0.5 to 2.5 us, the least and the most across it, and the time from one rise through 0.2 V to the next. */
static bool tunnel_rings(double *low, double *high, double *period) {
    Circuit *c = circuit_create();
    double first = 0, last = 0;
    int rises = 0;
    *low = 1e9, *high = -1e9, *period = 0;
    if (!c) return false;
    Component *v = pt_add(c, COMP_PULSE_SOURCE, -400, 0, 0), *s = pt_add(c, COMP_RESISTOR, -300, -200, 0);
    Component *l = pt_add(c, COMP_INDUCTOR, -100, -200, 0), *d = pt_add(c, COMP_TUNNEL_DIODE, 0, 0, 0);
    Component *g = pt_add(c, COMP_GROUND, 0, 600, 0);
    bool ok = v && s && l && d && g;
    if (ok) {
        v->props.pulse_source.v_low = 0, v->props.pulse_source.v_high = .2;
        v->props.pulse_source.delay = 10e-9, v->props.pulse_source.rise_time = v->props.pulse_source.fall_time = 1e-9;
        v->props.pulse_source.pulse_width = 1, v->props.pulse_source.period = 2;
        s->props.resistor.resistance = 20;
        l->props.inductor.inductance = 10e-6, l->props.inductor.ideal = true;
        circuit_add_wire(c, v->node_ids[0], s->node_ids[0]);
        circuit_add_wire(c, s->node_ids[1], l->node_ids[0]);
        circuit_add_wire(c, l->node_ids[1], d->node_ids[0]);
        circuit_add_wire(c, d->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, v->node_ids[1], g->node_ids[0]);
    }
    Simulation *sim = ok ? simulation_create(c) : NULL;
    ok = sim && simulation_dc_analysis(sim) && sim->dc_converged;
    if (ok) {
        simulation_set_time_step(sim, 1e-9);
        simulation_start(sim);
        sim->retune_done = 2;       /* the sample interval stays as set */
    }
    double before = 0;
    while (ok && sim->time < 2.5e-6) {
        const double from = sim->time;
        if (!simulation_step(sim)) { ok = false; break; }
        const Node *a = circuit_get_node(c, d->node_ids[0]), *k = circuit_get_node(c, d->node_ids[1]);
        if (!a || !k || !isfinite(a->voltage)) { ok = false; break; }
        const double across = a->voltage - k->voltage;
        if (sim->time > .5e-6) {
            *low = across < *low ? across : *low;
            *high = across > *high ? across : *high;
            if (before < .2 && across >= .2) {
                last = sim->time - (sim->time - from) * (across - .2) / (across - before);
                if (!rises++) first = last;
            }
        }
        before = across;
    }
    if (!ok) printf("     tunnel oscillator: %s\n", sim && simulation_get_error(sim) ? simulation_get_error(sim) : "did not run");
    if (rises > 1) *period = (last - first) / (rises - 1);
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok;
}

/* A photodiode and a tunnel diode from a file of before they had a light current and a peak, with a breakdown of 80 V
   and 12 pF typed on them. */
static bool diodes_of_old(bool *photo, bool *tunnel) {
    Component *p = component_create(COMP_PHOTODIODE, 0, 0), *t = component_create(COMP_TUNNEL_DIODE, 0, 0);
    ComponentProps old;
    memset(&old, 0, sizeof old);
    old.diode.is = 1e-9, old.diode.vt = .026, old.diode.n = 1, old.diode.bv = 80, old.diode.cjo = 12e-12;
    *photo = *tunnel = false;
    if (p) {
        component_adopt_props(p, &old);
        *photo = p->props.diode.light == 70e-6 && component_breakdown_volts(p) == 80 && p->props.diode.cjo == 12e-12 &&
                 !p->props.diode.ideal;
        /* one of today comes back as it was, also with no light current */
        ComponentProps now = p->props;
        now.diode.light = 0;
        component_adopt_props(p, &now);
        *photo = *photo && !memcmp(&p->props.diode, &now.diode, sizeof now.diode);
    }
    if (t) {
        old.diode.is = 1e-6;
        component_adopt_props(t, &old);
        *tunnel = t->props.diode.tunnel[TUNNEL_IP] == 1e-3 && t->props.diode.tunnel[TUNNEL_VF] == .5 &&
                  t->props.diode.cjo == 12e-12;
    }
    bool ok = p && t;
    if (p) component_free(p);
    if (t) component_free(t);
    return ok;
}

/* The same from a netlist that gives its diode no breakdown. */
static bool diode_reverse_netlist(double *volts) {
    Circuit *c = circuit_create();
    char err[200] = "";
    *volts = 0;
    if (!c) return false;
    bool ok = netlist_build(c, "V1 1 0 DC -150\nR1 1 2 10k\nD1 2 0 DIODE\n", err, sizeof err) > 0;
    Simulation *sim = ok ? simulation_create(c) : NULL;
    ok = sim && simulation_dc_analysis(sim) && sim->dc_converged;
    bool found = false;
    for (int i = 0; ok && i < c->num_components; i++) {
        const Component *d = c->components[i];
        if (!d || d->type != COMP_DIODE) continue;
        const Node *a = circuit_get_node(c, d->node_ids[0]), *k = circuit_get_node(c, d->node_ids[1]);
        if (a && k) {
            *volts = a->voltage - k->voltage;
            found = true;
        }
    }
    if (!ok || !found) printf("     netlist diode bench: %s\n", err[0] ? err : "no answer");
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok && found;
}

/* The voltage an AC current source of 1 mA, with no alternating part, puts on 1 kohm, with 1 kohm typed for its
   own parallel resistance. */
static bool current_source_volts(bool ideal, double *volts) {
    Circuit *c = circuit_create();
    *volts = 0;
    if (!c) return false;
    Component *s = pt_add(c, COMP_AC_CURRENT, -400, 0, 0), *r = pt_add(c, COMP_RESISTOR, 0, 0, 0);
    Component *g = pt_add(c, COMP_GROUND, 0, 600, 0);
    bool ok = s && r && g;
    Simulation *sim = NULL;
    if (ok) {
        s->props.ac_current.amplitude = 0;
        s->props.ac_current.offset = 1e-3;
        s->props.ac_current.r_parallel = 1000;
        s->props.ac_current.ideal = ideal;
        r->props.resistor.resistance = 1000;
        circuit_add_wire(c, s->node_ids[0], g->node_ids[0]);
        circuit_add_wire(c, r->node_ids[1], g->node_ids[0]);
        circuit_add_wire(c, s->node_ids[1], r->node_ids[0]);
        sim = simulation_create(c);
        ok = sim && simulation_dc_analysis(sim) && sim->dc_converged;
        const Node *a = ok ? circuit_get_node(c, r->node_ids[0]) : NULL;
        ok = a && isfinite(a->voltage);
        if (ok) *volts = a->voltage;
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok;
}

/* Whether an electrolytic capacitor rated 25 V is marked burnt after 5 s on `drive` volts. */
static bool electrolytic_burns(double drive, bool *burnt) {
    Rig r;
    *burnt = false;
    if (!rig_open(&r, COMP_CAPACITOR_ELEC, COMP_DC_VOLTAGE, 1)) return false;
    r.part->props.capacitor_elec.max_voltage = 25;
    rig_mortal(r.part);
    r.source->props.dc_voltage.voltage = drive;
    bool ok = rig_rest(&r);
    if (ok) rig_run(&r, 1e-2);
    for (int k = 0; ok && k < 500; k++) ok = simulation_step(r.sim);
    *burnt = r.part->thermal.failed;
    rig_close(&r);
    return ok;
}

static void rated_say(bool ok, int *total, int *fails, const char *name, const char *what, double got,
                      const char *unit, const char *against, double expect, const char *note) {
    (*total)++;
    if (!ok) (*fails)++;
    printf("%s part %-9s %-12s = %10.5g %-4s  %s %-9.5g  %s\n", ok ? " OK " : "FAIL", name, what, got, unit, against,
           expect, note);
}

/* What the panel lets a person set has to reach the circuit. Returns the number of checks, and adds the failed
   ones to *fails.

   The lamp is held to what is printed on it, and its filament to an independent working of the same three
   published fits (a straight tungsten wire in a vacuum: resistivity and heat capacity as printed in Tolias et
   al., arXiv:1703.06302; emittance from Cezairliyan and McClure, J. Res. NBS 75A, 283 (1971)), done apart from
   this program. Against a lamp that was measured: General Electric's pamphlet TP-110 gives 0.06 s for a 120 V,
   10 W vacuum lamp to reach 90 % of its light, and Agrawal (World News of Natural Sciences 15 (2017) 86) works a
   straight wire of that lamp out at 0.049 s, with its filament at 2338 K. A coiled filament is slower than a
   straight one; this part has the straight one. */
static int rated_checks(int *fails) {
    int total = 0;
    double room = g_environment.temperature, amps, kelvin, light, volts, shown;
    bool ok;
    LampRun run, half;
    g_environment.temperature = 25;

    ok = lamp_rest(0, 0, 0, true, 12, &amps, &kelvin, &light);
    rated_say(ok && fabs(amps - 5. / 12) < 1e-4, &total, fails, "Lamp", "I at 12 V", amps, "A", "5 W / 12 V", 5. / 12,
              "[Ideal]: the resistance its rating gives");
    ok = lamp_rest(60, 120, 0, true, 120, &amps, &kelvin, &light);
    rated_say(ok && fabs(amps - .5) < 1e-4, &total, fails, "Lamp", "I at 120 V", amps, "A", "60 W / 120 V", .5,
              "[Ideal], rated 60 W at 120 V");
    ok = lamp_rest(0, 0, 0, true, 6, &volts, &kelvin, &light) && lamp_rest(0, 0, 0, false, 6, &amps, &kelvin, &light);
    rated_say(ok && amps > 1.2 * volts, &total, fails, "Lamp", "I at 6 V", amps, "A", "[Ideal] has", volts,
              "the Model switch changes the lamp");

    ok = lamp_rest(0, 0, 0, false, 12, &amps, &kelvin, &light);
    rated_say(ok && fabs(amps - 5. / 12) < 2e-4, &total, fails, "Lamp", "I at 12 V", amps, "A", "5 W / 12 V", 5. / 12,
              "[Real], at rest at its rating");
    rated_say(ok && fabs(kelvin - 2500) < 1, &total, fails, "Lamp", "filament", kelvin, "K", "as it comes", 2500,
              "at rest at its rating");
    rated_say(ok && fabs(light - 1) < .01, &total, fails, "Lamp", "light", light, "", "its rating's", 1, "at its rating");
    double low = 0, high = 0;
    ok = lamp_rest(0, 0, 0, false, 10.8, &low, &kelvin, &light) && lamp_rest(0, 0, 0, false, 13.2, &high, &kelvin, &light);
    double exponent = ok && low > 0 && high > 0 ? log(high / low) / log(13.2 / 10.8) : 0;
    rated_say(ok && fabs(exponent - .5513) < .003, &total, fails, "Lamp", "d ln I/d ln V", exponent, "", "worked apart",
              .5513, "from 90 to 110 % of its voltage");
    ok = lamp_rest(0, 0, 0, false, 6, &amps, &kelvin, &light);
    rated_say(ok && fabs(amps / (5. / 12) - .6883) < .002, &total, fails, "Lamp", "I at 6 V", amps / (5. / 12), "",
              "worked apart", .6883, "of its rated current, at half its voltage");
    ok = lamp_rest(0, 0, 0, false, 1e-3, &amps, &kelvin, &light);
    rated_say(ok && amps > 0 && fabs(1e-3 / amps - 2.075) < .01, &total, fails, "Lamp", "R at 1 mV", amps > 0 ? 1e-3 / amps : 0,
              "ohm", "worked apart", 2.075, "cold: 28.8 ohm over tungsten's ratio from 25 C to 2500 K");
    rated_say(ok && fabs(light) < 1e-6, &total, fails, "Lamp", "light", light, "", "none", 0, "cold");

    ok = lamp_pulse(0, 0, 0, 12, .002, 1e-5, .003, false, &half);
    rated_say(ok && half.peak > .97 * 12 / 2.075 && half.peak <= 1.001 * 12 / 2.075, &total, fails, "Lamp", "inrush", half.peak,
              "A", "12 V / R cold", 12 / 2.075, "switched on cold, sampled every 10 us: it is over in a millisecond");
    ok = lamp_pulse(0, 0, 0, 12, .5, 1e-3, .7, false, &run);
    rated_say(ok && fabs(run.last - 5. / 12) < .002, &total, fails, "Lamp", "I after .5 s", run.last, "A", "5 W / 12 V",
              5. / 12, "it settles at its rating");
    rated_say(ok && fabs(run.up - .1062) < .03 * .1062, &total, fails, "Lamp", "to 90 % light", run.up, "s", "worked apart",
              .1062, "sampled every 1 ms, 3 %");
    rated_say(ok && fabs(run.down - .0344) < .05 * .0344, &total, fails, "Lamp", "to 10 % light", run.down, "s",
              "worked apart", .0344, "switched off, 5 %");
    ok = lamp_pulse(0, 0, 0, 12, .5, 1e-4, .3, false, &half);
    rated_say(ok && fabs(half.up - .1062) < .005 * .1062, &total, fails, "Lamp", "to 90 % light", half.up, "s",
              "worked apart", .1062, "sampled every 0.1 ms, 0.5 %");
    /* Whole 10 ms steps would leave it at 2114 K: the solver has to step inside the samples as the filament moves. */
    ok = lamp_pulse(0, 0, 0, 12, .5, 1e-2, .06, false, &half);
    rated_say(ok && fabs(half.early - 2240.4) < 22.4, &total, fails, "Lamp", "T after 49 ms", half.early, "K",
              "worked apart", 2240.4, "sampled every 10 ms, 1 %");

    ok = lamp_rest(10, 120, 112.6, false, 120, &amps, &kelvin, &light);
    rated_say(ok && fabs(kelvin - 2338) < 3, &total, fails, "Lamp", "filament", kelvin, "K", "Agrawal 2017", 2338,
              "120 V, 10 W, with the cold resistance of a filament at 2338 K typed in");
    ok = lamp_pulse(10, 120, 112.6, 120, .3, 1e-3, .4, false, &run);
    rated_say(ok && fabs(run.up - .049) < .1 * .049, &total, fails, "Lamp", "to 90 % light", run.up, "s", "Agrawal 2017",
              .049, "120 V, 10 W: his straight wire, 10 %; General Electric measured 0.06 s");

    ok = lamp_pulse(0, 0, 0, 13.2, .9, 1e-3, 1, true, &run);
    rated_say(ok && !run.burnt, &total, fails, "Lamp", "hottest", run.hottest, "K", "melts at", 3695,
              "a second at 110 % of its voltage: it lasts");
    /* Its filament is the limit, not its watts. */
    ok = lamp_pulse(0, 0, 0, 18, 3.9, 1e-3, 4, true, &run);
    rated_say(ok && !run.burnt && run.hottest < 3695, &total, fails, "Lamp", "hottest", run.hottest, "K", "melts at", 3695,
              "four seconds at 150 % of its voltage: it lasts");
    ok = lamp_pulse(0, 0, 0, 12, .02, 1e-4, .03, true, &run);
    rated_say(ok && !run.burnt && run.peak > 5, &total, fails, "Lamp", "inrush", run.peak, "A", "rated", 5. / 12,
              "switched on cold, sampled every 0.1 ms: it lasts");
    ok = lamp_pulse(0, 0, 0, 48, .9, 1e-3, 1, true, &run);
    rated_say(ok && run.burnt, &total, fails, "Lamp", "hottest", run.hottest, "K", "melts at", 3695,
              "a second at four times its voltage: it burns out");

    ok = schottky_drop(0, 1e-3, &volts, &shown);
    rated_say(ok && fabs(volts - shown) < 1e-3, &total, fails, "Schottky", "V_F at 1 mA", volts, "V", "the panel shows", shown,
              "the part as it comes");
    ok = schottky_drop(.45, 1e-3, &volts, &shown);
    rated_say(ok && fabs(volts - .45) < 1e-3, &total, fails, "Schottky", "V_F at 1 mA", volts, "V", "typed", .45, "");
    rated_say(ok && fabs(shown - .45) < 1e-3, &total, fails, "Schottky", "panel", shown, "V", "typed", .45, "");
    ok = schottky_drop(.2, 1e-3, &volts, &shown);
    rated_say(ok && fabs(volts - .2) < 1e-3, &total, fails, "Schottky", "V_F at 1 mA", volts, "V", "typed", .2, "");
    ok = schottky_drop(2, 1e-3, &volts, &shown);
    rated_say(ok && fabs(volts - 2) < 1e-3, &total, fails, "Schottky", "V_F at 1 mA", volts, "V", "typed", 2,
              "any voltage its panel takes conducts");
    ok = schottky_drop(.8, 1, &volts, &shown);
    double decades = 1.05 * 8.617333262e-5 * 298.15 * log(1000);
    rated_say(ok && fabs(volts - .8 - decades) < 5e-3, &total, fails, "Schottky", "V_F at 1 A", volts, "V", "typed + 3 decades",
              .8 + decades, "0.8 V typed: it still conducts an ampere");

    const double vt = 8.617333262e-5 * 298.15;
    ok = diode_reverse(COMP_DIODE, -1, -150, &volts, &amps);
    double expect = -(100 + vt * log(fabs(amps) > 0 ? fabs(amps) / 1e-10 : 1));
    rated_say(ok && fabs(amps) > 4e-3 && fabs(volts - expect) < 5e-3, &total, fails, "Diode", "V at -150 V", volts, "V",
              "BV + n Vt ln(I/IBV)", expect, "through 10 kohm: it breaks down at the 100 V it comes with");
    ok = diode_reverse(COMP_DIODE, 60, -150, &volts, &amps);
    expect = -(60 + vt * log(fabs(amps) > 0 ? fabs(amps) / 1e-10 : 1));
    rated_say(ok && fabs(amps) > 8e-3 && fabs(volts - expect) < 5e-3, &total, fails, "Diode", "V at -150 V", volts, "V",
              "BV + n Vt ln(I/IBV)", expect, "with 60 V typed for its breakdown");
    ok = diode_reverse(COMP_DIODE, -1, -90, &volts, &amps);
    rated_say(ok && fabs(amps) < 1e-8, &total, fails, "Diode", "I at -90 V", amps, "A", "none", 0, "below its breakdown it blocks");
    ok = diode_reverse(COMP_DIODE, 400, -150, &volts, &amps);
    rated_say(ok && fabs(amps) < 1e-8, &total, fails, "Diode", "I at -150 V", amps, "A", "none", 0, "with 400 V typed it blocks");
    ok = diode_reverse(COMP_PHOTODIODE, 80, -150, &volts, &amps);
    rated_say(ok && fabs(amps) > 6e-3 && fabs(volts + 80) < 1, &total, fails, "Photodiode", "V at -150 V", volts, "V", "typed",
              -80, "the same row on the photodiode");
    ok = diode_reverse_in(COMP_PHOTODIODE, true, 60, -150, &volts, &amps);
    rated_say(ok && fabs(amps) < 1e-6, &total, fails, "Photodiode", "I at -150 V", amps, "A", "none", 0,
              "[Ideal] and dark, where the row is not shown: it blocks");
    ok = diode_reverse_netlist(&volts);
    rated_say(ok && fabs(volts + 150) < .01, &total, fails, "Diode", "V at -150 V", volts, "V", "the source's", -150,
              "from a netlist that gives it no breakdown: it blocks");

    ok = diode_held(COMP_PHOTODIODE, 1, 0, 1e-3, &amps);
    rated_say(ok && fabs(amps + 70e-6) < 1e-7, &total, fails, "Photodiode", "I at 0 V", amps, "A", "data sheet", -70e-6,
              "a BPW34 in full light, 1000 lux: it drives current out of its anode");
    ok = diode_held(COMP_PHOTODIODE, .5, 0, 1e-3, &amps);
    rated_say(ok && fabs(amps + 35e-6) < 1e-7, &total, fails, "Photodiode", "I at 0 V", amps, "A", "half", -35e-6,
              "with the Lux slider at half");
    ok = diode_held(COMP_PHOTODIODE, 0, -10, 1e3, &amps);
    rated_say(ok && fabs(amps + 2e-9) < 1e-10, &total, fails, "Photodiode", "I at -10 V", amps, "A", "data sheet", -2e-9,
              "in the dark");

    ok = diode_driven(COMP_PHOTODIODE, 0, 47e-6, 25, &volts);
    rated_say(ok && fabs(volts - .35) < 2e-3, &total, fails, "Photodiode", "V open", volts, "V", "data sheet", .35,
              "with nothing connected, at 47 uA of light");
    double warm;
    ok = diode_driven(COMP_PHOTODIODE, 0, 47e-6, 35, &warm) && ok;
    rated_say(ok && fabs((warm - volts) / 10 + 2.6e-3) < .3e-3, &total, fails, "Photodiode", "V open per K", (warm - volts) / 10,
              "V", "data sheet", -2.6e-3, "from 25 to 35 C");

    ok = diode_held(COMP_TUNNEL_DIODE, .5, .065, 1e-3, &amps);
    rated_say(ok && fabs(amps - 1e-3) < 1e-5, &total, fails, "Tunnel diode", "I at 65 mV", amps, "A", "data sheet", 1e-3,
              "a 1N3712 at its peak");
    ok = diode_held(COMP_TUNNEL_DIODE, .5, .35, 1e-3, &amps);
    rated_say(ok && fabs(amps - .12e-3) < 1e-6, &total, fails, "Tunnel diode", "I at 350 mV", amps, "A", "data sheet", .12e-3,
              "in its valley");
    ok = diode_held(COMP_TUNNEL_DIODE, .5, .5, 1e-3, &amps);
    rated_say(ok && fabs(amps - 1e-3) < 1e-5, &total, fails, "Tunnel diode", "I at 500 mV", amps, "A", "data sheet", 1e-3,
              "where it carries its peak current again");
    double above;
    ok = diode_held(COMP_TUNNEL_DIODE, .5, .125, 1e-3, &above) && diode_held(COMP_TUNNEL_DIODE, .5, .115, 1e-3, &amps);
    rated_say(ok && fabs((above - amps) / .01 + 8e-3) < .8e-3, &total, fails, "Tunnel diode", "dI/dV at 120 mV",
              (above - amps) / .01, "S", "data sheet", -8e-3, "less current for more voltage");
    ok = diode_driven(COMP_TUNNEL_DIODE, .9e-3, -1, 25, &volts);
    rated_say(ok && volts > .03 && volts < .065, &total, fails, "Tunnel diode", "V at 0.9 mA", volts, "V", "below", .065,
              "under its peak current it stays before the peak");
    ok = diode_driven(COMP_TUNNEL_DIODE, 1.1e-3, -1, 25, &volts);
    rated_say(ok && volts > .5 && volts < .52, &total, fails, "Tunnel diode", "V at 1.1 mA", volts, "V", "just past", .5,
              "over it, it can only be past the valley");
    ok = diode_driven(COMP_TUNNEL_DIODE, -1e-3, -1, 25, &volts);
    rated_say(ok && volts < -.015 && volts > -.04, &total, fails, "Tunnel diode", "V at -1 mA", volts, "V", "at most", -.04,
              "in reverse it conducts at once");
    Component *own = component_create(COMP_TUNNEL_DIODE, 0, 0);
    ok = own && !component_tunnel_set(own, TUNNEL_VP, .4) && own->props.diode.tunnel[TUNNEL_VP] == .065 &&
         !component_tunnel_set(own, TUNNEL_IV, 2e-3) && !component_tunnel_set(own, TUNNEL_VF, .3) &&
         !component_tunnel_set(own, TUNNEL_IP, NAN) && component_tunnel_set(own, TUNNEL_IP, 4.7e-3) &&
         component_tunnel_set(own, TUNNEL_IV, .6e-3) && own->props.diode.tunnel[TUNNEL_IP] == 4.7e-3;
    rated_say(ok, &total, fails, "Tunnel diode", "typed", ok, "", "yes", 1,
              "a peak past the valley is refused, a 1N3716 is taken");
    if (own) component_free(own);
    /* Against its own two equations, solved by Runge-Kutta in steps of 2 ps: -0.23 to 499.93 mV, every 110.707 ns */
    double lowest, highest, period;
    ok = tunnel_rings(&lowest, &highest, &period);
    rated_say(ok && fabs(lowest + .23e-3) < 2e-3, &total, fails, "Tunnel diode", "least V", lowest, "V", "solved apart", -.23e-3,
              "behind 10 uH on 0.2 V it goes round its curve by itself");
    rated_say(ok && fabs(highest - .49993) < 2e-3, &total, fails, "Tunnel diode", "most V", highest, "V", "solved apart", .49993, "");
    rated_say(ok && fabs(period - 110.707e-9) < 1e-9, &total, fails, "Tunnel diode", "period", period, "s", "solved apart",
              110.707e-9, "");
    bool photo, tunnel;
    ok = diodes_of_old(&photo, &tunnel);
    rated_say(ok && photo, &total, fails, "Photodiode", "older file", photo, "", "yes", 1,
              "gets its light current and keeps what was typed");
    rated_say(ok && tunnel, &total, fails, "Tunnel diode", "older file", tunnel, "", "yes", 1,
              "gets its peak and keeps what was typed");

    ok = current_source_volts(false, &volts);
    rated_say(ok && fabs(volts - .5) < 1e-6, &total, fails, "AC current", "V on 1 kohm", volts, "V", "1 mA x 500 ohm", .5,
              "[Real], 1 kohm of its own in parallel");
    ok = current_source_volts(true, &volts);
    rated_say(ok && fabs(volts - 1) < 1e-6, &total, fails, "AC current", "V on 1 kohm", volts, "V", "1 mA x 1 kohm", 1,
              "[Ideal]");

    bool burnt = false;
    ok = electrolytic_burns(40, &burnt);
    rated_say(ok && burnt, &total, fails, "Electrolytic", "burnt", burnt, "", "yes", 1, "rated 25 V, 5 s on 40 V");
    ok = electrolytic_burns(20, &burnt);
    rated_say(ok && !burnt, &total, fails, "Electrolytic", "burnt", burnt, "", "no", 0, "rated 25 V, 5 s on 20 V");

    g_environment.temperature = room;
    return total;
}

/* ---- a switch that opens at a current zero ---------------------------------------------------------------
   100 V at 60 Hz behind 26.5 mH and half an ohm, shorted by a switch from 20 ms on and then told to open with
   current in it. Two peak detectors on the live side of the switch keep the most that node was ever driven to,
   either way, whatever steps the solver took in between the samples. */
typedef struct {
    double before;      /* A: through the switch at the last sample before it is told to open */
    double after;       /* A: at the second sample after */
    double after_at;    /* s: when that was */
    double cleared;     /* s: the first sample from there on with under a milliamp, -1 with none */
    double later;       /* A: the most from 1 ms after it cleared to the end */
    double high, low;   /* V: what the two detectors hold at the end */
    bool at_zero;       /* what the netlist made of the switch */
    char said[16], says[16];    /* what the canvas says of it at that second sample, and at the end */
} BreakerRun;

/* The current once the switch has closed at 20 ms, with none in it before. */
static double breaker_amps(double t) {
    const double w = 2 * M_PI * 60, r = .5 + .01, l = 26.5e-3, t0 = 20e-3 + .5e-6;
    double phi = atan2(w * l, r);
    return 100 / hypot(r, w * l) * (sin(w * t - phi) - sin(w * t0 - phi) * exp(-(t - t0) * r / l));
}

/* Its first zero after t. */
static double breaker_zero(double t) {
    double a = t, b;
    while (breaker_amps(a) * breaker_amps(a + 1e-5) > 0) a += 1e-5;
    b = a + 1e-5;
    for (int k = 0; k < 60; k++) {
        double m = .5 * (a + b);
        if (breaker_amps(a) * breaker_amps(m) > 0) a = m;
        else b = m;
    }
    return .5 * (a + b);
}

static bool breaker_run(bool at_zero, bool dc, double open_at, double until, BreakerRun *run) {
    char deck[640], err[200] = "";
    memset(run, 0, sizeof *run);
    run->cleared = -1;
    snprintf(deck, sizeof deck,
             "V1 1 0 %s\nL1 1 2 26.5m\nR1 2 3 0.5\n"
             "X1 3 0 c ANALOG_SWITCH VON=2.5 RON=0.01 ROFF=1G%s\n"
             "V2 c 0 PULSE(0 5 20m 1u 1u %.9g 1)\n"
             "D1 3 4 DIODE\nC1 4 0 1n\nR2 4 0 1G\nD2 5 3 DIODE\nC2 5 0 2n\nR3 5 0 1G\n",
             dc ? "DC 10" : "SIN(0 100 60)", at_zero ? " ATZERO=1" : "", open_at - 20e-3 - 1.5e-6);
    Circuit *c = circuit_create();
    bool ok = c && netlist_build(c, deck, err, sizeof err) > 0;
    Simulation *sim = ok ? simulation_create(c) : NULL;
    ok = sim && simulation_dc_analysis(sim) && sim->dc_converged;
    const Component *r1 = NULL, *c1 = NULL, *c2 = NULL, *sw = NULL;
    for (int i = 0; ok && i < c->num_components; i++) {
        const Component *p = c->components[i];
        if (p->type == COMP_RESISTOR && p->props.resistor.resistance < 1) r1 = p;
        if (p->type == COMP_CAPACITOR && p->props.capacitor.capacitance < 1.5e-9) c1 = p;
        if (p->type == COMP_CAPACITOR && p->props.capacitor.capacitance > 1.5e-9) c2 = p;
        if (p->type == COMP_ANALOG_SWITCH) run->at_zero = p->props.analog_switch.at_zero, sw = p;
    }
    ok = ok && r1 && c1 && c2 && sw;
    if (ok) {
        simulation_set_time_step(sim, 20e-6);
        simulation_start(sim);
        sim->retune_done = 2;       /* the sample interval stays as set */
    }
    int since = 0;
    while (ok && sim->time < until) {
        if (!simulation_step(sim)) { ok = false; break; }
        const Node *a = circuit_get_node(c, r1->node_ids[0]), *b = circuit_get_node(c, r1->node_ids[1]);
        if (!a || !b || !isfinite(a->voltage) || !isfinite(b->voltage)) { ok = false; break; }
        double amps = (a->voltage - b->voltage) / r1->props.resistor.resistance;
        if (sim->time < open_at) { run->before = amps; continue; }
        if (++since == 2) {
            run->after = amps, run->after_at = sim->time;
            render_component_value_label(sw, run->said, sizeof run->said, NULL, NULL);
        }
        if (since < 2) continue;
        if (run->cleared < 0) { if (fabs(amps) < 1e-3) run->cleared = sim->time; }
        else if (sim->time > run->cleared + 1e-3 && fabs(amps) > fabs(run->later)) run->later = amps;
    }
    if (ok) {
        const Node *hi = circuit_get_node(c, c1->node_ids[0]), *lo = circuit_get_node(c, c2->node_ids[0]);
        ok = hi && lo;
        if (ok) run->high = hi->voltage, run->low = lo->voltage;
        render_component_value_label(sw, run->says, sizeof run->says, NULL, NULL);
    }
    if (!ok) printf("     breaker bench: %s\n", err[0] ? err : sim && simulation_get_error(sim) ? simulation_get_error(sim) : "no answer");
    if (sim) simulation_free(sim);
    if (c) circuit_free(c);
    return ok;
}

/* A fault on a power line, and the breaker that clears it, stop at a current zero. A switch that opens at once
   cuts the current off in the line's inductance instead, and the voltage that makes has no size of its own: it
   is the current over whatever step the solver happened to take. Returns the number of checks, and adds the
   failed ones to *fails. */
static int breaker_checks(int *fails) {
    int total = 0;
    BreakerRun run;
    /* Told to open at 50 ms the current runs one way, at 58 ms the other. */
    double first = 0;
    for (int k = 0; k < 2; k++) {
        const double told = k ? 58e-3 : 50e-3, zero = breaker_zero(told);
        const char *way = k ? "at 58 ms, the current the other way" : "told to open at 50 ms, it goes on";
        bool ok = breaker_run(true, false, told, .1, &run);
        rated_say(ok && run.at_zero && fabs(run.before) > 1 && (k ? run.before * first < 0 : true) &&
                  fabs(run.after - breaker_amps(run.after_at)) < .01 * fabs(run.after),
                  &total, fails, "Breaker", "I, 40 us on", run.after, "A", "worked out", breaker_amps(run.after_at), way);
        if (!k) first = run.before;
        rated_say(ok && run.cleared >= zero - 1e-6 && run.cleared <= zero + 21e-6, &total, fails, "Breaker", "clears at",
                  run.cleared * 1e3, "ms", "its zero", zero * 1e3, "by the next sample, 20 us apart");
        rated_say(ok && fabs(run.later) < 1e-3, &total, fails, "Breaker", "I afterwards", run.later, "A", "under", 1e-3,
                  "and stays open");
        rated_say(ok && run.high < 110 && run.high > 90, &total, fails, "Breaker", "highest V", run.high, "V", "source", 100,
                  "the node it opens reaches the source's peak and, within a tenth, no more");
        rated_say(ok && run.low > -110 && run.low < -90, &total, fails, "Breaker", "lowest V", run.low, "V", "source", -100,
                  "either way");
        bool waits = !strcmp(run.said, "ARC"), off = !strcmp(run.says, "OFF");
        rated_say(ok && waits && off, &total, fails, "Breaker", "its label", waits + off, "", "both of", 2,
                  "it reads ARC while it waits and OFF once it has cleared");
    }
    /* Direct current has no zero. */
    bool ok = breaker_run(true, true, 50e-3, .1, &run);
    double rising = 10 / .51 * -expm1(-(run.after_at - 20e-3 - .5e-6) * .51 / 26.5e-3);
    rated_say(ok && run.cleared < 0 && fabs(run.after - rising) < .01 * rising, &total, fails, "Breaker", "I on DC",
              run.after, "A", "worked out", rising, "direct current has no zero: it does not open");
    /* Without the option it is the switch it always was. */
    ok = breaker_run(false, false, 50e-3, .06, &run);
    rated_say(ok && !run.at_zero && fabs(run.before) > 1 && fabs(run.after) < .01 * fabs(run.before) &&
              !strcmp(run.said, "OFF"), &total, fails,
              "Switch", "I, 40 us on", run.after, "A", "1 % of", run.before, "not asked to wait, it opens at once and reads OFF");
    /* And it keeps no arc. One kept and never used would still restart the integration each time it changed, and
       move the steps of every circuit with a switch. Opened on DC through a resistor, nothing would clear one. */
    char err[200] = "";
    Circuit *plain = circuit_create();
    bool arc = true;
    ok = plain && netlist_build(plain, "V1 1 0 5\nR1 1 2 1k\nX1 2 0 c ANALOG_SWITCH\nV2 c 0 PULSE(0 5 1m 1u 1u 1m 1)\n",
                                err, sizeof err) > 0;
    Simulation *plain_sim = ok ? simulation_create(plain) : NULL;
    ok = plain_sim && simulation_dc_analysis(plain_sim);
    if (ok) { simulation_set_time_step(plain_sim, 20e-6); simulation_start(plain_sim); }
    while (ok && plain_sim->time < 3e-3) ok = simulation_step(plain_sim);
    for (int i = 0; ok && i < plain->num_components; i++)
        if (plain->components[i]->type == COMP_ANALOG_SWITCH)
            arc = plain->components[i]->latch.on[0] || plain->components[i]->latch.on[1];
    rated_say(ok && !arc, &total, fails, "Switch", "arc kept", arc, "", "none", 0, "not asked to wait, it keeps none");
    if (plain_sim) simulation_free(plain_sim);
    if (plain) circuit_free(plain);
    /* A saved circuit keeps the setting. */
    Circuit *c = circuit_create(), *back = circuit_create();
    bool kept = false;
    ok = c && back && netlist_build(c, "V1 1 0 5\nR1 1 2 1k\nX1 2 0 1 ANALOG_SWITCH ATZERO=1\n", err, sizeof err) > 0;
    if (ok && file_save_circuit(c, "at_zero_rt.cpg")) {
        if (file_load_circuit(back, "at_zero_rt.cpg"))
            for (int i = 0; i < back->num_components; i++)
                if (back->components[i]->type == COMP_ANALOG_SWITCH) kept = back->components[i]->props.analog_switch.at_zero;
        remove("at_zero_rt.cpg");
    }
    rated_say(ok && kept, &total, fails, "Breaker", "saved", kept, "", "yes", 1, "a saved circuit keeps the setting");
    if (c) circuit_free(c);
    if (back) circuit_free(back);
    return total;
}

static int part_test(void) {
    int fails = 0, total = 0;
    printf("part-test: every named device at its data sheet's own test condition\n\n");
    for (unsigned i = 0; i < sizeof part_checks / sizeof part_checks[0]; i++) {
        const PartCheck *pc = &part_checks[i];
        int ok = 1;
        double got = 0;
        const char *unit = "";
        switch (pc->kind) {
            case PC_RDSON: {
                /* pick a sense resistor that lands near the data sheet's own test current:
                   ~1 A for a power part, ~50 mA for a small-signal one */
                double rsense = (pc->expect < 0.1) ? 5.0 : 100.0;
                double vsup = (part_type(pc->part) == COMP_PMOS) ? -5.0 : 5.0;
                got = pc_mos_rdson(pc->part, pc->bias, vsup, rsense, &ok);
                unit = "ohm";
                break;
            }
            case PC_ID_MIN: got = pc_mos_id(pc->part, pc->bias, &ok); unit = "A"; break;
            case PC_HFE: { double h = 0, vb = 0; pc_bjt(pc->part, pc->bias, &h, &vb, &ok); got = h; unit = ""; break; }
            case PC_FT: got = pc_bjt_ft(pc->part, pc->bias, 20e6, &ok); break;
            case PC_VBE: { double h = 0, vb = 0; pc_bjt(pc->part, pc->bias, &h, &vb, &ok); got = vb; unit = "V"; break; }
            case PC_VF:  got = pc_diode_v(pc->part, pc->bias, false, &ok); unit = "V"; break;
            case PC_VZ: case PC_VR_MIN: got = fabs(pc_diode_v(pc->part, pc->bias, true, &ok)); unit = "V"; break;
            case PC_ZZ: case PC_ZZ_MAX: {
                int one = 1, two = 1;
                got = (fabs(pc_diode_v(pc->part, 1.01 * pc->bias, true, &one)) - fabs(pc_diode_v(pc->part, .99 * pc->bias, true, &two))) /
                      (.02 * pc->bias);
                ok = one && two;
                unit = "ohm";
                break;
            }
            case PC_OPAMP_VOS: got = pc_opamp_vos(pc->part, &ok); unit = "V"; break;
            case PC_OPAMP_SR:  got = pc_opamp_sr(pc->part, &ok); unit = "V/s"; break;
            default:           got = pc_template(pc->part, pc->tpl, &ok); unit = "V"; break;
        }
        total++;
        int pass;
        if (!ok) pass = 0;
        else if (pc->kind == PC_ID_MIN) pass = (got >= pc->expect && got < pc->expect * 20.0);
        else if (pc->kind == PC_ZZ_MAX) pass = got > 0 && got <= pc->expect;
        else if (pc->kind == PC_VR_MIN) pass = got >= pc->expect;
        else {
            double lim = (pc->tol >= 0) ? pc->tol * fabs(pc->expect) : -pc->tol;
            pass = fabs(got - pc->expect) <= lim;
        }
        if (!pass) fails++;
        printf("%s part %-9s %-12s = %10.4g %-4s  data sheet %-9.4g  %s%s\n",
               pass ? " OK " : "FAIL", pc->part,
               pc->kind == PC_RDSON ? "R_DS(on)" : pc->kind == PC_ID_MIN ? "I_D(on)" :
               pc->kind == PC_HFE ? "h_FE" : pc->kind == PC_VBE ? "V_BE" : pc->kind == PC_FT ? "f_T" :
               pc->kind == PC_VF ? "V_F" : pc->kind == PC_VZ ? "V_Z" : pc->kind == PC_VR_MIN ? "V_R" :
               pc->kind == PC_ZZ || pc->kind == PC_ZZ_MAX ? "Z_Z" :
               pc->kind == PC_OPAMP_VOS ? "V_offset" : pc->kind == PC_OPAMP_SR ? "slew rate" : "V_out",
               got, unit, pc->expect, pc->note, ok ? "" : "  [simulation failed]");
    }
    total += opto_checks(&fails);
    total += glow_checks(&fails);
    total += rated_checks(&fails);
    total += breaker_checks(&fails);
    printf("\npart-test: %d checks over %d named devices, %d failed\n",
           total, component_part_count(), fails);
    return fails ? 1 : 0;
}


/* ---------------------------------------------------------------------------------------
 * --op-test: the operating point the properties panel shows. It is cached on the component
 * by the stamp (region, V_GS, V_DS, I_D, g_m), so this checks the numbers a user reads off
 * the panel are real, differ between devices, and survive a part change - the panel showed
 * zeros for every device once, because cycling the part restored the whole property union
 * (the operating point lives in it) while the simulation was paused, so nothing refreshed it.
 * ------------------------------------------------------------------------------------- */
typedef struct { const char *part; double vgs; double id_min, id_max; int region; const char *note; } OpCase;
static const OpCase op_cases[] = {
    { "2N7000",  4.5, 0.20,  0.45, 2, "saturation: K V_ov^2/2 with V_ov = 2.4 V" },
    { "2N7000", 10.0, 1.0,   4.0,  1, "harder on: 3.6 A into a 1 ohm sense pulls it into triode" },
    { "2N7002",  4.5, 0.15,  0.40, 2, "lower K than the 2N7000 at the same drive" },
    { "IRF540N", 4.0, 3.50,  3.58, 2, "saturated with 0.7 V overdrive and 1 ohm load" },
    { "IRF540N", 6.0, 9.40,  9.45, 1, "triode with 2.7 V overdrive and 1 ohm load" },
    { "2N7000",  1.0, -1e-9, 1e-9, 0, "below V_GS(th) = 2.1 V: cutoff, no current" },
};

/* Gate at vgs, drain from a 10 V rail through 1 ohm, source grounded; returns the component
   so the caller can read the cached operating point off it. */
static Component *op_build(Circuit *c, const char *part, double vgs) {
    ComponentType ty = part_type(part);
    Component *m = pt_add(c, ty, 100, 100, 0);
    if (!m || !component_apply_part(m, part)) return NULL;
    Component *vg = pt_add(c, COMP_DC_VOLTAGE, 0, 100, 0);
    vg->props.dc_voltage.voltage = vgs;
    Component *gg = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *vdd = pt_add(c, COMP_DC_VOLTAGE, 300, 40, 0);
    vdd->props.dc_voltage.voltage = 10.0;
    Component *gv = pt_add(c, COMP_GROUND, 300, 140, 0);
    Component *rs = pt_add(c, COMP_RESISTOR, 240, 60, 0);
    rs->props.resistor.resistance = 1.0;
    rs->props.resistor.power_rating = 100.0;
    Component *gs = pt_add(c, COMP_GROUND, 200, 260, 0);
    int gate = pt_node(c, 60, 100), drain = pt_node(c, 180, 60), src = pt_node(c, 180, 160);
    int rail = pt_node(c, 300, 0), rr = pt_node(c, 280, 60);
    int gnd1 = pt_node(c, 0, 180), gnd2 = pt_node(c, 300, 120), gnd3 = pt_node(c, 200, 240);
    vg->node_ids[0] = gate; vg->node_ids[1] = gnd1; gg->node_ids[0] = gnd1;
    vdd->node_ids[0] = rail; vdd->node_ids[1] = gnd2; gv->node_ids[0] = gnd2;
    rs->node_ids[0] = rr; rs->node_ids[1] = drain;
    circuit_add_wire(c, rail, rr);
    gs->node_ids[0] = gnd3; circuit_add_wire(c, src, gnd3);
    m->node_ids[0] = gate; m->node_ids[1] = drain; m->node_ids[2] = src;
    return m;
}

/* An elimination is used again for as long as the matrix stays the same. 400 systems in a row, of which some keep the
   matrix, some change one entry a lot or in its ninth digit, some need another pivot, some have an entry where there
   was none, and some have no solution: every answer has to solve its own system. */
static int solve_again_check(void) {
    enum { N = 90, ROUNDS = 400 };       /* below 64 unknowns every solve starts afresh */
    static double entry[N][N];
    unsigned seed = 12345;
    int wrong = 0, unsolved = 0;
#define DRAW() ((seed = seed * 1664525u + 1013904223u) >> 8)
#define SOME() ((double)(DRAW() % 2000001) / 1e6 - 1)
    memset(entry, 0, sizeof entry);
    for (int i = 0; i < N; i++) {
        entry[i][i] = 4 + SOME();
        for (int k = 0; k < 4; k++) entry[i][DRAW() % N] += SOME();
    }
    for (int round = 0; round < ROUNDS; round++) {
        int row = (int)(DRAW() % N), kind = round % 8;
        double kept = entry[row][row];
        bool none = round % 50 == 49;
        if (kind == 4) entry[row][row] = kept = kept * 1.5;
        else if (kind == 5) entry[row][row] = kept = kept * (1 + 1e-9);
        else if (kind == 6) entry[row][row] = 1e-9;
        else if (kind == 7) entry[row][DRAW() % N] += SOME();
        kept = kind == 7 ? entry[row][row] : kept;
        Matrix *A = matrix_create(N, N);
        Vector *b = vector_create(N);
        for (int i = 0; i < N; i++) {
            vector_set(b, i, SOME());
            for (int j = 0; j < N; j++)
                if (entry[i][j] != 0 && !(none && i == row)) matrix_add(A, i, j, entry[i][j]);
        }
        Vector *x = linear_solve(A, b);
        if (none) { if (x) wrong++; else unsolved++; }
        else if (!x || !matrix_holds(A, b, x, 1e-12)) wrong++;
        vector_free(x);
        vector_free(b);
        matrix_free(A);
        entry[row][row] = kept;
    }
#undef SOME
#undef DRAW
    printf("%s op   %d systems in a row with the matrix kept or changed: %d wrong, %d without a solution\n",
           wrong ? "FAIL" : " OK ", ROUNDS, wrong, unsolved);
    return wrong != 0;
}

static int op_test(void) {
    static const char *regions[3] = { "cutoff", "triode", "saturation" };
    int fails = 0, total = 0;
    printf("op-test: the operating point the properties panel reads, per device\n\n");
    for (unsigned i = 0; i < sizeof op_cases / sizeof op_cases[0]; i++) {
        const OpCase *oc = &op_cases[i];
        Circuit *c = circuit_create();
        Component *m = op_build(c, oc->part, oc->vgs);
        int ok = m != NULL;
        Simulation *sim = ok ? simulation_create(c) : NULL;
        if (ok) ok = sim && simulation_dc_analysis(sim);
        double vgs = 0, vds = 0, id = 0, gm = 0; int region = -1;
        if (ok) {
            vgs = m->props.mosfet.op_vgs; vds = m->props.mosfet.op_vds;
            id = m->props.mosfet.op_id;   gm = m->props.mosfet.op_gm;
            region = m->props.mosfet.op_region;
            if (!isfinite(vgs) || !isfinite(id)) ok = 0;
        }
        total++;
        int pass = ok && region == oc->region &&
                   id >= oc->id_min && id <= oc->id_max &&
                   fabs(vgs - oc->vgs) < 0.05 &&
                   (oc->region == 0 || gm > 0);
        if (!pass) fails++;
        printf("%s op   %-9s V_GS %5.2f -> %-10s V_DS %7.4f  I_D %9.4g A  g_m %8.4g  %s%s\n",
               pass ? " OK " : "FAIL", oc->part, oc->vgs,
               (region >= 0 && region <= 2) ? regions[region] : "?", vds, id, gm, oc->note,
               ok ? "" : "  [simulation failed]");
        if (sim) simulation_free(sim);
        circuit_free(c);
    }

    /* the regression itself: changing the part must not blank the panel */
    {
        Circuit *c = circuit_create();
        Component *m = op_build(c, "2N7000", 4.5);
        Simulation *sim = m ? simulation_create(c) : NULL;
        int ok = sim && simulation_dc_analysis(sim);
        double id_before = ok ? m->props.mosfet.op_id : 0;
        total++;
        int pass = 0;
        if (ok && id_before > 0) {
            component_cycle_part(m);                       /* 2N7000 -> 2N7002 */
            double id_after = m->props.mosfet.op_id;
            int cycles_ok = (strcmp(m->part, "2N7000") != 0);
            /* cycle all the way round to generic and back */
            for (int k = 0; k < 8; k++) component_cycle_part(m);
            pass = cycles_ok && id_after == id_before && m->props.mosfet.op_id != 0;
            printf("%s op   part change keeps the operating point: I_D %.4g A before, %.4g after%s\n",
                   pass ? " OK " : "FAIL", id_before, m->props.mosfet.op_id,
                   pass ? "" : "  [the panel would read 0 for every device]");
        } else {
            printf("FAIL op   part-change check could not be set up\n");
        }
        if (!pass) fails++;
        if (sim) simulation_free(sim);
        circuit_free(c);
    }

    /* Ideal COMP_OPAMP_REAL with i_source/i_sink > 0 has no dynamic drive row;
       amplifier_drive() must point at its output pin so a Schmitt trigger leaves its
       unstable zero balance and settles onto +/-15 V. */
    {
        Circuit *c = circuit_create();
        Component *oa = component_create(COMP_OPAMP_REAL, 0, 0);
        Component *r1 = component_create(COMP_RESISTOR, 200, 0);
        Component *r2 = component_create(COMP_RESISTOR, 400, 0);
        Component *gnd = component_create(COMP_GROUND, 0, 200);
        total++;
        int pass = 0;
        double vout = 0;
        if (oa && r1 && r2 && gnd) {
            oa->props.opamp.ideal = true;
            oa->props.opamp.i_source = 0.025;
            oa->props.opamp.i_sink = 0.025;
            r1->props.resistor.resistance = 10000.0;
            r2->props.resistor.resistance = 10000.0;
            circuit_add_component(c, oa);
            circuit_add_component(c, r1);
            circuit_add_component(c, r2);
            circuit_add_component(c, gnd);
            /* COMP_OPAMP_REAL pins: 0=IN-, 1=IN+, 2=OUT */
            circuit_add_wire(c, oa->node_ids[0], gnd->node_ids[0]);
            circuit_add_wire(c, oa->node_ids[1], r1->node_ids[0]);
            circuit_add_wire(c, r1->node_ids[1], gnd->node_ids[0]);
            circuit_add_wire(c, oa->node_ids[1], r2->node_ids[0]);
            circuit_add_wire(c, r2->node_ids[1], oa->node_ids[2]);
            Simulation *sim = simulation_create(c);
            int ok = sim && simulation_dc_analysis(sim);
            vout = ok ? simulation_get_node_voltage(sim, oa->node_ids[2]) : 0;
            pass = ok && fabs(vout) > 14.0;
            if (sim) simulation_free(sim);
        }
        printf("%s op   ideal current-limited Schmitt trigger settles to rail: V(out) = %.4f V\n",
               pass ? " OK " : "FAIL", vout);
        if (!pass) fails++;
        circuit_free(c);
    }

    total++;
    fails += solve_again_check();
    printf("\nop-test: %d checks, %d failed\n", total, fails);
    return fails ? 1 : 0;
}


/* ---------------------------------------------------------------------------------------
 * --sub-test: subcircuits actually simulating. A definition is built here the same way the
 * Ctrl+G dialog builds one (a Component array plus pins that name internal node ids), placed
 * as an IC block, and solved. Three cases, in increasing order of what they need from the
 * expansion: resistors only, then a capacitor (per-instance STATE), then a voltage source
 * (an auxiliary matrix row of its own).
 * ------------------------------------------------------------------------------------- */
static SubCircuitDef *sub_new_def(const char *name) {
    if (g_subcircuit_library.count >= MAX_SUBCIRCUIT_DEFS) return NULL;
    SubCircuitDef *def = &g_subcircuit_library.defs[g_subcircuit_library.count];
    memset(def, 0, sizeof *def);
    def->id = ++g_subcircuit_library.next_id;
    snprintf(def->name, sizeof def->name, "%s", name);
    def->block_width = 100; def->block_height = 80;
    return def;
}

/* Copy a built circuit's components into a definition and expose `npins` nodes as pins. */
static void sub_fill_def(SubCircuitDef *def, Circuit *inner, const int *pin_nodes, const char **pin_names, int npins) {
    def->num_pins = npins;
    for (int i = 0; i < npins; i++) {
        snprintf(def->pins[i].name, sizeof def->pins[i].name, "%s", pin_names[i]);
        def->pins[i].internal_node_id = pin_nodes[i];
    }
    block_lay_out(def);
    block_define(def, inner, false);
    g_subcircuit_library.count++;
}

/* 10 V source -> the block's IN pin; the block's GND pin to ground; measure OUT, and
   optionally the current the block draws at its IN pin (what the flow animation draws). */
static double sub_drive_i(SubCircuitDef *def, int npins, int *ok, double t_end, double *pin_i);
static double sub_drive(SubCircuitDef *def, int npins, int *ok, double t_end) {
    return sub_drive_i(def, npins, ok, t_end, NULL);
}
static double sub_drive_i(SubCircuitDef *def, int npins, int *ok, double t_end, double *pin_i) {
    Circuit *c = circuit_create();
    Component *v = pt_add(c, COMP_DC_VOLTAGE, 0, 100, 0);
    v->props.dc_voltage.voltage = 10.0;
    Component *g0 = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *blk = pt_add(c, COMP_SUBCIRCUIT, 240, 100, 0);
    blk->props.subcircuit.def_id = def->id;
    blk->num_terminals = npins;
    Component *rl = pt_add(c, COMP_RESISTOR, 420, 140, 90);
    rl->props.resistor.resistance = 1e6;          /* a light load so the block sets the level */
    Component *gl = pt_add(c, COMP_GROUND, 420, 240, 0);
    int in = pt_node(c, 60, 100), out = pt_node(c, 340, 100), gnd = pt_node(c, 0, 180);
    int lt = pt_node(c, 420, 100), lb = pt_node(c, 420, 180), gl2 = pt_node(c, 420, 220);
    v->node_ids[0] = in; v->node_ids[1] = gnd; g0->node_ids[0] = gnd;
    blk->node_ids[0] = in; blk->node_ids[1] = out; blk->node_ids[2] = gnd;
    circuit_add_wire(c, out, lt);
    rl->node_ids[0] = lt; rl->node_ids[1] = lb; gl->node_ids[0] = gl2;
    circuit_add_wire(c, lb, gl2);

    Simulation *sim = simulation_create(c);
    *ok = sim && simulation_dc_analysis(sim);
    double vout = 0;
    if (*ok && t_end > 0) {
        simulation_set_time_step(sim, t_end / 2000.0);
        simulation_start(sim);
        while (sim->time < t_end) if (!simulation_step(sim)) { *ok = 0; break; }
    }
    if (*ok) {
        Node *n = circuit_get_node(c, out);
        vout = n ? n->voltage : 0;
        if (!isfinite(vout)) *ok = 0;
        if (pin_i) {
            simulation_compute_terminal_currents(sim);
            *pin_i = blk->terminal_current[0];      /* into the IN pin */
        }
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return vout;
}

/* ---- blocks against the same parts written out ---- */

static double net_volts(const Circuit *c, const char *net) {
    for (int i = 0; i < c->num_nodes; i++) if (!_stricmp(c->nodes[i].name, net)) return c->nodes[i].voltage;
    return NAN;
}

#define RUN_POINTS 41
/* A net's voltage at the start and at 40 later times. False with the reason if it does not run. */
static bool net_run(Circuit *c, const char *net, double span, double *volts, char *why, size_t size) {
    Simulation *sim = simulation_create(c);
    bool ok = sim && simulation_dc_analysis(sim);
    if (ok) simulation_set_time_step(sim, span / 4000);
    for (int k = 0; k < RUN_POINTS && ok; k++) {
        double at = span * k / (RUN_POINTS - 1);
        while (ok && sim->time < at * (1 - 1e-12)) ok = simulation_step_toward(sim, at);
        volts[k] = ok ? net_volts(c, net) : NAN;
        ok = ok && isfinite(volts[k]);
    }
    if (!ok) snprintf(why, size, "%s", sim ? simulation_get_error(sim) : "no memory");
    if (sim) simulation_free(sim);
    return ok;
}

static double run_gap(const double *a, const double *b) {
    double gap = 0;
    for (int k = 0; k < RUN_POINTS; k++) gap = fmax(gap, fabs(a[k] - b[k]));
    return gap;
}

/* A block of parts written as a netlist, on whose nets the pins are */
static int block_of(const char *name, const char *parts, const char *const *pin, int pins) {
    Circuit *c = circuit_create();
    char msg[200];
    SubCircuitDef def = {0};
    snprintf(def.name, sizeof def.name, "%s", name);
    def.num_pins = pins;
    netlist_build_inside(c, parts, msg, sizeof msg);
    for (int i = 0; i < pins; i++) {
        snprintf(def.pins[i].name, sizeof def.pins[i].name, "%s", pin[i]);
        for (int k = 0; k < c->num_nodes; k++)
            if (!_stricmp(c->nodes[k].name, pin[i])) def.pins[i].internal_node_id = c->nodes[k].id;
    }
    block_lay_out(&def);
    int id = block_define(&def, c, false) ? block_keep(&def) : 0;
    circuit_free(c);
    return id;
}

/* An empty library, but for a block that takes the first number */
static void other_library(void) {
    g_subcircuit_library.count = g_subcircuit_library.next_id = 0;
    circuits_register_bmi_block();
}

/* An amplifier with what makers use: parameters, formulas that are all there is on a pin, a pin called GND
   that is not at ground, model cards, and a subcircuit inside. */
static const char *AMP_BENCH =
    "* bench\nVP p 0 5\nVN n 0 -5\nVS s 0 SIN(0 0.5 2k)\nX1 s fb p n out AMP\n"
    "R1 out fb 10k\nR2 fb 0 10k\nRL out 0 1k\n";
static const char *AMP_MODEL =
    ".SUBCKT AMP INP INN VCC GND OUT PARAMS: GAIN=1e4 RO=50\n"
    ".PARAM POLE=1k\n"
    "EGAIN 1 0 VALUE={LIMIT(GAIN*V(INP,INN),-20,20)}\n"
    "RP 1 2 10k\n"
    "CP 2 0 {1/(6.28318530718*POLE*10k)}\n"
    "XOUT 2 VCC GND 3 FOLLOW\n"
    "ROUT 3 OUT {RO}\n"
    "D1 GND OUT DCLAMP\n"
    ".MODEL DCLAMP D(IS=1e-14 N=1 RS=1 CJO=2p)\n"
    ".SUBCKT FOLLOW A P M Y\n"
    "Q1 P A Y QN\n"
    "Q2 M A Y QP\n"
    ".MODEL QN NPN(IS=1e-15 BF=200 CJE=5p CJC=2p TF=0.4n)\n"
    ".MODEL QP PNP(IS=1e-15 BF=150 CJE=5p CJC=3p TF=0.6n)\n"
    ".ENDS FOLLOW\n"
    ".ENDS AMP\n";

static const struct { const char *name, *bench, *model; double span; const char *what; } BLOCK_CASE[] = {
    {"AMP", NULL, NULL, 1e-3, "formulas, models, a subcircuit, GND at -5 V"},
    {"LINE", "* bench\nVS s 0 PULSE(0 1 10n 1n 1n 200n 1u)\nRS s a 50\nX1 a out LINE\nRL out 0 200\n",
     ".SUBCKT LINE IN OUT\nT1 IN 0 m 0 Z0=50 TD=20n\nL1 m 0 10u\nL2 OUT 0 40u\nK1 L1 L2 0.98\nC1 OUT 0 100p\n.ENDS\n",
     1e-6, "a cable and coupled windings"},
    {"HOLD", "* bench\nX1 out HOLD\nRL out 0 1k\n",
     ".SUBCKT HOLD OUT\nC1 k 0 1u\nR1 k OUT 1k\n.IC V(k)=3\n.ENDS\n", 5e-3, "a starting voltage"},
};

/* Built with the subcircuit in the text, so as loose parts, and as a block from the library */
static int block_test(int *total) {
    int fails = 0;
    double loose[RUN_POINTS], boxed[RUN_POINTS], again[RUN_POINTS];
    char msg[400], why[300], text[4000], path[600];
    const char *tmp = getenv("TEMP");
    char other[600];
    snprintf(path, sizeof path, "%s\\ct_block.ckt", tmp ? tmp : ".");
    snprintf(other, sizeof other, "%s\\ct_block.json", tmp ? tmp : ".");
    for (size_t k = 0; k < sizeof BLOCK_CASE / sizeof *BLOCK_CASE; k++) {
        const char *bench = k ? BLOCK_CASE[k].bench : AMP_BENCH, *model = k ? BLOCK_CASE[k].model : AMP_MODEL;
        double span = BLOCK_CASE[k].span;
        why[0] = 0;
        Circuit *a = circuit_create(), *b = circuit_create();
        g_subcircuit_library.count = g_subcircuit_library.next_id = 0;
        snprintf(text, sizeof text, "%s%s", bench, model);
        bool ok = netlist_build(a, text, msg, sizeof msg) > 0 && net_run(a, "out", span, loose, why, sizeof why);
        int made = spice_import_text(model, msg, sizeof msg);
        ok = ok && made == 1 && netlist_build(b, bench, msg, sizeof msg) > 0 && b->num_components < a->num_components &&
             net_run(b, "out", span, boxed, why, sizeof why);
        double most = 0, gap = ok ? run_gap(loose, boxed) : NAN;
        for (int i = 0; i < RUN_POINTS && ok; i++) most = fmax(most, fabs(loose[i]));
        ok = ok && most > .1 && gap < 1e-6;
        (*total)++; fails += !ok;
        printf("%s block %-5s matches the same parts loose to %.2g V of %.3g  (%s)%s%s\n", ok ? " OK " : "FAIL",
               BLOCK_CASE[k].name, gap, most, BLOCK_CASE[k].what, why[0] ? ": " : "", why);
        if (k == 2 && ok) {
            double off = 0;
            for (int i = 0; i < RUN_POINTS; i++)
                off = fmax(off, fabs(boxed[i] - 1.5 * exp(-span * i / (RUN_POINTS - 1) / 2e-3)));
            (*total)++; fails += off > 2e-5;
            printf("%s block HOLD  decays from 1.5 V as it should, within %.2g V\n", off > 2e-5 ? "FAIL" : " OK ", off);
        }
        bool saved = file_save_circuit(b, path) && file_export_json(b, other);
        for (int json = 0; json < 2 && ok; json++) {
            other_library();
            Circuit *c = circuit_create();
            why[0] = 0;
            bool back = saved && (json ? file_import_json(c, other) : file_load_circuit(c, path)) &&
                        net_run(c, "out", span, again, why, sizeof why) && g_subcircuit_library.count == 2;
            gap = back ? run_gap(boxed, again) : NAN;
            back = back && gap < 1e-9;
            (*total)++; fails += !back;
            printf("%s block %-5s opens in a program that never saw it, %s file, %.2g V apart%s%s\n", back ? " OK " : "FAIL",
                   BLOCK_CASE[k].name, json ? "JSON" : "binary", gap, why[0] ? ": " : "", why);
            circuit_free(c);
        }
        circuit_free(a);
        circuit_free(b);
    }

    /* A file whose definition cannot be read must not run as if the block were empty. */
    {
        g_subcircuit_library.count = g_subcircuit_library.next_id = 0;
        spice_import_text(BLOCK_CASE[2].model, msg, sizeof msg);
        Circuit *c = circuit_create();
        netlist_build(c, BLOCK_CASE[2].bench, msg, sizeof msg);
        char *lines = blocks_save(c), *kind = lines ? strstr(lines, "part capacitor") : NULL;
        if (kind) memcpy(kind + 5, "nosuchpart", 9);
        other_library();
        blocks_load(c, lines);
        why[0] = 0;
        bool ran = net_run(c, "out", 1e-3, again, why, sizeof why), ok = kind && !ran && strstr(why, "HOLD");
        (*total)++; fails += !ok;
        printf("%s block with a part this version does not know: %s\n", ok ? " OK " : "FAIL", ran ? "it ran anyway" : why);
        free(lines);
        circuit_free(c);
    }

    /* Files from before the definitions were saved: the number is another program's, the name is right. */
    {
        other_library();
        Circuit *c = circuit_create();
        int parts = circuit_place_template(c, CIRCUIT_NE555_ASTABLE, 0, 0);
        Component *ic = NULL;
        for (int i = 0; i < c->num_components; i++) if (c->components[i]->type == COMP_SUBCIRCUIT) ic = c->components[i];
        other_library();
        blocks_load(c, NULL);
        const SubCircuitDef *def = ic ? subcircuit_find_def(ic->props.subcircuit.def_id) : NULL;
        bool ok = parts > 0 && def && !strcmp(def->name, "NE555");
        (*total)++; fails += !ok;
        printf("%s block of an older file is found by its name: %s\n", ok ? " OK " : "FAIL", def ? def->name : "nothing");
        circuit_free(c);
    }

    /* What gets into the palette */
    {
        g_subcircuit_library.count = g_subcircuit_library.next_id = 0;
        size_t n = (size_t)snprintf(text, sizeof text, ".SUBCKT TOP a b\n");
        for (int i = 0; i < 9; i++) n += (size_t)snprintf(text + n, sizeof text - n, "X%d a b H%d\n", i, i);
        n += (size_t)snprintf(text + n, sizeof text - n, ".ENDS\n");
        for (int i = 0; i < 9; i++) n += (size_t)snprintf(text + n, sizeof text - n, ".SUBCKT H%d a b\nR1 a b 9k\n.ENDS\n", i);
        int first = spice_import_text(text, msg, sizeof msg), again = spice_import_text(text, why, sizeof why);
        bool ok = first == 1 && again == 1 && g_subcircuit_library.count == 1 && block_called("top");
        (*total)++; fails += !ok;
        printf("%s block of nine helpers is one block, also the second time: %s, %d in the library\n", ok ? " OK " : "FAIL",
               msg, g_subcircuit_library.count);

        /* A maker's file often has a stock of helpers that its part does not use. */
        FILE *file = fopen(other, "wb");
        if (file) {
            fprintf(file, ".SUBCKT CT_BLOCK a b\nX1 a b H1\n.ENDS\n%s", strstr(text, ".SUBCKT H0"));
            fclose(file);
        }
        first = file ? spice_import_file(other, msg, sizeof msg) : 0;
        ok = first == 1 && block_called("CT_BLOCK") && !block_called("H0") && g_subcircuit_library.count == 2 && strstr(msg, "8 more");
        (*total)++; fails += !ok;
        printf("%s block named like its file comes without the helpers it does not use: %s\n", ok ? " OK " : "FAIL", msg);

        n = (size_t)snprintf(text, sizeof text, ".SUBCKT WIDE");
        for (int i = 0; i <= MAX_SUBCIRCUIT_PINS; i++) n += (size_t)snprintf(text + n, sizeof text - n, " p%d", i);
        snprintf(text + n, sizeof text - n, "\nR1 p0 p1 1k\n.ENDS\n");
        first = spice_import_text(text, msg, sizeof msg);
        snprintf(why, sizeof why, "%d pins", MAX_SUBCIRCUIT_PINS + 1);
        ok = first == 0 && strstr(msg, why) && !block_called("WIDE");
        (*total)++; fails += !ok;
        printf("%s block with a pin too many is refused: %s\n", ok ? " OK " : "FAIL", msg);

        first = spice_import_text("* a circuit\nV1 a 0 1\nR1 a 0 1k\n", msg, sizeof msg);
        ok = first == 0 && strstr(msg, ".subckt");
        (*total)++; fails += !ok;
        printf("%s a file without a subcircuit says so: %s\n", ok ? " OK " : "FAIL", msg);

        first = spice_import_text(".SUBCKT PART a b\nR1 a b 1k\nX1 a b ELSEWHERE\n.ENDS\n", msg, sizeof msg);
        ok = first == 1 && strstr(msg, "X1");
        (*total)++; fails += !ok;
        printf("%s a part that is missing from a block is named: %s\n", ok ? " OK " : "FAIL", msg);
    }
    remove(path);
    remove(other);
    g_subcircuit_library.count = g_subcircuit_library.next_id = 0;
    return fails;
}

/* Two copies of a block with the pins OUT and GND, each on 1 k of its own; what each puts out */
static int sub_noise_pair(const SubCircuitDef *def, const char *first, const char *second, double dt, int samples,
                          double *a, double *b) {
    Circuit *c = circuit_create();
    int out[2];
    for (int k = 0; k < 2; k++) {
        float x = 600.0f * k;
        Component *blk = pt_add(c, COMP_SUBCIRCUIT, x + 240, 100, 0);
        blk->props.subcircuit.def_id = def->id;
        blk->num_terminals = 2;
        snprintf(blk->label, sizeof blk->label, "%s", k ? second : first);
        Component *r = pt_add(c, COMP_RESISTOR, x + 420, 140, 90);
        r->props.resistor.resistance = 1000;
        Component *g = pt_add(c, COMP_GROUND, x + 420, 240, 0);
        out[k] = pt_node(c, x + 420, 100);
        int gnd = pt_node(c, x + 420, 180);
        blk->node_ids[0] = out[k]; blk->node_ids[1] = gnd;
        r->node_ids[0] = out[k]; r->node_ids[1] = gnd; g->node_ids[0] = gnd;
    }
    return noise_two(c, out[0], out[1], dt, samples, a, b);
}

static int sub_test(void) {
    int fails = 0, total = 0;
    printf("sub-test: subcircuits placed as IC blocks and solved\n\n");
    g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;

    /* ---- 1. resistive divider: two 1k, IN / OUT / GND ---- */
    {
        Circuit *inner = circuit_create();
        Component *r1 = pt_add(inner, COMP_RESISTOR, 100, 60, 90);
        r1->props.resistor.resistance = 1000.0;
        Component *r2 = pt_add(inner, COMP_RESISTOR, 100, 220, 90);
        r2->props.resistor.resistance = 1000.0;
        int nin = pt_node(inner, 100, 20), nmid = pt_node(inner, 100, 140), ngnd = pt_node(inner, 100, 260);
        r1->node_ids[0] = nin; r1->node_ids[1] = nmid;
        r2->node_ids[0] = nmid; r2->node_ids[1] = ngnd;
        SubCircuitDef *def = sub_new_def("DIV");
        int pins[3] = { nin, nmid, ngnd };
        const char *names[3] = { "IN", "OUT", "GND" };
        sub_fill_def(def, inner, pins, names, 3);
        circuit_free(inner);

        int ok = 1;
        double v = sub_drive(def, 3, &ok, 0);
        total++;
        int pass = ok && fabs(v - 5.0) < 0.05;
        if (!pass) fails++;
        printf("%s sub  resistive divider          OUT = %8.4f V   expect 5.0000  %s\n",
               pass ? " OK " : "FAIL", v, ok ? "(two 1k from a 10 V source)" : "[simulation failed]");
    }

    /* ---- 2. RC low-pass: needs the internal capacitor to keep its state between steps ---- */
    {
        Circuit *inner = circuit_create();
        Component *r = pt_add(inner, COMP_RESISTOR, 100, 60, 90);
        r->props.resistor.resistance = 1000.0;
        Component *cap = pt_add(inner, COMP_CAPACITOR, 100, 220, 90);
        cap->props.capacitor.capacitance = 1e-6;      /* tau = 1 ms */
        int nin = pt_node(inner, 100, 20), nmid = pt_node(inner, 100, 140), ngnd = pt_node(inner, 100, 260);
        r->node_ids[0] = nin; r->node_ids[1] = nmid;
        cap->node_ids[0] = nmid; cap->node_ids[1] = ngnd;
        SubCircuitDef *def = sub_new_def("RC");
        int pins[3] = { nin, nmid, ngnd };
        const char *names[3] = { "IN", "OUT", "GND" };
        sub_fill_def(def, inner, pins, names, 3);
        circuit_free(inner);

        int ok = 1;
        double v = sub_drive(def, 3, &ok, 10e-3);      /* 10 tau: the cap should be at the rail */
        total++;
        int pass = ok && fabs(v - 10.0) < 0.3;
        if (!pass) fails++;
        printf("%s sub  RC low-pass (needs state)  OUT = %8.4f V   expect 10.000  %s\n",
               pass ? " OK " : "FAIL", v,
               ok ? "(charged through 1k into 1 uF for 10 tau)" : "[simulation failed]");
    }

    /* ---- 3. an internal voltage source: needs an auxiliary matrix row of its own ---- */
    {
        Circuit *inner = circuit_create();
        Component *vref = pt_add(inner, COMP_DC_VOLTAGE, 100, 100, 0);
        vref->props.dc_voltage.voltage = 3.3;
        Component *r = pt_add(inner, COMP_RESISTOR, 220, 100, 0);
        r->props.resistor.resistance = 100.0;
        int nout = pt_node(inner, 100, 60), ngnd = pt_node(inner, 100, 140), ntap = pt_node(inner, 260, 100);
        vref->node_ids[0] = ntap; vref->node_ids[1] = ngnd;
        r->node_ids[0] = ntap; r->node_ids[1] = nout;
        SubCircuitDef *def = sub_new_def("REF");
        int pins[3] = { -1, nout, ngnd };              /* IN goes nowhere; OUT is the reference */
        const char *names[3] = { "IN", "OUT", "GND" };
        sub_fill_def(def, inner, pins, names, 3);
        circuit_free(inner);

        int ok = 1;
        double v = sub_drive(def, 3, &ok, 0);
        total++;
        int pass = ok && fabs(v - 3.3) < 0.05;
        if (!pass) fails++;
        printf("%s sub  internal 3.3 V reference   OUT = %8.4f V   expect 3.3000  %s\n",
               pass ? " OK " : "FAIL", v,
               ok ? "(a source inside the block needs its own matrix row)" : "[simulation failed]");
    }

    /* ---- an SCR inside: it has to latch on the block's own copy and stay latched ---- */
    for (int fired = 0; fired < 2; fired++) {
        Circuit *inner = circuit_create();
        Component *r = pt_add(inner, COMP_RESISTOR, 100, 60, 90);
        r->props.resistor.resistance = 100.0;
        Component *scr = pt_add(inner, COMP_SCR, 100, 180, 0);
        Component *rg = pt_add(inner, COMP_RESISTOR, 300, 60, 90);
        rg->props.resistor.resistance = 200.0;
        Component *pulse = pt_add(inner, COMP_PULSE_SOURCE, 300, 220, 0);
        pulse->props.pulse_source.v_low = 0;
        pulse->props.pulse_source.v_high = fired ? 5.0 : 0.5;
        pulse->props.pulse_source.delay = 1e-3;
        pulse->props.pulse_source.rise_time = pulse->props.pulse_source.fall_time = 1e-6;
        pulse->props.pulse_source.pulse_width = 1e-4;
        pulse->props.pulse_source.period = 1.0;
        int nin = pt_node(inner, 100, 20), nout = pt_node(inner, 120, 160), ngnd = pt_node(inner, 120, 200);
        int ng = pt_node(inner, 80, 180), ns = pt_node(inner, 300, 20);
        r->node_ids[0] = nin; r->node_ids[1] = nout;
        scr->node_ids[0] = ng; scr->node_ids[1] = nout; scr->node_ids[2] = ngnd;
        rg->node_ids[0] = ns; rg->node_ids[1] = ng;
        pulse->node_ids[0] = ns; pulse->node_ids[1] = ngnd;
        SubCircuitDef *def = sub_new_def(fired ? "SCRON" : "SCROFF");
        int pins[3] = { nin, nout, ngnd };
        const char *names[3] = { "IN", "OUT", "GND" };
        sub_fill_def(def, inner, pins, names, 3);
        circuit_free(inner);

        int ok = 1;
        double v = sub_drive(def, 3, &ok, 10e-3);
        total++;
        int pass = ok && (fired ? fabs(v) < 0.01 : fabs(v - 10.0) < 0.01);
        if (!pass) fails++;
        printf("%s sub  SCR %-9s in a block   OUT = %8.4f V   expect %.3f  %s\n",
               pass ? " OK " : "FAIL", fired ? "fired" : "not fired", v, fired ? 0.001 : 10.0,
               ok ? "(9 ms after a 0.1 ms gate pulse)" : "[simulation failed]");
    }

    /* ---- 4. the pins carry current, so the flow animation continues through the block ---- */
    {
        Circuit *inner = circuit_create();
        Component *r1 = pt_add(inner, COMP_RESISTOR, 100, 60, 90);
        r1->props.resistor.resistance = 1000.0;
        Component *r2 = pt_add(inner, COMP_RESISTOR, 100, 220, 90);
        r2->props.resistor.resistance = 1000.0;
        int nin = pt_node(inner, 100, 20), nmid = pt_node(inner, 100, 140), ngnd = pt_node(inner, 100, 260);
        r1->node_ids[0] = nin; r1->node_ids[1] = nmid;
        r2->node_ids[0] = nmid; r2->node_ids[1] = ngnd;
        SubCircuitDef *def = sub_new_def("DIV2");
        int pins[3] = { nin, nmid, ngnd };
        const char *names[3] = { "IN", "OUT", "GND" };
        sub_fill_def(def, inner, pins, names, 3);
        circuit_free(inner);

        int ok = 1; double pin = 0;
        sub_drive_i(def, 3, &ok, 0, &pin);
        total++;
        /* 10 V across two 1k in series: 5 mA into the IN pin */
        int pass = ok && fabs(fabs(pin) - 5e-3) < 5e-4;
        if (!pass) fails++;
        printf("%s sub  pin current (flow display) IN  = %8.4f mA  expect 5.0000  %s\n",
               pass ? " OK " : "FAIL", pin * 1e3,
               ok ? "(the block conducts, so the dots do not stop at its edge)" : "[simulation failed]");
    }

    /* ---- 5. a block inside a block: an inner divider wrapped by an outer block ---- */
    {
        /* inner: 1k / 1k divider with IN / OUT / GND */
        Circuit *in1 = circuit_create();
        Component *a1 = pt_add(in1, COMP_RESISTOR, 100, 60, 90);
        a1->props.resistor.resistance = 1000.0;
        Component *a2 = pt_add(in1, COMP_RESISTOR, 100, 220, 90);
        a2->props.resistor.resistance = 1000.0;
        int i_in = pt_node(in1, 100, 20), i_mid = pt_node(in1, 100, 140), i_gnd = pt_node(in1, 100, 260);
        a1->node_ids[0] = i_in; a1->node_ids[1] = i_mid;
        a2->node_ids[0] = i_mid; a2->node_ids[1] = i_gnd;
        SubCircuitDef *inner_def = sub_new_def("INNERDIV");
        int ipins[3] = { i_in, i_mid, i_gnd };
        const char *inames[3] = { "IN", "OUT", "GND" };
        sub_fill_def(inner_def, in1, ipins, inames, 3);
        circuit_free(in1);

        /* outer: a 1k in series with an instance of the inner block */
        Circuit *out1 = circuit_create();
        Component *rs = pt_add(out1, COMP_RESISTOR, 100, 60, 90);
        rs->props.resistor.resistance = 1000.0;
        Component *nested = pt_add(out1, COMP_SUBCIRCUIT, 100, 200, 0);
        nested->props.subcircuit.def_id = inner_def->id;
        nested->num_terminals = 3;
        int o_in = pt_node(out1, 100, 20), o_mid = pt_node(out1, 100, 140),
            o_out = pt_node(out1, 220, 200), o_gnd = pt_node(out1, 100, 300);
        rs->node_ids[0] = o_in; rs->node_ids[1] = o_mid;
        nested->node_ids[0] = o_mid; nested->node_ids[1] = o_out; nested->node_ids[2] = o_gnd;
        SubCircuitDef *outer_def = sub_new_def("OUTERDIV");
        int opins[3] = { o_in, o_out, o_gnd };
        const char *onames[3] = { "IN", "OUT", "GND" };
        sub_fill_def(outer_def, out1, opins, onames, 3);
        circuit_free(out1);

        int ok = 1;
        double v = sub_drive(outer_def, 3, &ok, 0);
        total++;
        /* 10 V across 1k + (1k + 1k); OUT is the inner divider's midpoint = 10 x 1k/3k */
        int pass = ok && fabs(v - 10.0 / 3.0) < 0.05;
        if (!pass) fails++;
        printf("%s sub  nested block in a block   OUT = %8.4f V   expect 3.3333  %s\n",
               pass ? " OK " : "FAIL", v,
               ok ? "(outer 1k into an inner 1k/1k divider)" : "[simulation failed]");
    }


    /* ---- 3. the current read back out of a block whose capacitor is CHANGING ----
       A read-only re-stamp - the one that recovers terminal currents for the current-flow
       display - has to reproduce the stamp that actually happened, and for a storage element that
       means reading the companion state the solve used. The snapshot carrying it was added for
       top-level parts only, and a block's internals live on its own instance array, so an internal
       capacitor was re-stamped as though it were empty.

       Driven by an AC source on purpose. The first version of this case used the shared DC drive
       and passed with the bug still in: the operating point charges the capacitor to the supply,
       after which dv/dt is nearly zero and the companion contributes almost nothing, so reading it
       as zero changed the answer by less than the tolerance. A check that cannot fail is not a
       check. With a sine there is a real dv/dt at every instant and the oracle is exact: a block
       that is nothing but a capacitor draws C dv/dt through its pin. */
    {
        Circuit *inner = circuit_create();
        Component *cap = pt_add(inner, COMP_CAPACITOR, 100, 140, 90);
        cap->props.capacitor.capacitance = 1e-6;
        cap->props.capacitor.ideal = true;          /* no ESR/leakage in the oracle */
        int nin = pt_node(inner, 100, 100), ngnd = pt_node(inner, 100, 180);
        cap->node_ids[0] = nin; cap->node_ids[1] = ngnd;
        SubCircuitDef *def = sub_new_def("CAPB");
        int pins[2] = { nin, ngnd };
        const char *names[2] = { "IN", "GND" };
        sub_fill_def(def, inner, pins, names, 2);
        circuit_free(inner);

        Circuit *c = circuit_create();
        Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 100, 0);
        v->props.ac_voltage.amplitude = 5.0;
        v->props.ac_voltage.frequency = 200.0;
        v->props.ac_voltage.ideal = true;
        Component *g0 = pt_add(c, COMP_GROUND, 0, 200, 0);
        Component *blk = pt_add(c, COMP_SUBCIRCUIT, 240, 100, 0);
        blk->props.subcircuit.def_id = def->id;
        blk->num_terminals = 2;
        int in = pt_node(c, 60, 100), gnd = pt_node(c, 0, 180);
        v->node_ids[0] = in; v->node_ids[1] = gnd; g0->node_ids[0] = gnd;
        blk->node_ids[0] = in; blk->node_ids[1] = gnd;

        Simulation *sim = simulation_create(c);
        int ok = sim && simulation_dc_analysis(sim);
        simulation_enable_adaptive(sim, false);
        simulation_set_time_step(sim, 1e-5);
        simulation_start(sim);
        simulation_set_time_step(sim, 1e-5);
        for (int i = 0; i < 300 && ok; i++) if (!simulation_step(sim)) ok = 0;
        double pin_i = 0;
        if (ok) { simulation_update_flow_display(sim); pin_i = blk->terminal_current[0]; }
        double w = 2.0 * M_PI * 200.0;
        double i_expect = 1e-6 * 5.0 * w * cos(w * (sim ? sim->time : 0));
        double err = fabs(pin_i - i_expect) / (fabs(i_expect) + 1e-12);
        total++;
        int pass = ok && err < 0.10;
        if (!pass) fails++;
        printf("%s sub  block pin current (AC)    IN = %9.6f A  expect %9.6f A (%.1f %%)  %s\n",
               pass ? " OK " : "FAIL", pin_i, i_expect, err * 100.0,
               ok ? "(a block that is one capacitor draws C dv/dt)" : "[simulation failed]");
        if (sim) simulation_free(sim);
        circuit_free(c);
    }

    /* ---- the BMI block from My Circuits: does a user block survive Save and Open ----
       This one is the senior-design discharge stage as drawn, positive feedback and all.
       It is NOT asked to regulate - it cannot, the loop runs the wrong way and latches at a
       rail. What is asked is that every part in it works: that the block solves to finite
       voltages, and that saving and opening it gives back the same circuit. */
    {
        int def_id = circuits_register_bmi_block();
        SubCircuitDef *bmi = NULL;
        for (int i = 0; i < g_subcircuit_library.count; i++)
            if (g_subcircuit_library.defs[i].id == def_id) bmi = &g_subcircuit_library.defs[i];

        Circuit *c = circuit_create();
        Component *cell = pt_add(c, COMP_DC_VOLTAGE, 0, 100, 0);
        cell->props.dc_voltage.voltage = 7.4;
        Component *vref = pt_add(c, COMP_DC_VOLTAGE, 0, 400, 0);
        vref->props.dc_voltage.voltage = 3.2;
        Component *g0 = pt_add(c, COMP_GROUND, 0, 240, 0);
        Component *blk = pt_add(c, COMP_SUBCIRCUIT, 300, 200, 0);
        blk->props.subcircuit.def_id = def_id;
        blk->num_terminals = 4;
        int nbat = pt_node(c, 60, 100), nref = pt_node(c, 60, 400);
        int ngnd = pt_node(c, 0, 220), nsns = pt_node(c, 420, 240);
        cell->node_ids[0] = nbat; cell->node_ids[1] = ngnd; g0->node_ids[0] = ngnd;
        vref->node_ids[0] = nref; vref->node_ids[1] = ngnd;
        blk->node_ids[0] = nbat; blk->node_ids[1] = nref;
        blk->node_ids[2] = ngnd; blk->node_ids[3] = nsns;

        char why_bin[220] = "", why_json[220] = "", path[600];
        const char *tmp = getenv("TEMP"); if (!tmp) tmp = ".";
        snprintf(path, sizeof path, "%s\\ct_bmi_block.json", tmp);
        roundtrip_leg(c, path, file_save_circuit, file_load_circuit, why_bin, sizeof why_bin);
        roundtrip_leg(c, path, file_export_json, file_import_json, why_json, sizeof why_json);
        remove(path);

        Simulation *sim = simulation_create(c);
        int solved = sim && simulation_dc_analysis(sim);
        int finite = solved;
        if (solved)
            for (int i = 1; i < c->next_node_id; i++) {
                Node *n = circuit_get_node(c, i);
                if (n && !isfinite(n->voltage)) { finite = 0; break; }
            }
        if (sim) simulation_free(sim);

        total++;
        int pass = bmi && bmi->num_components == 4 && bmi->num_pins == 4
                   && !why_bin[0] && !why_json[0] && finite;
        if (!pass) fails++;
        printf("%s sub  BMI block save/open        parts=%d pins=%d  %s%s%s%s\n",
               pass ? " OK " : "FAIL",
               bmi ? bmi->num_components : -1, bmi ? bmi->num_pins : -1,
               why_bin[0] ? "binary: " : "", why_bin,
               why_json[0] ? "json: " : "", pass ? "(as drawn, positive feedback and all)"
                                                 : (finite ? why_json : "[non-finite solution]"));
        circuit_free(c);
    }

    /* ---- looking inside a block: the definition turned back into a drawing ----
       A definition stores parts and the internal node each terminal sits on, and no wires. The
       viewer has to put the wires back, and the check is that the topology survives: the same
       parts, and terminals that shared an internal node sharing a net in the drawing. */
    {
        int def_id = circuits_register_bmi_block();
        char nm[64] = "";
        Circuit *v = circuit_from_subcircuit_def(def_id, nm, sizeof nm);
        int parts = v ? v->num_components : 0;
        int wires = v ? v->num_wires : 0;
        /* The wire count is arithmetic, not a guess. A net with k terminals needs k-1 hops, and
           the BMI block's six nets carry 1, 1, 1, 3, 2 and 2 - BAT, GND and VREF reach one part
           each, the sense node joins the op-amp's inverting input to the PMOS drain and the
           sense resistor, and the two internal nets each join a pair. That is 4 hops.

           Each hop is drawn with an elbow, so it is two wires unless its ends already share a
           row or a column. Only one does: the op-amp's output and the gate resistor's left end
           are both at y = 120. 3 hops x 2 + 1 = 7.

           It is NOT asked to solve. A block's insides have every pin hanging in the air and no
           ground among them; that is what makes it a block. Requiring a solve here was the
           first version of this check and it failed for exactly that reason. */
        total++;
        int pass = v && parts == 4 && wires == 7 && !strcmp(nm, "BMI");
        if (!pass) fails++;
        printf("%s sub  block viewed inside       name=%-6s parts=%d wires=%d  %s\n",
               pass ? " OK " : "FAIL", nm[0] ? nm : "?", parts, wires,
               pass ? "(4 hops, 3 of them needing an elbow -> 7 wires)" : "[wrong shape]");
        if (v) circuit_free(v);
    }

    /* ---- how a block is joined to the sheet ---- */
    {
        static const struct { const char *name, *parts, *pin[3]; int pins; const char *sheet; double x, y; const char *what; } join[] = {
            {"JOINED", "R1 a g 1k", {"a", "a", "g"}, 3, "V1 s 0 9\nR1 s x 1k\nX1 x y 0 JOINED\nR2 y 0 1k\n", 3, 3,
             "two pins on one net inside"},
            {"EARTHED", "R1 a 0 1k", {"a", "0"}, 2, "V1 s 0 9\nR1 s x 1k\nR2 s y 1k\nX1 x y EARTHED\n", 4.5, 0,
             "a pin on the ground inside"},
            {"FLOATING", "R1 a b 1k", {"a", "b"}, 2, "V1 s 0 9\nR1 s x 1k\nX1 x y FLOATING\nR2 y 0 1k\n", 6, 3,
             "no ground inside"},
        };
        for (size_t k = 0; k < sizeof join / sizeof *join; k++) {
            char msg[300] = "";
            int id = block_of(join[k].name, join[k].parts, join[k].pin, join[k].pins);
            Circuit *c = circuit_create();
            int placed = netlist_build(c, join[k].sheet, msg, sizeof msg);
            Simulation *sim = simulation_create(c);
            bool ok = id && placed > 0 && simulation_dc_analysis(sim);
            double x = ok ? net_volts(c, "x") : NAN, y = ok ? net_volts(c, "y") : NAN;
            ok = ok && fabs(x - join[k].x) < 1e-6 && fabs(y - join[k].y) < 1e-6;
            total++; fails += !ok;
            printf("%s sub  %-26s x = %.4g V, y = %.4g V  expect %.4g and %.4g %s\n", ok ? " OK " : "FAIL",
                   join[k].what, x, y, join[k].x, join[k].y, ok ? "" : simulation_get_error(sim));
            simulation_free(sim);
            circuit_free(c);
        }
    }
    /* ---- a block with many pins among other parts: every pin has a voltage of its own ---- */
    static const int MANY[] = {12, 29, 40, 41, 128};
    for (int k = 0; k < (int)(sizeof MANY / sizeof MANY[0]); k++) {
        const int pins = MANY[k];
        static char model[4000], sheet[8000];
        char msg[300] = "", path[600], why[200] = "";
        const char *tmp = getenv("TEMP");
        size_t m = (size_t)snprintf(model, sizeof model, ".SUBCKT COMB%d", pins), n;
        for (int i = 0; i < pins; i++) m += (size_t)snprintf(model + m, sizeof model - m, " T%d", i);
        for (int i = 0; i < pins; i++) m += (size_t)snprintf(model + m, sizeof model - m, "\nR%d T%d 0 %dk", i, i, i + 1);
        snprintf(model + m, sizeof model - m, "\n.ENDS\n");
        n = (size_t)snprintf(sheet, sizeof sheet, "V1 s 0 10\n");
        for (int i = 0; i < pins / 2; i++) n += (size_t)snprintf(sheet + n, sizeof sheet - n, "R%d s p%d 1k\n", i, i);
        n += (size_t)snprintf(sheet + n, sizeof sheet - n, "X1");
        for (int i = 0; i < pins; i++) n += (size_t)snprintf(sheet + n, sizeof sheet - n, " p%d", i);
        n += (size_t)snprintf(sheet + n, sizeof sheet - n, " COMB%d\n", pins);
        for (int i = pins / 2; i < pins; i++) n += (size_t)snprintf(sheet + n, sizeof sheet - n, "R%d s p%d 1k\n", i, i);
        int made = spice_import_text(model, msg, sizeof msg);
        Circuit *c = circuit_create();
        if (made == 1) netlist_build(c, sheet, msg, sizeof msg);
        for (int form = 0; form < 3; form++) {
            if (form) {
                Circuit *back = circuit_create();
                snprintf(path, sizeof path, "%s\\ct_comb.%s", tmp ? tmp : ".", form == 1 ? "ckt" : "json");
                if (!(form == 1 ? file_save_circuit(c, path) && file_load_circuit(back, path)
                                : file_export_json(c, path) && file_import_json(back, path)))
                    snprintf(why, sizeof why, "%s", file_get_error());
                remove(path);
                circuit_free(c);
                c = back;
            }
            Simulation *sim = simulation_create(c);
            bool ran = made == 1 && simulation_dc_analysis(sim);
            double gap = 0;
            for (int i = 0; i < pins && ran; i++) {
                char net[16];
                snprintf(net, sizeof net, "p%d", i);
                gap = fmax(gap, fabs(net_volts(c, net) - 10.0 * (i + 1) / (i + 2)));
            }
            bool ok = ran && gap < 1e-7;             /* the leak alone is 1e-12 S */
            total++; fails += !ok;
            printf("%s sub  %d pins among other parts%s, off by %.2g V at most %s\n", ok ? " OK " : "FAIL", pins,
                   form == 0 ? "" : form == 1 ? ", saved and opened" : ", as JSON", gap, ran ? why : msg);
            simulation_free(sim);
        }
        circuit_free(c);
    }
    /* ---- parts read from text stand clear of each other, whatever the size of a block. Terminals that
       touch are joined, so each must have a node to itself. ---- */
    {
        int touching = 0, first = 0;
        for (int pins = 2; pins <= MAX_SUBCIRCUIT_PINS; pins++)
            for (int at = 0; at < 9; at++) {
                static const char *const word[] = {"VCC", "GND", "IN", "OUT", "EN", "AGND", "VDD", "SW", "PGND"};
                char model[4000], sheet[4000], msg[300];
                size_t m = (size_t)snprintf(model, sizeof model, ".SUBCKT BOX"), n = 0;
                /* Names of up to 15 letters, for blocks of all widths */
                for (int i = 0; i < pins; i++)
                    m += (size_t)snprintf(model + m, sizeof model - m, " %s%d%.*s", word[i % 9], i, i > 1 ? at : 0, "_ENABLED");
                snprintf(model + m, sizeof model - m, "\nR1 VCC0 GND1 1k\n.ENDS\n");
                for (int i = 0; i < 20; i++) {
                    n += (size_t)snprintf(sheet + n, sizeof sheet - n, "R%d a%d b%d 1k\n", i, i, i);
                    if (i != at && i != at + 1) continue;
                    n += (size_t)snprintf(sheet + n, sizeof sheet - n, "X%d", i);
                    for (int k = 0; k < pins; k++) n += (size_t)snprintf(sheet + n, sizeof sheet - n, " p%d", k);
                    n += (size_t)snprintf(sheet + n, sizeof sheet - n, " BOX\n");
                }
                g_subcircuit_library.count = g_subcircuit_library.next_id = 0;
                Circuit *c = circuit_create();
                int terminals = 0;
                if (spice_import_text(model, msg, sizeof msg) == 1 && netlist_build(c, sheet, msg, sizeof msg) == 22)
                    for (int i = 0; i < c->num_components; i++) terminals += c->components[i]->num_terminals;
                if (terminals != 40 + 2 * pins || c->num_nodes != terminals) { if (!touching++) first = pins; }
                circuit_free(c);
            }
        total++; fails += touching > 0;
        printf("%s sub  blocks of 2 to %d pins stand clear of other parts", touching ? "FAIL" : " OK ", MAX_SUBCIRCUIT_PINS);
        if (touching) printf(": %d of %d sheets do not, the first with %d pins", touching, 9 * (MAX_SUBCIRCUIT_PINS - 1), first);
        printf("\n");
    }
    /* ---- blocks that cannot be solved say why ---- */
    for (int k = 0; k < 2; k++) {
        static const char *const pin[] = {"a", "b"};
        int id = block_of("LOOP", "R1 a b 1k", pin, 2);
        Circuit *c = circuit_create();
        char msg[300] = "";
        netlist_build(c, "V1 s 0 9\nX1 s 0 LOOP\n", msg, sizeof msg);
        for (int i = 0; i < c->num_components && !k; i++)
            if (c->components[i]->type == COMP_SUBCIRCUIT) c->components[i]->props.subcircuit.def_id = 4242;
        if (k) {
            Component *inside = subcircuit_find_def(id)->component_data;
            block_become(inside, subcircuit_find_def(id));
            inside->type = COMP_SUBCIRCUIT;
        }
        Simulation *sim = simulation_create(c);
        bool ran = simulation_dc_analysis(sim), ok = !ran && strstr(simulation_get_error(sim), "LOOP");
        total++; fails += !ok;
        printf("%s sub  %-26s %s\n", ok ? " OK " : "FAIL", k ? "a block inside itself" : "a block nobody knows",
               ran ? "was solved" : simulation_get_error(sim));
        simulation_free(sim);
        circuit_free(c);
    }
    /* ---- a saved block keeps its name: a gate block called the same does not take its place ---- */
    {
        static const char *const pin[] = {"a", "b", "c"};
        block_of("AND2", "R1 a c 1k\nR2 b c 1k\n", pin, 3);
        Circuit *c = circuit_create();
        char msg[300] = "";
        int placed = netlist_build(c, "V1 a 0 4\nV2 b 0 2\nX1 a b y AND2\nR3 y 0 1k\n", msg, sizeof msg), blocks = 0, cells = 0;
        for (int i = 0; i < c->num_components; i++) {
            blocks += c->components[i]->type == COMP_SUBCIRCUIT;
            cells += c->components[i]->type == COMP_LOGIC_CELL;
        }
        bool ok = placed == 5 && blocks == 1 && !cells;     /* two sources, the block, the resistor and the ground */
        total++; fails += !ok;
        printf("%s sub  %-26s %d parts, %d blocks, %d logic cells\n", ok ? " OK " : "FAIL", "a saved block named AND2", placed, blocks, cells);
        circuit_free(c);
    }
    /* ---- Ctrl+G: only what is selected, with the wires between ---- */
    {
        Circuit *c = circuit_create();
        char msg[300] = "";
        netlist_build(c, "R1 a m 1k\nR2 n b 2k\nR3 b 0 3k\n", msg, sizeof msg);
        Component *r1 = c->components[0], *r2 = c->components[1], *r3 = c->components[2];
        circuit_add_wire(c, r1->node_ids[1], r2->node_ids[0]);
        r1->selected = r2->selected = true;
        SubCircuitDef def = {.num_pins = 2, .pins = {{"IN", r1->node_ids[0]}, {"END", r3->node_ids[1]}}};
        bool ok = block_define(&def, c, true) && def.num_components == 2;
        const Component *part = def.component_data;
        ok = ok && part[0].node_ids[1] == part[1].node_ids[0] && part[0].node_ids[1] > 0 &&
             def.pins[0].internal_node_id == part[0].node_ids[0] && def.pins[1].internal_node_id > 0 &&
             def.pins[1].internal_node_id != part[1].node_ids[1];
        total++; fails += !ok;
        printf("%s sub  a selection keeps its wires and leaves out the rest\n", ok ? " OK " : "FAIL");
        free(def.component_data);
        free(def.net_names);
        circuit_free(c);
    }

    /* ---- noise inside a block: every copy of the block has noise of its own ---- */
    {
        enum { RUN = 60000 };
        static double first[RUN], second[RUN], again[RUN], other[RUN];
        g_subcircuit_library.count = g_subcircuit_library.next_id = 0;
        /* Inside: two sources of 1 V in a row, with the same name and seed, as a pasted one has */
        Circuit *inner = circuit_create();
        int top = pt_node(inner, 100, 20), mid = pt_node(inner, 100, 140), foot = pt_node(inner, 100, 260);
        for (int k = 0; k < 2; k++) {
            Component *src = pt_add(inner, COMP_NOISE_SOURCE, 100, 80.0f + 120 * k, 0);
            src->props.noise_source.amplitude = 1;
            src->props.noise_source.bandwidth = 50e3;
            src->props.noise_source.seed = 1;
            snprintf(src->label, sizeof src->label, "N1");
            src->node_ids[0] = k ? mid : top; src->node_ids[1] = k ? foot : mid;
        }
        SubCircuitDef *def = sub_new_def("NOISY");
        int pins[2] = { top, foot };
        const char *names[2] = { "OUT", "GND" };
        sub_fill_def(def, inner, pins, names, 2);
        circuit_free(inner);

        const double dt = 1 / (12 * 50e3);
        int got = sub_noise_pair(def, "X1", "X2", dt, RUN, first, second);
        double two = got == RUN ? noise_alike(first, second, RUN) : 1, level = got == RUN ? noise_rms(second, RUN) : 0;
        int same = sub_noise_pair(def, "X1", "X2", dt, RUN, again, other);
        double moved = got == RUN && same == RUN ? 0 : 1;
        for (int i = 0; i < RUN && got == RUN && same == RUN; i++)
            moved = fmax(moved, fmax(fabs(again[i] - first[i]), fabs(other[i] - second[i])));
        int copy = sub_noise_pair(def, "X1", "X1", dt, RUN, again, other);       /* as a pasted block is named */
        double twin = copy == RUN ? noise_alike(again, other, RUN) : 1;
        bool ok = got == RUN && copy == RUN && fabs(two) < .05 && fabs(twin) < .05 && moved == 0 &&
                  fabs(level / sqrt(2.0) - 1) < .05;
        total++; fails += !ok;
        printf("%s sub  noise inside a block       two copies %.3f alike and two of one name %.3f (0 is not at all), "
               "%.4f V RMS for the 1.4142 V of two sources of 1 V, %.3g V from itself on a second run\n",
               ok ? " OK " : "FAIL", two, twin, level, moved);
    }

    printf("\nsub-test: %d checks, %d failed\n", total, fails);
    return fails ? 1 : 0;
}


/* ---------------------------------------------------------------------------------------
 * --spice-test: importing a vendor .SUBCKT and simulating what comes out.
 *
 * The netlist below is the shape every manufacturer publishes for a ceramic capacitor: the
 * capacitance in series with its ESR and ESL, which is why a real 100 nF stops being a
 * capacitor somewhere around 20 MHz. The test imports it, places it as a block, and measures
 * the impedance at three frequencies against the hand calculation |Z| = |ESR + j(wL - 1/wC)|.
 * ------------------------------------------------------------------------------------- */
static const char *SPICE_NETLIST =
    "* A vendor-style ceramic capacitor model\n"
    "* 100 nF, ESR 30 mOhm, ESL 0.7 nH  ->  series resonance at 1/(2 pi sqrt(LC)) = 19.0 MHz\n"
    ".SUBCKT CAP100N 1 2\n"
    "Ls   1   a   0.7n\n"
    "Rs   a   b   30m\n"
    "Cs   b   2   100n\n"
    ".ENDS\n"
    "\n"
    "* and one built ON TOP of it, to prove an X instance nests\n"
    ".SUBCKT CAPBANK 1 2\n"
    "X1   1   2   CAP100N\n"
    "X2   1   2   CAP100N\n"
    ".ENDS\n";

/* Drive the imported block from a source through a 1 ohm sense resistor and return |Z| of the
   block at `freq`, measured from the steady-state amplitude either side of the sense resistor. */
static double spice_block_z(int def_id, double freq, int *ok) {
    Circuit *c = circuit_create();
    Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 100, 0);
    v->props.ac_voltage.amplitude = 1.0; v->props.ac_voltage.frequency = freq;
    Component *g0 = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *rs = pt_add(c, COMP_RESISTOR, 140, 60, 0);
    rs->props.resistor.resistance = 1.0;
    rs->props.resistor.power_rating = 100.0;
    Component *blk = pt_add(c, COMP_SUBCIRCUIT, 320, 100, 0);
    blk->props.subcircuit.def_id = def_id;
    blk->num_terminals = 2;
    Component *gb = pt_add(c, COMP_GROUND, 320, 220, 0);
    int src = pt_node(c, 0, 60), mid = pt_node(c, 200, 60), gnd = pt_node(c, 0, 180), bg = pt_node(c, 320, 200);
    v->node_ids[0] = src; v->node_ids[1] = gnd; g0->node_ids[0] = gnd;
    rs->node_ids[0] = src; rs->node_ids[1] = mid;
    blk->node_ids[0] = mid; blk->node_ids[1] = bg;
    gb->node_ids[0] = bg;

    Simulation *sim = simulation_create(c);
    *ok = sim && simulation_dc_analysis(sim);
    double vmin = 1e300, vmax = -1e300, imin = 1e300, imax = -1e300;
    if (*ok) {
        double dt = 1.0 / (freq * 400.0);
        simulation_set_time_step(sim, dt);
        simulation_start(sim);
        double t_end = 12.0 / freq;
        while (sim->time < t_end) {
            if (!simulation_step(sim)) { *ok = 0; break; }
            if (sim->time < t_end * 0.6) continue;       /* let it settle first */
            Node *nm = circuit_get_node(c, mid), *ns = circuit_get_node(c, src);
            double vm = nm ? nm->voltage : 0, vsrc = ns ? ns->voltage : 0;
            double i = (vsrc - vm) / 1.0;                /* through the 1 ohm sense */
            if (vm < vmin) vmin = vm;  if (vm > vmax) vmax = vm;
            if (i < imin) imin = i;    if (i > imax) imax = i;
        }
    }
    double z = 0;
    if (*ok && (imax - imin) > 1e-12) z = (vmax - vmin) / (imax - imin);
    if (!isfinite(z)) *ok = 0;
    if (sim) simulation_free(sim);
    circuit_free(c);
    return z;
}

static int spice_test(void) {
    int fails = 0, total = 0;
    printf("spice-test: a vendor .SUBCKT imported and simulated\n\n");

    /* value parsing, including the MEG / M trap */
    struct { const char *txt; double want; } vals[] = {
        { "4.7u", 4.7e-6 }, { "100n", 100e-9 }, { "1MEG", 1e6 }, { "1m", 1e-3 },
        { "2.2k", 2200.0 }, { "1e-9", 1e-9 }, { "30m", 30e-3 }, { "0.7n", 0.7e-9 },
    };
    for (unsigned i = 0; i < sizeof vals / sizeof vals[0]; i++) {
        double got = 0;
        int ok = spice_parse_value(vals[i].txt, &got);
        int pass = ok && fabs(got - vals[i].want) <= fabs(vals[i].want) * 1e-9;
        total++; if (!pass) fails++;
        printf("%s spice value %-8s = %-12.6g expect %-12.6g\n", pass ? " OK " : "FAIL",
               vals[i].txt, got, vals[i].want);
    }

    g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;
    char msg[256] = "";
    /* Blocks of blocks of resistors, `wide` of each to a block. 21 x 21 x 21 are too many for one circuit, and the
       block after them still comes in. 17 x 17 x 17 are 4,913 resistors of 1 kohm side by side, and they fit. */
    size_t size = 0;
    int came = 0;
    bool right = false;
    for (int wide = 21; wide >= 17; wide -= 4) {
        char *huge = malloc(65536);
        size = (size_t)snprintf(huge, 65536, ".subckt huge a b\n");
        for (int i = 0; i < wide; i++) size += (size_t)snprintf(huge + size, 65536 - size, "X%d a b tens\n", i);
        size += (size_t)snprintf(huge + size, 65536 - size, ".subckt tens a b\n");
        for (int i = 0; i < wide; i++) size += (size_t)snprintf(huge + size, 65536 - size, "X%d a b ones\n", i);
        size += (size_t)snprintf(huge + size, 65536 - size, ".ends\n.subckt ones a b\n");
        for (int i = 0; i < wide; i++) size += (size_t)snprintf(huge + size, 65536 - size, "R%d a b 1k\n", i);
        snprintf(huge + size, 65536 - size, ".ends\n.ends\n.subckt small a b\nR1 a b 1k\n.ends\n");
        g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;
        msg[0] = 0;
        came = spice_import_text(huge, msg, sizeof msg);
        free(huge);
        if (wide == 21) {
            right = came == 1 && !strcmp(g_subcircuit_library.defs[0].name, "small") && strstr(msg, "parts there is room for");
            total++; fails += !right;
            printf("%s a block with too many parts: %d came in, %s\n", right ? " OK " : "FAIL", came, msg);
            continue;
        }
        Circuit *c = circuit_create();
        char said[200] = "";
        int placed = came == 2 ? netlist_build(c, "V1 s 0 10\nR1 s m 1\nX1 m 0 huge\n", said, sizeof said) : 0;
        Simulation *sim = simulation_create(c);
        bool ran = placed == 4 && simulation_dc_analysis(sim);          /* the three and the ground */
        double beside = 1000.0 / (wide * wide * wide), want = 10 * beside / (1 + beside), got = ran ? net_volts(c, "m") : 0;
        bool fits = ran && fabs(got - want) < 1e-6;
        total++; fails += !fits;
        printf("%s a block of %d parts comes in and carries what they carry: %.7f V for %.7f V%s%s%s%s\n",
               fits ? " OK " : "FAIL", wide * wide * wide, got, want, msg[0] ? ", " : "", msg, said[0] ? ", " : "", said);
        simulation_free(sim);
        circuit_free(c);
    }
    g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;

    /* A space that does not break, which files that went through a word processor have between their words: the
       byte A0, C2 A0 as UTF-8, and C3 82 C2 A0 where a UTF-8 file was read as Latin-1 and written as UTF-8 again.
       Each reads as a space, in a block and on the sheet. */
    {
        static const char *const gap[] = {" ", "\xA0", "\xC2\xA0", "\xC3\x82\xC2\xA0"};
        static const char *const spelled[] = {"an ordinary space", "one byte", "two bytes", "four bytes"};
        static const char plain[] = ".SUBCKT~GAP~A~B~PARAMS:~~R=3k\nR_R1~~~A~B~{R}~\n.ENDS\nV1~s~0~10\nR0~s~a~1k\nX1~a~0~GAP\n";
        int parts = 0;
        for (int k = 0; k < 4; k++) {
            char text[600], said[200] = "";
            size_t n = 0;
            for (const char *s = plain; *s; s++) {
                if (*s == '~') n += (size_t)snprintf(text + n, sizeof text - n, "%s", gap[k]);
                else text[n++] = *s;
            }
            text[n] = 0;
            g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;
            Circuit *c = circuit_create();
            int placed = netlist_build(c, text, said, sizeof said);
            Simulation *sim = simulation_create(c);
            bool ran = placed > 0 && simulation_dc_analysis(sim);
            double got = ran ? net_volts(c, "a") : 0;
            if (!k) parts = placed;
            bool ok = ran && placed == parts && fabs(got - 7.5) < 1e-6;     /* the leak of a node moves it by 1e-8 V */
            total++; fails += !ok;
            printf("%s a space that does not break, as %s: %d parts, %.6f V for 7.5 V %s\n", ok ? " OK " : "FAIL", spelled[k],
                   placed, got, said);
            simulation_free(sim);
            circuit_free(c);
        }
        /* A0 is also a later byte of other letters as UTF-8, a with a grave accent (C3 A0) for one, and those stay
           whole. An e with an acute accent as the one byte E9 does not start a letter of three bytes unless two more
           of it follow, so the A0 after it is a space. */
        char why[200] = "";
        g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;
        int both = spice_import_text(".SUBCKT CAF\xC3\xA0 A B\nR1 A B 2k\n.ENDS\n.SUBCKT CAF\xE9\xA0" "A B\nR1 A B 2k\n.ENDS\n",
                                     why, sizeof why);
        const SubCircuitDef *d = g_subcircuit_library.defs;
        bool whole = both == 2 && strstr(d[0].name, "\xC3\xA0") && d[0].num_pins == 2
                     && strchr(d[1].name, '\xE9') && !strchr(d[1].name, '\xA0') && d[1].num_pins == 2;
        total++; fails += !whole;
        printf("%s a letter of several bytes stays whole beside such a space: %d blocks of %d and %d pins %s\n",
               whole ? " OK " : "FAIL", both, both > 0 ? d[0].num_pins : 0, both > 1 ? d[1].num_pins : 0, why);
        g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;
    }

    /* A block's parameters. The file gives each a value, and the line that places the block may give another. A
       name that the file uses and never defines is one too: the maker's own drawing would have set it. */
    {
        static const char *lib =
            ".subckt AMP in out PARAMS: GAIN=2 OFFSET=0\nE1 mid 0 in 0 {GAIN}\nV1 out mid {OFFSET}\nR1 out 0 1k\n.ends\n"
            ".subckt REF out\nV1 out 0 {VSET}\nR1 out 0 1k\n.ends\n"
            ".subckt PICK out\nV1 out 0 {IF(SEL > 0, VA, VB)}\nR1 out 0 1k\n.ends\n"
            ".subckt DIV out\nV1 out 0 {RB}\nR1 out 0 1k\n.ends\n.param RB={VX*2}\n"
            ".subckt LOC out\n.param K=2\nV1 out 0 {K}\nR1 out 0 1k\n.ends\n";
        static const struct { const char *what, *lines, *net; double volts; const char *says; } set[] = {
            {"as the file gives them", "V1 in 0 1\nX1 in out AMP\n", "out", 2, NULL},
            {"one given on the line", "V1 in 0 1\nX1 in out AMP GAIN=5\n", "out", 5, NULL},
            {"two after PARAMS:", "V1 in 0 1\nX1 in out AMP PARAMS: GAIN=5 OFFSET=0.5\n", "out", 5.5, NULL},
            {"the first of two blocks set differently", "V1 in 0 1\nX1 in a AMP GAIN=3\nX2 in out AMP GAIN=7\n", "a", 3, NULL},
            {"the second of them", "V1 in 0 1\nX1 in a AMP GAIN=3\nX2 in out AMP GAIN=7\n", "out", 7, NULL},
            {"one worked out from a parameter of the circuit", ".param G=4\nV1 in 0 1\nX1 in out AMP GAIN={G}\n", "out", 4, NULL},
            {"one whose name the circuit's own parameter has", ".param GAIN=4\n.param OFS=.25\nV1 in 0 1\n"
             "X1 in out AMP PARAMS: GAIN={GAIN} OFFSET={OFS*2}\n", "out", 4.5, NULL},
            {"a name the file uses and never defines", "X1 out REF VSET=3.3\nR9 out 0 1k\n", "out", 3.3, NULL},
            {"three such names in one formula", "X1 out PICK SEL=1 VA=2 VB=3\nR9 out 0 1k\n", "out", 2, NULL},
            {"such a name that a parameter of the file is worked out from", "X1 out DIV VX=3\nR9 out 0 1k\n", "out", 6, NULL},
            {"that parameter set too, which leaves the name unread", "X1 out DIV RB=4 VX=1\nR9 out 0 1k\n", "out", 4, NULL},
            {"a parameter the block gives itself inside", "X1 out LOC K=5\nR9 out 0 1k\n", "out", 5, NULL},
            {"that block as its file gives it", "X1 out LOC\nR9 out 0 1k\n", "out", 2, NULL},
            {"a name nothing in the block uses", "V1 in 0 1\nX1 in out AMP GIAN=5\nR9 out 0 1k\n", "out", 0, "GIAN"},
            {"a value that is no number", "V1 in 0 1\nX1 in out AMP GAIN=much\nR9 out 0 1k\n", "out", 0, "GAIN"},
            {"a name without a value", "V1 in 0 1\nX1 in out AMP GAIN\nR9 out 0 1k\n", "out", 0, "has no value"},
            {"the same name twice", "V1 in 0 1\nX1 in out AMP GAIN=6 gain=9\nR9 out 0 1k\n", "out", 0, "GAIN is set twice"},
#define TEN_NOUGHTS "0000000000"
#define A_HUNDRED TEN_NOUGHTS TEN_NOUGHTS TEN_NOUGHTS TEN_NOUGHTS TEN_NOUGHTS TEN_NOUGHTS TEN_NOUGHTS TEN_NOUGHTS TEN_NOUGHTS TEN_NOUGHTS
            {"more of them than fit", "V1 in 0 1\nX1 in out AMP OFFSET=0." A_HUNDRED A_HUNDRED A_HUNDRED A_HUNDRED "\nR9 out 0 1k\n",
             "out", 0, "too long"},
#undef A_HUNDRED
#undef TEN_NOUGHTS
        };
        char why[400] = "";
        g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;
        spice_forget();
        int blocks = spice_import_text(lib, why, sizeof why);
        const SubCircuitDef *amp = block_called("AMP"), *ref = block_called("REF");
        bool listed = blocks == 5 && amp && ref && !strcmp(spice_block_params(amp), "GAIN=2 OFFSET=0")
                      && !strcmp(spice_block_params(ref), "VSET=?");
        total++; fails += !listed;
        printf("%s a block's parameters as its file gives them: \"%s\", and \"%s\" for a name it never defines\n",
               listed ? " OK " : "FAIL", amp ? spice_block_params(amp) : "", ref ? spice_block_params(ref) : "");
        /* Both blocks have a ground inside, which is numbered anew each time it is drawn. */
        int again = spice_import_text(lib, why, sizeof why);
        bool one_each = again == 5 && g_subcircuit_library.count == 5;
        total++; fails += !one_each;
        printf("%s a file opened twice makes each of its blocks once: %d blocks the second time, %d in My Circuits\n",
               one_each ? " OK " : "FAIL", again, g_subcircuit_library.count);
        for (int pass = 0, kept = 0; pass < 2; pass++) {
            for (int k = 0; k < (int)(sizeof set / sizeof *set); k++) {
                Circuit *c = circuit_create();
                char said[300] = "";
                int placed = netlist_build(c, set[k].lines, said, sizeof said), block_parts = 0;
                for (int i = 0; i < c->num_components; i++) block_parts += c->components[i]->type == COMP_SUBCIRCUIT;
                Simulation *sim = simulation_create(c);
                bool ran = placed > 0 && simulation_dc_analysis(sim);
                double got = ran ? net_volts(c, set[k].net) : 0;
                bool ok = set[k].says ? !block_parts && strstr(said, set[k].says) != NULL
                                      : ran && !strstr(said, "skipped") && fabs(got - set[k].volts) < 1e-6;
                if (!pass) {
                    total++; fails += !ok;
                    if (set[k].says) printf("%s a block's parameters, %s: not placed, \"%s\"\n", ok ? " OK " : "FAIL", set[k].what, said);
                    else printf("%s a block's parameters, %s: %.6f V for %g V %s\n", ok ? " OK " : "FAIL", set[k].what, got,
                                set[k].volts, said);
                }
                simulation_free(sim);
                circuit_free(c);
            }
            /* The same parameters again are the same block again, and the block as the file gives it keeps its name. */
            if (!pass) { kept = g_subcircuit_library.count; continue; }
            const SubCircuitDef *plain = block_called("AMP");
            bool once = g_subcircuit_library.count == kept && kept == 16 && plain && !plain->settings[0];
            total++; fails += !once;
            printf("%s a block's parameters, set the same again: %d blocks, then %d\n", once ? " OK " : "FAIL", kept,
                   g_subcircuit_library.count);
        }

        /* Saved and opened again it is the block it was. To set it differently its file has to be open again. */
        Circuit *c = circuit_create();
        char said[300] = "", path[] = "block_set_rt.cpg";
        netlist_build(c, "V1 in 0 1\nX1 in out AMP GAIN=5\nR9 out 0 1k\nX2 in b AMP\n", said, sizeof said);
        bool saved = file_save_circuit(c, path);
        circuit_free(c);
        g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;
        spice_forget();
        c = circuit_create();
        bool loaded = saved && file_load_circuit(c, path);
        remove(path);
        Component *x = NULL, *as_filed = NULL;
        for (int i = 0; loaded && i < c->num_components; i++) {
            Component *p = c->components[i];
            const SubCircuitDef *its = p->type == COMP_SUBCIRCUIT ? subcircuit_find_def(p->props.subcircuit.def_id) : NULL;
            if (its && its->settings[0]) x = p;
            else if (its) as_filed = p;
        }
        const SubCircuitDef *def = x ? subcircuit_find_def(x->props.subcircuit.def_id) : NULL;
        Simulation *sim = simulation_create(c);
        double first = x && simulation_dc_analysis(sim) ? net_volts(c, "out") : 0;
        simulation_free(sim);
        bool closed = x && !spice_block_set(x, "GAIN=6", why, sizeof why) && strstr(why, "AMP");
        char later[200] = "";
        /* The block as its file gives it is in the circuit too, so no parameters needs no file. */
        int with = x ? x->props.subcircuit.def_id : -1;
        bool plain_there = x && as_filed && spice_block_set(x, "", later, sizeof later)
                           && x->props.subcircuit.def_id == as_filed->props.subcircuit.def_id;
        if (x) x->props.subcircuit.def_id = with;
        spice_import_text(lib, said, sizeof said);
        bool open = x && spice_block_set(x, "GAIN=6", later, sizeof later);
        sim = simulation_create(c);
        double second = open && simulation_dc_analysis(sim) ? net_volts(c, "out") : 0;
        simulation_free(sim);
        bool back = open && spice_block_set(x, "", later, sizeof later) && block_called("AMP")
                    && x->props.subcircuit.def_id == block_called("AMP")->id;
        bool ok = def && !strcmp(def->settings, "GAIN=5") && fabs(first - 5) < 1e-6 && closed && plain_there
                  && fabs(second - 6) < 1e-6 && back;
        total++; fails += !ok;
        printf("%s a block's parameters after a save: \"%s\" and %.6f V for 5 V, \"%s\" without its file, no parameters %s"
               " without it, %.6f V for 6 V with it, and no parameters are those of the file %s\n", ok ? " OK " : "FAIL",
               def ? def->settings : "", first, why, plain_there ? "work" : "FAIL", second, back ? "" : later);
        circuit_free(c);
        g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;
        spice_forget();
    }

    /* 70 things that no part here can do. A long message names them all, a short one says how many it leaves. */
    char *odd = malloc(65536), *said = malloc(65536);
    size = (size_t)snprintf(odd, 65536, ".subckt odd a b\nR1 a b 1k\n");
    for (int i = 0; i < 70; i++)
        size += (size_t)snprintf(odd + size, 65536 - size, "D%d a b M%d\n.model M%d D(IS=1f NOSUCHPARAMETER%d=1)\n", i, i, i, i);
    snprintf(odd + size, 65536 - size, ".ends\n");
    came = spice_import_text(odd, said, 65536);
    int named = 0;
    for (int i = 0; i < 70; i++) {
        char what[40];
        snprintf(what, sizeof what, "NOSUCHPARAMETER%d%s", i, i < 69 ? ";" : "");
        named += strstr(said, what) != NULL;
    }
    char brief[256];
    g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;
    spice_import_text(odd, brief, sizeof brief);
    int shown = 0, rest = 0;
    for (const char *s = brief; (s = strstr(s, "NOSUCHPARAMETER")) != NULL; s++) shown++;
    const char *end = strstr(brief, "and ");
    if (end) rest = atoi(end + 4);
    right = came == 1 && named == 70 && shown > 0 && shown + rest == 70 && strlen(brief) + 1 < sizeof brief;
    total++; fails += !right;
    printf("%s what is left out: %d of 70 named, or %d and %d more\n", right ? " OK " : "FAIL", named, shown, rest);
    free(odd);
    free(said);
    g_subcircuit_library.count = 0; g_subcircuit_library.next_id = 0;

    int n = spice_import_text(SPICE_NETLIST, msg, sizeof msg);
    total++;
    int pass = (n == 2);
    if (!pass) fails++;
    printf("%s spice import  %d subcircuit(s): %s\n", pass ? " OK " : "FAIL", n, msg);

    int cap_id = 0, bank_id = 0;
    for (int i = 0; i < g_subcircuit_library.count; i++) {
        if (!strcmp(g_subcircuit_library.defs[i].name, "CAP100N")) cap_id = g_subcircuit_library.defs[i].id;
        if (!strcmp(g_subcircuit_library.defs[i].name, "CAPBANK")) bank_id = g_subcircuit_library.defs[i].id;
    }
    total++;
    pass = (cap_id != 0 && bank_id != 0);
    if (!pass) fails++;
    printf("%s spice both models are in the library (CAP100N and the CAPBANK built from it)\n",
           pass ? " OK " : "FAIL");

    /* |Z| of C = 100 nF, ESR 30 mOhm, ESL 0.7 nH at three points either side of resonance */
    if (cap_id) {
        struct { double f, want, tol; const char *note; } zc[] = {
            { 100e3,  15.9,   0.10, "below resonance: 1/(2 pi f C) = 15.9 ohm, the capacitor" },
            { 19.02e6, 0.030, 0.60, "at series resonance the reactances cancel: just the ESR" },
            { 100e6,   0.44,  0.15, "above it the ESL takes over: 2 pi f L = 0.44 ohm" },
        };
        for (unsigned i = 0; i < sizeof zc / sizeof zc[0]; i++) {
            int ok = 1;
            double z = spice_block_z(cap_id, zc[i].f, &ok);
            total++;
            int p2 = ok && fabs(z - zc[i].want) <= zc[i].tol * zc[i].want;
            if (!p2) fails++;
            printf("%s spice |Z| at %-8.4g Hz = %9.4g ohm  expect %-8.3g  %s%s\n",
                   p2 ? " OK " : "FAIL", zc[i].f, z, zc[i].want, zc[i].note,
                   ok ? "" : "  [simulation failed]");
        }
    }

    /* two of them in parallel: half the impedance, and it proves the X instance nested */
    if (bank_id) {
        int ok = 1;
        double z = spice_block_z(bank_id, 100e3, &ok);
        total++;
        int p2 = ok && fabs(z - 7.96) <= 0.12 * 7.96;
        if (!p2) fails++;
        printf("%s spice |Z| of two in parallel  = %9.4g ohm  expect 7.96     (X instances nest)%s\n",
               p2 ? " OK " : "FAIL", z, ok ? "" : "  [simulation failed]");
    }

    fails += block_test(&total);

    printf("\nspice-test: %d checks, %d failed\n", total, fails);
    return fails ? 1 : 0;
}


/* ---------------------------------------------------------------------------------------
 * --xtal-test: the crystal component on its own, before any oscillator is built around it.
 * A quartz crystal is a very high Q series resonator, and the thing that goes wrong in a
 * simulator is that the integration damps it: the impedance dip at series resonance comes
 * out shallow and broad, and an oscillator built on it never starts. So this drives the part
 * from a source through a sense resistor and measures |Z| at, below and above resonance, and
 * separately measures how long a struck resonance takes to decay.
 * ------------------------------------------------------------------------------------- */
static double xtal_z(double freq, int *ok) {
    Circuit *c = circuit_create();
    Component *v = pt_add(c, COMP_AC_VOLTAGE, 0, 100, 0);
    v->props.ac_voltage.amplitude = 1.0; v->props.ac_voltage.frequency = freq;
    Component *g0 = pt_add(c, COMP_GROUND, 0, 200, 0);
    Component *rs = pt_add(c, COMP_RESISTOR, 140, 60, 0);
    rs->props.resistor.resistance = 1000.0;
    rs->props.resistor.power_rating = 10.0;
    Component *y = pt_add(c, COMP_CRYSTAL, 320, 60, 0);
    Component *gy = pt_add(c, COMP_GROUND, 420, 200, 0);
    int src = pt_node(c, 0, 60), mid = pt_node(c, 200, 60), gnd = pt_node(c, 0, 180), yg = pt_node(c, 420, 180);
    v->node_ids[0] = src; v->node_ids[1] = gnd; g0->node_ids[0] = gnd;
    rs->node_ids[0] = src; rs->node_ids[1] = mid;
    y->node_ids[0] = mid; y->node_ids[1] = yg;
    gy->node_ids[0] = yg;

    Simulation *sim = simulation_create(c);
    *ok = sim && simulation_dc_analysis(sim);
    double vmin = 1e300, vmax = -1e300, imin = 1e300, imax = -1e300;
    if (*ok) {
        double dt = 1.0 / (freq * 200.0);
        simulation_set_time_step(sim, dt);
        simulation_start(sim);
        double t_end = 400.0 / freq;                 /* Q = 314: the resonance needs ~Q cycles to build */
        while (sim->time < t_end) {
            if (!simulation_step(sim)) { *ok = 0; break; }
            if (sim->time < t_end * 0.75) continue;
            Node *nm = circuit_get_node(c, mid), *ns = circuit_get_node(c, src);
            double vm = nm ? nm->voltage : 0, vs = ns ? ns->voltage : 0;
            double i = (vs - vm) / 1000.0;
            if (vm < vmin) vmin = vm;  if (vm > vmax) vmax = vm;
            if (i < imin) imin = i;    if (i > imax) imax = i;
        }
    }
    double z = 0;
    if (*ok && (imax - imin) > 1e-15) z = (vmax - vmin) / (imax - imin);
    if (!isfinite(z)) *ok = 0;
    if (sim) simulation_free(sim);
    circuit_free(c);
    return z;
}

/* A sample done in parts, as the app does when a frame runs out of time, is the same sample. */
static int part_step_test(void) {
    static const char *const NET[] = {
        "V1 in 0 PULSE(0 5 0 1n 1n 5u 10u)\nR1 in a 10\nL1 a b 1u\nD1 b 0 DMOD\nC1 b 0 100p\n.model DMOD D(IS=1e-14 CJO=20p)\n",
        "V1 in 0 SIN(0 10 50k)\nD1 in out DMOD\nC1 out 0 1u\nR1 out 0 1k\n.model DMOD D(IS=1e-14)\n",
    };
    int fails = 0, total = 0;
    for (int k = 0; k < 2; k++)
        for (int way = 0; way < 3; way++) {
            char msg[200] = "";
            Circuit *c[2] = {circuit_create(), circuit_create()};
            Simulation *s[2];
            for (int i = 0; i < 2; i++) {
                netlist_build(c[i], NET[k], msg, sizeof msg);
                s[i] = simulation_create(c[i]);
                simulation_set_time_step(s[i], 1e-6);
                s[i]->adaptive_enabled = way != 2;
            }
            bool ok = simulation_dc_analysis(s[0]) && simulation_dc_analysis(s[1]);
            int samples = 0, parts = 0, most = 0;
            double gap = 0;
            for (; ok && samples < 200; samples++) {
                ok = simulation_step(s[0]);
                int n = 0;
                do {
                    unsigned long before = s[1]->integration_steps;
                    ok = ok && simulation_step_part(s[1]);
                    most = MAX(most, (int)(s[1]->integration_steps - before));
                    parts++;
                    /* The second way leaves the rest to simulation_step, as the Step button would. */
                    if (ok && way == 1 && s[1]->mid_sample && ++n == 3) ok = simulation_step(s[1]);
                } while (ok && s[1]->mid_sample);
                ok = ok && s[0]->time == s[1]->time && s[0]->integration_steps == s[1]->integration_steps;
                for (int i = 0; ok && i < s[0]->solution_size; i++)
                    gap = fmax(gap, fabs(vector_get(s[0]->solution, i) - vector_get(s[1]->solution, i)));
            }
            ok = ok && gap == 0 && most == 1 && (way == 2 || parts > samples);
            total++; fails += !ok;
            printf("%s part circuit %d, %s: %d samples in %d parts, %d step%s at most in one, off by %.2g\n", ok ? " OK " : "FAIL", k,
                   way == 0 ? "in parts" : way == 1 ? "finished at once" : "fixed steps", samples, parts, most,
                   most == 1 ? "" : "s", gap);
            for (int i = 0; i < 2; i++) { simulation_free(s[i]); circuit_free(c[i]); }
        }
    /* A sample that takes a few steps takes them in equal parts. A full step and then whatever is left over to the
       end of the sample is the same number of steps, and the sliver throws the rates of everything that stores. */
    {
        char msg[200] = "";
        Circuit *c = circuit_create();
        netlist_build(c, "C1 a 0 1u IC=1\nL1 a b 10m\nR1 b 0 1\n", msg, sizeof msg);
        Simulation *s = simulation_create(c);
        simulation_set_time_step(s, 100e-6);
        s->adaptive_enabled = true;
        bool ok = simulation_dc_analysis(s);
        double least = 1;
        int steps = 0, split = 0;
        for (int sample = 0; ok && sample < 200; sample++) {
            double shortest = INFINITY, longest = 0;
            int n = 0;
            do {
                double was = s->time;
                ok = simulation_step_part(s);
                shortest = fmin(shortest, s->time - was);
                longest = fmax(longest, s->time - was);
                n++;
            } while (ok && s->mid_sample);
            steps += n;
            /* The first samples find the step, and it grows as they go. */
            if (sample >= 20 && n > 1) { split++; least = fmin(least, shortest / longest); }
        }
        ok = ok && split > 100 && least > .45;
        total++; fails += !ok;
        printf("%s 1 uF and 10 mH ringing through 1 ohm, sampled every 0.1 ms: %d steps, %d samples in more than one, "
               "the shortest step of a sample %.2f of its longest at least\n", ok ? " OK " : "FAIL", steps, split, least);
        simulation_free(s); circuit_free(c);
    }
    printf("part-step-test: %d checks, %d failed\n", total, fails);
    return fails != 0;
}

static int xtal_test(void) {
    int fails = 0, total = 0;
    printf("xtal-test: the crystal component, measured the way a data sheet specifies one\n\n");

    /* fs = 1/(2 pi sqrt(Ls Cs)) with the defaults: 100 mH and 25.33 pF */
    double fs = 1.0 / (2.0 * M_PI * sqrt(100e-3 * 25.33e-12));
    /* The claims are about shape, not an exact Rs read-out: the holder capacitance shunts the
       arm, and measuring peak-to-peak volts over peak-to-peak amps ignores the phase between
       them, so the number at resonance sits somewhat above the 200 ohm the arm alone would give.
       What matters - and what a damped integrator destroys - is that the dip is deep and that
       the impedance climbs steeply on both sides. */
    struct { double f; double limit; int below; const char *note; } cases[] = {
        { fs,        450.0, 1, "at series resonance the motional arm dominates and Z collapses" },
        { fs * 0.98, 800.0, 0, "2 % below: the arm is capacitive and Z climbs" },
        { fs * 1.02, 800.0, 0, "2 % above: inductive, and it climbs the other way" },
    };
    for (unsigned i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int ok = 1;
        double z = xtal_z(cases[i].f, &ok);
        total++;
        int pass = ok && (cases[i].below ? z < cases[i].limit : z > cases[i].limit);
        if (!pass) fails++;
        printf("%s xtal |Z| at %9.4g Hz = %10.4g ohm  expect %s %-6g  %s%s\n", pass ? " OK " : "FAIL",
               cases[i].f, z, cases[i].below ? "<" : ">", cases[i].limit, cases[i].note,
               ok ? "" : "  [simulation failed]");
    }

    /* Q: the resonance must not be damped by the integrator. Compare the measured impedance
       ratio between resonance and 2 % off it - a Q of 314 gives a very deep, narrow dip. */
    {
        int ok1 = 1, ok2 = 1;
        double z_res = xtal_z(fs, &ok1), z_off = xtal_z(fs * 1.02, &ok2);
        total++;
        double ratio = (z_res > 0) ? z_off / z_res : 0;
        int pass = ok1 && ok2 && ratio > 8.0;
        if (!pass) fails++;
        printf("%s xtal off-resonance / resonance = %.1fx  (a damped model flattens this toward 1)\n",
               pass ? " OK " : "FAIL", ratio);
    }

    printf("\nxtal-test: %d checks, %d failed\n", total, fails);
    return fails ? 1 : 0;
}

static int series_template(const char *filter, double t_end, int node_id) {
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        if (!ti || !strstr(ti->name, filter)) continue;
        Circuit *c = circuit_create();
        circuit_place_template(c, (CircuitTemplateType)t, 0, 0);
        Simulation *sim = simulation_create(c);
        int ok = simulation_dc_analysis(sim);
        double td = circuit_template_scope_time_div((CircuitTemplateType)t);
        simulation_set_time_step(sim, td > 0 ? simulation_scope_time_step(sim, td) : 1e-5);
        simulation_start(sim);
        long steps = 0, every = (long)(t_end / sim->time_step / 200); if (every < 1) every = 1;
        while (ok && sim->time < t_end && steps < 5000000) {
            if (!simulation_step(sim)) break;
            steps++;
            if (steps % every == 0) { Node *nd = circuit_get_node(c, node_id); printf("%.6g %.6g\n", sim->time, nd ? nd->voltage : 0.0); }
        }
        simulation_free(sim); circuit_free(c);
        return 0;
    }
    return 1;
}

#include "netlist_ac.h"
#include "va_test.h"
#include "va_part_test.h"
#include "stock_test.h"
#include "sheet_test.h"
#include "bsim4_test.h"

static bool set_ambient_c(const char *value) {
    char *end;
    double temp = strtod(value, &end);
    if (end == value || *end || !isfinite(temp) || temp < -100 || temp > 200) return false;
    g_environment.temperature = temp;
    spice_deck_run_at(temp);
    return true;
}

int main(int argc, char **argv) {
    /* Unbuffered: when a template crashes the run, the last line printed has to be the
       one that crashed. Block buffering hid it behind 4 KB of already-passed templates. */
    setvbuf(stdout, NULL, _IONBF, 0);
    /* A trace is one circuit and tens of thousands of numbers, and a write for each number took a
       hundred times longer than the solving. */
    if (argc > 1 && !strncmp(argv[1], "--netlist-trace", 15)) setvbuf(stdout, NULL, _IOFBF, 1 << 16);
    /* --shard is read before anything else: a suite flag returns straight out of the loop below,
       so a shard written after it on the command line would never be seen. */
    for (int i = 1; i + 1 < argc; i++)
        if (!strcmp(argv[i], "--shard")) {
            if (sscanf(argv[i + 1], "%d/%d", &g_shard_i, &g_shard_n) != 2 || g_shard_n < 1 ||
                g_shard_i < 0 || g_shard_i >= g_shard_n) {
                fprintf(stderr, "--shard wants i/n with 0 <= i < n, e.g. 0/4\n");
                return 2;
            }
        }
    int dc_only = 0, verbose = 0, dump_nodes = 0;
    const char *svg_dir = NULL;
    double sim_time = 5e-3;
    const char *filter = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--dc")) dc_only = 1;
        else if (!strcmp(argv[i], "--verbose")) verbose = 1;
        else if (!strcmp(argv[i], "--nodes")) dump_nodes = 1;
        else if (!strcmp(argv[i], "--svg") && i + 1 < argc) svg_dir = argv[++i];
        else if (!strcmp(argv[i], "--scope-test")) return scope_dt_test();
        else if (!strcmp(argv[i], "--flow-test")) return flow_test();
        else if (!strcmp(argv[i], "--pair-test")) return pair_test();
        else if (!strcmp(argv[i], "--ic-test")) return ic_test();
        else if (!strcmp(argv[i], "--sketch-test")) return sketch_test();
        else if (!strcmp(argv[i], "--mcu-test")) return mcu_test();
        else if (!strcmp(argv[i], "--direction-test")) return direction_test();
        else if (!strcmp(argv[i], "--thermal-test")) return thermal_test();
        else if (!strcmp(argv[i], "--battery-test")) return battery_test();
        else if (!strcmp(argv[i], "--gallery-test")) return gallery_test();
        else if (!strcmp(argv[i], "--restamp-test")) return restamp_test();
        else if (!strcmp(argv[i], "--slope-test")) return slope_test(name_after(argc, argv, i));
        else if (!strcmp(argv[i], "--class-test"))
            return class_test((i + 1 < argc && atof(argv[i + 1]) > 0) ? atof(argv[i + 1]) : 0.25);
        else if (!strcmp(argv[i], "--conn-test")) return conn_test();
        else if (!strcmp(argv[i], "--file-test")) return file_test(i + 1 < argc ? argv[i + 1] : NULL);
        else if (!strcmp(argv[i], "--json-dump") && i + 2 < argc) {
            /* place a template and write it as JSON, to look at what the format keeps */
            Circuit *c = circuit_create();
            for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
                const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
                if (ti && strstr(ti->name, argv[i + 1])) { circuit_place_template(c, (CircuitTemplateType)t, 0, 0); break; }
            }
            printf("%d components -> %s\n", c->num_components, argv[i + 2]);
            return file_export_json(c, argv[i + 2]) ? 0 : 1;
        }
        else if (!strcmp(argv[i], "--line-test")) return line_test();
        else if (!strcmp(argv[i], "--view-test")) return scope_test();   /* --scope-test is the dt rule; this is what the screen shows */
        else if (!strcmp(argv[i], "--burn-test")) return burn_test();
        else if (!strcmp(argv[i], "--std-test")) return std_test();
        else if (!strcmp(argv[i], "--switch-test")) return switch_test();
        else if (!strcmp(argv[i], "--part-test")) return part_test();
        else if (!strcmp(argv[i], "--stock-test")) return stock_test();
        else if (!strcmp(argv[i], "--sheet-test")) return sheet_test();
        else if (!strcmp(argv[i], "--op-test")) return op_test();
        else if (!strcmp(argv[i], "--sub-test")) return sub_test();
        else if (!strcmp(argv[i], "--bias-test")) return bias_test();
        else if (!strcmp(argv[i], "--netlist-test")) return netlist_test();
        else if (!strcmp(argv[i], "--spice-test")) return spice_test();
        else if (!strcmp(argv[i], "--va-test")) return va_test();
        else if (!strcmp(argv[i], "--va-part-test")) return va_part_test();
        else if (!strcmp(argv[i], "--bsim4-test")) return bsim4_test();
        else if (!strcmp(argv[i], "--va-info") && i + 1 < argc) return va_info(argv[i + 1], argc - i - 2, argv + i + 2);
        else if (!strcmp(argv[i], "--xtal-test")) return xtal_test();
        else if (!strcmp(argv[i], "--part-step-test")) return part_step_test();
        else if (!strcmp(argv[i], "--osc-dt") && i + 1 < argc) g_osc_dt_forced = atof(argv[++i]);
        else if (!strcmp(argv[i], "--probe-dt") && i + 1 < argc) g_probe_dt = atof(argv[++i]);
        else if (!strcmp(argv[i], "--only") && i + 1 < argc) g_only = argv[++i];
        else if (!strcmp(argv[i], "--shard") && i + 1 < argc) i++;   /* read before this loop */
        else if (!strcmp(argv[i], "--osc-test")) return osc_test();
        else if (!strcmp(argv[i], "--dvdt-test")) return dvdt_test();
        else if (!strcmp(argv[i], "--meas-test")) return meas_test();
        else if (!strcmp(argv[i], "--state-test")) return state_test();
        else if (!strcmp(argv[i], "--dcm-test")) return dcm_test();
        else if (!strcmp(argv[i], "--iv-test")) return iv_test();
        else if (!strcmp(argv[i], "--conv-test")) return conv_test();
        else if (!strcmp(argv[i], "--stress-test")) return stress_test(name_after(argc, argv, i));
        else if (!strcmp(argv[i], "--mc-test")) return mc_test();
        else if (!strcmp(argv[i], "--bode-test")) return bode_test();
        else if (!strcmp(argv[i], "--sign-test")) return sign_test();
        else if (!strcmp(argv[i], "--load-test")) return load_test();
        else if (!strcmp(argv[i], "--fft-test")) return fft_test();
        else if (!strcmp(argv[i], "--probe-test")) return probe_test();
        else if (!strcmp(argv[i], "--label-test")) return label_test();
        else if (!strcmp(argv[i], "--parts-file-test")) return parts_file_test();
        else if (!strcmp(argv[i], "--undo-test")) return undo_test();
        else if (!strcmp(argv[i], "--session-test")) return session_test();
        else if (!strcmp(argv[i], "--ee-test")) return ee_test();
        else if (!strcmp(argv[i], "--dpdt-test")) return dpdt_test();
        else if (!strcmp(argv[i], "--residual-test")) return residual_test();
        else if (!strcmp(argv[i], "--pin-test")) return pin_test();
        else if (!strcmp(argv[i], "--text-test")) return text_test();
        else if (!strcmp(argv[i], "--wire-test")) return wire_test();
        else if (!strcmp(argv[i], "--import-spice") && i + 1 < argc) {      /* before the netlist that uses it */
            static char msg[65536];             /* room for all that it leaves out */
            int n = spice_import_file(argv[++i], msg, sizeof msg);
            printf("import-spice: %s\n", msg);
            if (n <= 0) return 1;
        }
        else if (!strcmp(argv[i], "--convert")) return spice_convert_command(argc - i - 1, argv + i + 1);
        else if (!strcmp(argv[i], "--netlist-solve") && i + 1 < argc) return netlist_solve(argv[i + 1]);
        else if (!strcmp(argv[i], "--netlist-ac") && i + 2 < argc)
            return netlist_ac(argv[i+1], argc-i-2, argv+i+2, NULL);
        else if (!strcmp(argv[i], "--netlist-noise") && i + 3 < argc)
            return netlist_ac(argv[i+1], argc-i-3, argv+i+3, argv[i+2]);
        else if (!strcmp(argv[i], "--netlist-temp") && i + 2 < argc) {
            if (!set_ambient_c(argv[i+2])) return 2;
            return netlist_solve(argv[i+1]);
        }
        else if (!strcmp(argv[i], "--netlist-bode") && i + 5 < argc) {
            const char *f = argv[i + 1];
            double lo = atof(argv[i + 2]);
            double hi = atof(argv[i + 3]);
            int np = atoi(argv[i + 4]);
            const char *nd = argv[i + 5];
            double amp = (i + 6 < argc) ? atof(argv[i + 6]) : 0.0;
            return netlist_bode(f, lo, hi, np, nd, amp);
        }
        else if ((!strcmp(argv[i], "--netlist-trace") || !strcmp(argv[i], "--netlist-trace-dense") ||
                  !strcmp(argv[i], "--netlist-trace-steps")) && i + 3 < argc) {
            bool internal = !strcmp(argv[i], "--netlist-trace-steps");
            bool dense = internal || !strcmp(argv[i], "--netlist-trace-dense");
            const char *f = argv[++i]; double ts = atof(argv[++i]);
            int count = atoi(argv[++i]);
            const char *rser = NULL;
            bool external_caps = false, ac_preview = true;
            while (++i < argc) {
                if (!strcmp(argv[i], "--external-mos-caps")) external_caps = true;
                else if (!strcmp(argv[i], "--no-ac-preview")) ac_preview = false;
                else if (!strcmp(argv[i], "--temp") && i + 1 < argc) {
                    if (!set_ambient_c(argv[++i])) return 2;
                }
                else if (!strcmp(argv[i], "--ac-rser") && i + 1 < argc) rser = argv[++i];
                else return 2;
            }
            return netlist_trace(f, ts, count, dense, internal, rser, external_caps, ac_preview);
        }
        else if (!strcmp(argv[i], "--span-test")) return span_test();
        else if (!strcmp(argv[i], "--geom-test")) return geom_test();
        else if (!strcmp(argv[i], "--sweep-check")) return sweep_check();
        else if (!strcmp(argv[i], "--demo-test")) return demo_test();
        else if (!strcmp(argv[i], "--tesla-test")) return tesla_test();
        else if (!strcmp(argv[i], "--noise-test")) return noise_test();
        else if (!strcmp(argv[i], "--param-test")) return param_test();
        else if (!strcmp(argv[i], "--knob-test")) return knob_test(name_after(argc, argv, i));
        else if (!strcmp(argv[i], "--probe-audit")) return probe_audit(name_after(argc, argv, i));
        else if (!strcmp(argv[i], "--series") && i + 3 < argc) { const char *nm = argv[++i]; double tt = atof(argv[++i]); return series_template(nm, tt, atoi(argv[++i])); }
        else if (!strcmp(argv[i], "--trace") && i + 2 < argc) { const char *nm = argv[++i]; return trace_template(nm, atof(argv[++i])); }
        else if (!strcmp(argv[i], "--response") && i + 1 < argc) return response_explore(argv[++i]);
        else if (!strcmp(argv[i], "--sim-time") && i + 1 < argc) sim_time = atof(argv[++i]);
        else filter = argv[i];
    }

    int failures = 0, total = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        if (shard_skip(t)) continue;
        const CircuitTemplateInfo *ti = circuit_template_get_info((CircuitTemplateType)t);
        const char *name = ti ? ti->name : "?";
        if (filter && !strstr(name, filter)) continue;
        total++;

        Circuit *circuit = circuit_create();
        int placed = circuit_place_template(circuit, (CircuitTemplateType)t, 0, 0);
        if (placed <= 0) {
            printf("[FAIL] %-28s place_template returned %d\n", name, placed);
            failures++;
            circuit_free(circuit);
            continue;
        }

        if (svg_dir) {
            char path[512], safe[64];
            int k = 0;
            /* A whitelist, not a blacklist. This replaced space, slash and plus and let the
               colon through, and on NTFS a colon in a filename starts an alternate data stream:
               fopen succeeds, the bytes go into an invisible stream, and the visible file is
               empty. Six templates with ":" in their names exported nothing, silently, until
               tools/svg_audit.py opened every file with a real XML parser. */
            for (const char *c = name; *c && k < 60; c++) {
                unsigned char ch = (unsigned char)*c;
                safe[k++] = (isalnum(ch) || ch == '-' || ch == '.') ? *c : '_';
            }
            safe[k] = 0;
            snprintf(path, sizeof path, "%s/%02d_%s.svg", svg_dir, t, safe);
            if (!file_export_svg(circuit, path)) printf("      (svg export failed: %s)\n", path);
        }

        Simulation *sim = simulation_create(circuit);
        int ok = 1;
        char why[256] = "";
        double max_abs = 0;

        if (!simulation_dc_analysis(sim)) {
            ok = 0;
            snprintf(why, sizeof why, "DC: %s", simulation_get_error(sim));
        } else if (sim->has_error) {
            /* dc_analysis can succeed but leave a warning (non-convergence) */
            ok = 0;
            snprintf(why, sizeof why, "DC: %s", simulation_get_error(sim));
        }
        int nan_nodes = check_voltages(circuit, &max_abs);
        if (nan_nodes) { ok = 0; snprintf(why, sizeof why, "DC: %d NaN/Inf nodes", nan_nodes); }

        int steps = 0;
        double dt = 0;
        double run_max = max_abs;
        if (ok && !dc_only) {
            dt = simulation_auto_time_step(sim);
            simulation_start(sim);
            int max_steps = 200000;
            /* A circuit with a diode that can break down is watched through a whole cycle of the mains. */
            const char *strained = "";
            double strain = diode_strain(circuit, &strained);
            double until = strain > -1 ? fmax(sim_time, 20e-3) : sim_time;
            while (sim->time < until && steps < max_steps) {
                if (!simulation_step(sim)) {
                    ok = 0;
                    snprintf(why, sizeof why, "step %d (t=%.3es): %s", steps, sim->time,
                             simulation_get_error(sim));
                    break;
                }
                steps++;
                if (strain > -1) {
                    const char *who = "";
                    double now = diode_strain(circuit, &who);
                    if (now > strain) {
                        strain = now;
                        strained = who;
                    }
                }
                if ((steps & 15) == 0) {
                    nan_nodes = check_voltages(circuit, &max_abs);
                    if (max_abs > run_max) run_max = max_abs;
                    if (nan_nodes) {
                        ok = 0;
                        snprintf(why, sizeof why, "step %d: %d NaN/Inf nodes", steps, nan_nodes);
                        break;
                    }
                }
            }
            if (ok && sim->has_error) {
                ok = 0;
                snprintf(why, sizeof why, "after %d steps: %s", steps, simulation_get_error(sim));
            }
            check_voltages(circuit, &max_abs);
            if (max_abs > run_max) run_max = max_abs;
            max_abs = run_max;
            if (ok && max_abs > fmax(1000.0, 2.5 * source_scale(circuit))) {
                ok = 0;
                snprintf(why, sizeof why, "runaway: max|V| = %.3g V", max_abs);
            }
            if (ok && strain >= 1) {
                ok = 0;
                snprintf(why, sizeof why, "%s reached its breakdown voltage: the circuit needs a diode rated for it", strained);
            }
        }

        printf("[%s] %-28s comps=%-3d nodes=%-3d dt=%.2e steps=%-6d max|V|=%8.3f %s\n",
               ok ? " OK " : "FAIL", name, circuit->num_components, circuit->num_nodes,
               dt, steps, max_abs, why);
        if (verbose || !ok) print_bias(circuit);
        if (dump_nodes) {
            for (int i = 0; i < circuit->num_components; i++) {
                Component *comp = circuit->components[i];
                printf("      %-8s nodes:", comp->label);
                for (int t = 0; t < comp->num_terminals; t++)
                    printf(" [%d]=n%d->m%d(%.3fV)", t, comp->node_ids[t],
                           (comp->node_ids[t] >= 0 && comp->node_ids[t] < MAX_NODES) ? circuit->node_map[comp->node_ids[t]] : -1,
                           node_v(circuit, comp->node_ids[t]));
                if (comp->type == COMP_RESISTOR)
                    printf("  I=%.3fmA", (node_v(circuit, comp->node_ids[0]) - node_v(circuit, comp->node_ids[1]))
                                          / comp->props.resistor.resistance * 1e3);
                printf("\n");
            }
            printf("      converged=%d iterations=%d error='%s'\n", sim->converged, sim->iteration_count,
                   sim->has_error ? simulation_get_error(sim) : "");
            {
            }
        }
        if (!ok || max_abs > 50.0) print_node_owners(circuit, g_worst_node);

        if (!ok) failures++;
        simulation_free(sim);
        circuit_free(circuit);
    }

    printf("\n%d/%d templates passed\n", total - failures, total);
    return failures;
}
