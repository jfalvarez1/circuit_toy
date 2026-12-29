/**
 * Circuit Playground - Steady-State Cycle Cache Implementation
 */

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "steady.h"
#include "formula.h"

#define STEADY_MAX_BYTES    (24 * 1024 * 1024)
#define STEADY_MAX_SAMPLES  8192
#define STEADY_AUTO_RING    2048
#define STEADY_LOOKS        9       /* cycle ends that are compared: eight cycles, in two halves */
#define STEADY_DC_LOOK      16      /* samples between two looks at a circuit without a cycle */
#define STEADY_DC_SHARE     1e-6    /* what may be left to go at rest, of a value and in volts or amperes */
#define STEADY_DC_FLOOR     1e-9
#define STEADY_ROUNDING     1e-13   /* of a value: what differs when nothing moves */
#define STEADY_CREEP        4e-5    /* a drift that takes a hundred thousand cycles to go as far as is allowed */
#define STEADY_LONG_REST    65536   /* samples without any movement before a circuit that could start is at rest */
#define STEADY_GROWTH       32      /* cycles over which something that has yet to start would show */
#define STEADY_MAX_PERIOD_S 0.25
#define STATE_STRIDE        6

/* Per-component display indicator bits packed into frames_flags[] */
enum {
    SFLAG_SPARK_ARC    = 1u << 0,
    SFLAG_ASW_STATE    = 1u << 1,
    SFLAG_ASW_ARC      = 1u << 2,
    SFLAG_RELAY_ENERG  = 1u << 3,
    SFLAG_DPDT_THROWN  = 1u << 4,
    SFLAG_555_OUT      = 1u << 5,
    SFLAG_GATE_STATE   = 1u << 6
};

/* Per-slot scalar simulation state for exact mid-cycle wake-up at any phase. */
typedef struct {
    double time_at_snap;
    double top;
    double dt_actual;
    double last_step_dt;
    double before_last_dt;
    Swing swing;
    int smooth_steps;
    double solved_to[4];
    bool settle_switches;
    bool settle_corner;
    bool jump_taken;
    double after_jump_dt;
    bool restart_storage;
    double switch_by;
    double jump_by;
    double events_from;
    int events;
    double last_event;
    int retune_countdown;
    int retune_done;
    int retune_looks;
} SteadySlotSim;

/* Per-slot solver & inspector state for each stateful Simulation.parts[] entry. */
typedef struct {
    int comp_id;
    ComponentType type;
    double trap_i_prev, trap_i_solve;
    double cap_vc, cap_vc_solve;
    DeviceHistory history, history_solve;
    double state_w_solve, state_i_solve;
    double tline_ic_prev[2];
    double bjt_vbe_lin, bjt_vbc_lin;
    double driver_be_lin, driver_bc_lin;
    StorageRule storage;
    DeviceCharge charge[DEVICE_CHARGES];
    int charges;
    double charge_solve[DEVICE_CHARGES];
    ThyristorLatch latch, latch_solve;
    double latch_gate_lin, latch_main_lin;
    bool switched, switched_solve, switched_start;
    double switch_due, switch_due_start;
    LogicMemory logic, logic_solve, logic_start;
    double mos_vds_lin, mos_body_lin;
    int sat_last_rail, sat_flips, sat_left, sat_left_at;
    int slew_latch, slew_tried;
    bool fuse_open_solve;
    double varactor_cap;
    double sweep_phase;
    /* Live thermal scalars (without 224-byte smoke particle array) */
    double therm_temp, therm_power, therm_conduction;
    /* Live component-specific props & inspector readouts */
    int op_region;
    double aux_d[10];
    bool aux_b[2];
    uint8_t led_failed_mask;
} SteadyPartSnap;

/* ---- 64-bit FNV-1a helpers (zero padding UB, -0.0 normalized) ---- */

static inline uint64_t fnv_bytes(uint64_t h, const void *data, size_t n) {
    const unsigned char *p = (const unsigned char *)data;
    for (size_t i = 0; i < n; i++) {
        h ^= (uint64_t)p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static inline uint64_t fnv_double(uint64_t h, double v) {
    if (v == 0.0) v = 0.0; /* normalize -0.0 */
    return fnv_bytes(h, &v, sizeof v);
}

static inline uint64_t fnv_float(uint64_t h, float v) {
    if (v == 0.0f) v = 0.0f; /* normalize -0.0f */
    return fnv_bytes(h, &v, sizeof v);
}

static inline uint64_t fnv_int(uint64_t h, int v) {
    return fnv_bytes(h, &v, sizeof v);
}

static inline uint64_t fnv_u64(uint64_t h, uint64_t v) {
    return fnv_bytes(h, &v, sizeof v);
}

static inline uint64_t fnv_bool(uint64_t h, bool v) {
    unsigned char b = v ? 1u : 0u;
    return fnv_bytes(h, &b, 1);
}

static uint64_t fnv_strn(uint64_t h, const char *s, size_t maxlen) {
    size_t n = 0;
    while (n < maxlen && s[n] != '\0') n++;
    h = fnv_int(h, (int)n);
    return n > 0 ? fnv_bytes(h, s, n) : h;
}

static uint64_t fnv_sweep(uint64_t h, const SweepConfig *sw) {
    h = fnv_bool(h, sw->enabled);
    if (!sw->enabled) return h;
    h = fnv_int(h, (int)sw->mode);
    h = fnv_double(h, sw->start_value);
    h = fnv_double(h, sw->end_value);
    h = fnv_double(h, sw->sweep_time);
    h = fnv_int(h, sw->num_steps);
    h = fnv_bool(h, sw->repeat);
    h = fnv_bool(h, sw->bidirectional);
    return h;
}

static uint64_t fnv_bsim3_card(uint64_t h, const Bsim3Card *card) {
#define X(name, value) h = fnv_double(h, card->name);
    BSIM3_VALUES(X)
#undef X
    return h;
}

/* Hash all static/user-editable configuration of a component explicitly field-by-field
 * (zero struct/union padding bytes read, -0.0 normalized, strings bounded by NUL). */
static uint64_t hash_component_config(uint64_t h, const Component *c) {
    h = fnv_int(h, c->id);
    h = fnv_int(h, (int)c->type);
    h = fnv_float(h, c->x);
    h = fnv_float(h, c->y);
    h = fnv_int(h, c->rotation);
    h = fnv_int(h, c->num_terminals);
    for (int k = 0; k < c->num_terminals && k < MAX_TERMINALS; k++)
        h = fnv_int(h, c->node_ids[k]);
    h = fnv_strn(h, c->label, sizeof c->label);
    h = fnv_strn(h, c->part, sizeof c->part);
    h = fnv_bool(h, c->thermal.failed);

    switch (c->type) {
        case COMP_DC_VOLTAGE:
        case COMP_7805:
            h = fnv_double(h, c->props.dc_voltage.voltage);
            h = fnv_double(h, c->props.dc_voltage.r_series);
            h = fnv_bool(h, c->props.dc_voltage.ideal);
            h = fnv_sweep(h, &c->props.dc_voltage.voltage_sweep);
            break;
        case COMP_AC_VOLTAGE:
        case COMP_VCO:
            h = fnv_double(h, c->props.ac_voltage.amplitude);
            h = fnv_double(h, c->props.ac_voltage.frequency);
            h = fnv_double(h, c->props.ac_voltage.phase);
            h = fnv_double(h, c->props.ac_voltage.offset);
            h = fnv_double(h, c->props.ac_voltage.r_series);
            h = fnv_bool(h, c->props.ac_voltage.ideal);
            h = fnv_sweep(h, &c->props.ac_voltage.amplitude_sweep);
            h = fnv_sweep(h, &c->props.ac_voltage.frequency_sweep);
            h = fnv_double(h, c->props.ac_voltage.hz_per_volt);
            h = fnv_double(h, c->props.ac_voltage.ac_magnitude);
            h = fnv_bool(h, c->props.ac_voltage.has_ac_magnitude);
            break;
        case COMP_DC_CURRENT:
            h = fnv_double(h, c->props.dc_current.current);
            h = fnv_double(h, c->props.dc_current.r_parallel);
            h = fnv_bool(h, c->props.dc_current.ideal);
            h = fnv_sweep(h, &c->props.dc_current.current_sweep);
            break;
        case COMP_AC_CURRENT:
            h = fnv_double(h, c->props.ac_current.amplitude);
            h = fnv_double(h, c->props.ac_current.frequency);
            h = fnv_double(h, c->props.ac_current.phase);
            h = fnv_double(h, c->props.ac_current.offset);
            h = fnv_double(h, c->props.ac_current.r_parallel);
            h = fnv_bool(h, c->props.ac_current.ideal);
            h = fnv_double(h, c->props.ac_current.ac_magnitude);
            h = fnv_bool(h, c->props.ac_current.has_ac_magnitude);
            break;
        case COMP_RESISTOR:
        case COMP_LOAD_HP:
            h = fnv_double(h, c->props.resistor.resistance);
            h = fnv_double(h, c->props.resistor.tolerance);
            h = fnv_double(h, c->props.resistor.power_rating);
            h = fnv_bool(h, c->props.resistor.high_power);
            h = fnv_double(h, c->props.resistor.temp_coeff);
            h = fnv_double(h, c->props.resistor.temp);
            h = fnv_bool(h, c->props.resistor.ideal);
            break;
        case COMP_CAPACITOR:
            h = fnv_double(h, c->props.capacitor.capacitance);
            h = fnv_double(h, c->props.capacitor.voltage);
            h = fnv_double(h, c->props.capacitor.esr);
            h = fnv_double(h, c->props.capacitor.esl);
            h = fnv_double(h, c->props.capacitor.leakage);
            h = fnv_double(h, c->props.capacitor.v_half);
            h = fnv_bool(h, c->props.capacitor.ideal);
            h = fnv_bool(h, c->props.capacitor.force_zero);
            h = fnv_bool(h, c->props.capacitor.neutral_plates);
            h = fnv_bool(h, c->props.capacitor.trapezoidal);
            h = fnv_bool(h, c->props.capacitor.smooth_bias);
            for (int i = 0; i < 3; i++) {
                h = fnv_double(h, c->props.capacitor.loss_r[i]);
                h = fnv_double(h, c->props.capacitor.loss_hz[i]);
            }
            break;
        case COMP_CAPACITOR_ELEC:
            h = fnv_double(h, c->props.capacitor_elec.capacitance);
            h = fnv_double(h, c->props.capacitor_elec.max_voltage);
            h = fnv_double(h, c->props.capacitor_elec.esr);
            h = fnv_double(h, c->props.capacitor_elec.leakage);
            h = fnv_bool(h, c->props.capacitor_elec.ideal);
            break;
        case COMP_INDUCTOR:
            h = fnv_double(h, c->props.inductor.inductance);
            h = fnv_double(h, c->props.inductor.dcr);
            h = fnv_double(h, c->props.inductor.i_sat);
            h = fnv_bool(h, c->props.inductor.ideal);
            h = fnv_bool(h, c->props.inductor.zero_start);
            h = fnv_bool(h, c->props.inductor.trapezoidal);
            h = fnv_double(h, c->props.inductor.sat_floor);
            h = fnv_double(h, c->props.inductor.r_parallel);
            h = fnv_double(h, c->props.inductor.i_coerc);
            break;
        case COMP_DIODE:
        case COMP_PHOTODIODE:
        case COMP_TUNNEL_DIODE:
        case COMP_VARACTOR:
            h = fnv_double(h, c->props.diode.is);      h = fnv_double(h, c->props.diode.vt);
            h = fnv_double(h, c->props.diode.n);       h = fnv_double(h, c->props.diode.bv);
            h = fnv_double(h, c->props.diode.ibv);     h = fnv_double(h, c->props.diode.cjo);
            h = fnv_bool(h, c->props.diode.ideal);     h = fnv_double(h, c->props.diode.vj);
            h = fnv_double(h, c->props.diode.grading); h = fnv_double(h, c->props.diode.tt);
            h = fnv_double(h, c->props.diode.vbr);     h = fnv_double(h, c->props.diode.ibr);
            h = fnv_double(h, c->props.diode.nbr);     h = fnv_double(h, c->props.diode.ikf);
            h = fnv_double(h, c->props.diode.isr);     h = fnv_double(h, c->props.diode.nr);
            h = fnv_double(h, c->props.diode.eg);      h = fnv_double(h, c->props.diode.xti);
            h = fnv_double(h, c->props.diode.tnom);    h = fnv_double(h, c->props.diode.ibl);
            h = fnv_double(h, c->props.diode.nbl);     h = fnv_double(h, c->props.diode.tbv1);
            h = fnv_double(h, c->props.diode.tbv2);    h = fnv_double(h, c->props.diode.t_abs);
            h = fnv_double(h, c->props.diode.light);   h = fnv_double(h, c->props.diode.watts);
            h = fnv_double(h, c->props.diode.kf);      h = fnv_double(h, c->props.diode.af);
            for (int i = 0; i < 5; i++) h = fnv_double(h, c->props.diode.tunnel[i]);
            break;
        case COMP_ZENER:
        case COMP_TL431:
            h = fnv_double(h, c->props.zener.is);      h = fnv_double(h, c->props.zener.vt);
            h = fnv_double(h, c->props.zener.n);       h = fnv_double(h, c->props.zener.vz);
            h = fnv_double(h, c->props.zener.rz);      h = fnv_double(h, c->props.zener.iz_test);
            h = fnv_bool(h, c->props.zener.ideal);
            h = fnv_bool(h, c->props.zener.series_breakdown);
            break;
        case COMP_SCHOTTKY:
            h = fnv_double(h, c->props.schottky.is);   h = fnv_double(h, c->props.schottky.vt);
            h = fnv_double(h, c->props.schottky.n);    h = fnv_double(h, c->props.schottky.vf);
            h = fnv_double(h, c->props.schottky.cjo);  h = fnv_bool(h, c->props.schottky.ideal);
            h = fnv_double(h, c->props.schottky.bv);   h = fnv_double(h, c->props.schottky.ibv);
            break;
        case COMP_LED:
            h = fnv_double(h, c->props.led.is);        h = fnv_double(h, c->props.led.vt);
            h = fnv_double(h, c->props.led.n);         h = fnv_double(h, c->props.led.vf);
            h = fnv_double(h, c->props.led.max_current);
            h = fnv_double(h, c->props.led.wavelength);
            h = fnv_bool(h, c->props.led.ideal);       h = fnv_int(h, c->props.led.color);
            break;
        case COMP_NPN_BJT: case COMP_PNP_BJT:
        case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
            h = fnv_double(h, c->props.bjt.bf);    h = fnv_double(h, c->props.bjt.is);
            h = fnv_double(h, c->props.bjt.vaf);   h = fnv_double(h, c->props.bjt.nf);
            h = fnv_double(h, c->props.bjt.br);    h = fnv_double(h, c->props.bjt.var);
            h = fnv_double(h, c->props.bjt.nr);    h = fnv_double(h, c->props.bjt.ise);
            h = fnv_double(h, c->props.bjt.isc);   h = fnv_double(h, c->props.bjt.tf);
            h = fnv_double(h, c->props.bjt.tr);    h = fnv_double(h, c->props.bjt.cje);
            h = fnv_double(h, c->props.bjt.cjc);   h = fnv_double(h, c->props.bjt.vje);
            h = fnv_double(h, c->props.bjt.vjc);   h = fnv_double(h, c->props.bjt.temp);
            h = fnv_bool(h, c->props.bjt.ideal);   h = fnv_double(h, c->props.bjt.rb);
            h = fnv_double(h, c->props.bjt.ikf);   h = fnv_double(h, c->props.bjt.ikr);
            h = fnv_double(h, c->props.bjt.power_rating);
            h = fnv_double(h, c->props.bjt.fixed_vt);
            h = fnv_double(h, c->props.bjt.rc);    h = fnv_double(h, c->props.bjt.mjc);
            h = fnv_double(h, c->props.bjt.xti);   h = fnv_double(h, c->props.bjt.xtb);
            h = fnv_double(h, c->props.bjt.ne);    h = fnv_double(h, c->props.bjt.nc);
            h = fnv_double(h, c->props.bjt.var_rev); h = fnv_double(h, c->props.bjt.mje);
            h = fnv_double(h, c->props.bjt.rbm);   h = fnv_double(h, c->props.bjt.xtf);
            h = fnv_double(h, c->props.bjt.vtf);   h = fnv_double(h, c->props.bjt.itf);
            h = fnv_double(h, c->props.bjt.eg);    h = fnv_double(h, c->props.bjt.tnom);
            h = fnv_double(h, c->props.bjt.irb);   h = fnv_double(h, c->props.bjt.nk);
            h = fnv_double(h, c->props.bjt.bv_ebo);h = fnv_double(h, c->props.bjt.bv_cbo);
            h = fnv_double(h, c->props.bjt.ib_cbo);h = fnv_double(h, c->props.bjt.av_n);
            h = fnv_double(h, c->props.bjt.kf);    h = fnv_double(h, c->props.bjt.af);
            break;
        case COMP_NMOS: case COMP_PMOS:
            h = fnv_double(h, c->props.mosfet.vth);   h = fnv_double(h, c->props.mosfet.kp);
            h = fnv_double(h, c->props.mosfet.lambda);h = fnv_double(h, c->props.mosfet.w);
            h = fnv_double(h, c->props.mosfet.l);     h = fnv_double(h, c->props.mosfet.tox);
            h = fnv_double(h, c->props.mosfet.gamma); h = fnv_double(h, c->props.mosfet.phi);
            h = fnv_double(h, c->props.mosfet.nsub);  h = fnv_double(h, c->props.mosfet.cgso);
            h = fnv_double(h, c->props.mosfet.cgdo);  h = fnv_double(h, c->props.mosfet.cgbo);
            h = fnv_double(h, c->props.mosfet.cj);    h = fnv_double(h, c->props.mosfet.temp);
            h = fnv_bool(h, c->props.mosfet.ideal);
            h = fnv_bool(h, c->props.mosfet.source_on_top);
            h = fnv_bool(h, c->props.mosfet.external_gate_caps);
            h = fnv_bool(h, c->props.mosfet.fixed_gate_caps);
            h = fnv_double(h, c->props.mosfet.cgs);   h = fnv_double(h, c->props.mosfet.cgd);
            h = fnv_double(h, c->props.mosfet.cds);   h = fnv_double(h, c->props.mosfet.cgd0);
            h = fnv_double(h, c->props.mosfet.vgd);   h = fnv_double(h, c->props.mosfet.cds0);
            h = fnv_double(h, c->props.mosfet.vds);   h = fnv_double(h, c->props.mosfet.rd);
            h = fnv_double(h, c->props.mosfet.rd_tc); h = fnv_double(h, c->props.mosfet.body_rs);
            h = fnv_double(h, c->props.mosfet.body_tt);
            for (int i = 0; i < THERMAL_POLES; i++) {
                h = fnv_double(h, c->props.mosfet.poles[i].r);
                h = fnv_double(h, c->props.mosfet.poles[i].c);
            }
            h = fnv_double(h, c->props.mosfet.tnom);  h = fnv_double(h, c->props.mosfet.soft);
            h = fnv_double(h, c->props.mosfet.mtriode);h = fnv_double(h, c->props.mosfet.cgd_a);
            h = fnv_double(h, c->props.mosfet.vth_tc);h = fnv_double(h, c->props.mosfet.theta);
            h = fnv_double(h, c->props.mosfet.t_abs); h = fnv_double(h, c->props.mosfet.v_sat);
            h = fnv_double(h, c->props.mosfet.body_factor);
            h = fnv_double(h, c->props.mosfet.feedback);
            h = fnv_bool(h, c->props.mosfet.depletes);
            h = fnv_double(h, c->props.mosfet.body_is);
            h = fnv_double(h, c->props.mosfet.bv);    h = fnv_double(h, c->props.mosfet.bv_tc);
            h = fnv_double(h, c->props.mosfet.kf);    h = fnv_double(h, c->props.mosfet.af);
            break;
        case COMP_MOS_BSIM3:
            h = fnv_double(h, c->props.bsim3.w);      h = fnv_double(h, c->props.bsim3.l);
            h = fnv_double(h, c->props.bsim3.many);   h = fnv_bool(h, c->props.bsim3.pmos);
            h = fnv_bool(h, c->props.bsim3.gate_only);h = fnv_double(h, c->props.bsim3.gate_vto);
            h = fnv_double(h, c->props.bsim3.gate_gamma);
            h = fnv_double(h, c->props.bsim3.gate_phi);
            h = fnv_bsim3_card(h, &c->props.bsim3.card);
            break;
        case COMP_NJFET: case COMP_PJFET:
            h = fnv_double(h, c->props.jfet.idss);    h = fnv_double(h, c->props.jfet.vp);
            h = fnv_double(h, c->props.jfet.lambda);  h = fnv_double(h, c->props.jfet.beta);
            h = fnv_double(h, c->props.jfet.temp);    h = fnv_bool(h, c->props.jfet.ideal);
            h = fnv_double(h, c->props.jfet.gain);    h = fnv_double(h, c->props.jfet.turn_on);
            h = fnv_bool(h, c->props.jfet.bare);
            h = fnv_double(h, c->props.jfet.kf);      h = fnv_double(h, c->props.jfet.af);
            break;
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL: case COMP_OTA:
            h = fnv_double(h, c->props.opamp.gain);      h = fnv_double(h, c->props.opamp.voffset);
            h = fnv_double(h, c->props.opamp.vmax);      h = fnv_double(h, c->props.opamp.vmin);
            h = fnv_double(h, c->props.opamp.gbw);       h = fnv_double(h, c->props.opamp.slew_rate);
            h = fnv_double(h, c->props.opamp.r_in);      h = fnv_double(h, c->props.opamp.r_out);
            h = fnv_double(h, c->props.opamp.i_bias);    h = fnv_double(h, c->props.opamp.cmrr);
            h = fnv_bool(h, c->props.opamp.rail_to_rail);h = fnv_bool(h, c->props.opamp.ideal);
            h = fnv_bool(h, c->props.opamp.trapezoidal);
            h = fnv_double(h, c->props.opamp.i_source);  h = fnv_double(h, c->props.opamp.i_sink);
            h = fnv_double(h, c->props.opamp.head_hi);   h = fnv_double(h, c->props.opamp.head_lo);
            h = fnv_double(h, c->props.opamp.c_diff);    h = fnv_double(h, c->props.opamp.c_cm);
            h = fnv_double(h, c->props.opamp.weak_sink); h = fnv_double(h, c->props.opamp.i_bias_85);
            h = fnv_double(h, c->props.opamp.i_bias_125);h = fnv_double(h, c->props.opamp.i_short_1v8);
            h = fnv_double(h, c->props.opamp.recovery);  h = fnv_double(h, c->props.opamp.recovery_low);
            h = fnv_bool(h, c->props.opamp.separate_low);h = fnv_bool(h, c->props.opamp.recovery_cm);
            h = fnv_double(h, c->props.opamp.recovery_knee);
            h = fnv_double(h, c->props.opamp.recovery_deep);
            h = fnv_double(h, c->props.opamp.recovery_span);
            h = fnv_bool(h, c->props.opamp.recovery_supply);
            h = fnv_double(h, c->props.opamp.recovery_slew);
            h = fnv_double(h, c->props.opamp.swing_r);   h = fnv_double(h, c->props.opamp.crossover_i);
            h = fnv_double(h, c->props.opamp.offset_tc); h = fnv_double(h, c->props.opamp.iq);
            h = fnv_double(h, c->props.opamp.package.r); h = fnv_double(h, c->props.opamp.package.c);
            h = fnv_double(h, c->props.opamp.limit_tc_delta);
            h = fnv_double(h, c->props.opamp.f_p2);
            break;
        case COMP_CRYSTAL:
            h = fnv_double(h, c->props.crystal.ls); h = fnv_double(h, c->props.crystal.cs);
            h = fnv_double(h, c->props.crystal.rs); h = fnv_double(h, c->props.crystal.cp);
            h = fnv_bool(h, c->props.crystal.ideal);
            break;
        case COMP_SQUARE_WAVE:
            h = fnv_double(h, c->props.square_wave.amplitude);
            h = fnv_double(h, c->props.square_wave.frequency);
            h = fnv_double(h, c->props.square_wave.phase);
            h = fnv_double(h, c->props.square_wave.offset);
            h = fnv_double(h, c->props.square_wave.duty);
            h = fnv_double(h, c->props.square_wave.rise_time);
            h = fnv_double(h, c->props.square_wave.fall_time);
            h = fnv_double(h, c->props.square_wave.r_series);
            h = fnv_bool(h, c->props.square_wave.ideal);
            h = fnv_sweep(h, &c->props.square_wave.amplitude_sweep);
            h = fnv_sweep(h, &c->props.square_wave.frequency_sweep);
            break;
        case COMP_TRIANGLE_WAVE:
            h = fnv_double(h, c->props.triangle_wave.amplitude);
            h = fnv_double(h, c->props.triangle_wave.frequency);
            h = fnv_double(h, c->props.triangle_wave.phase);
            h = fnv_double(h, c->props.triangle_wave.offset);
            h = fnv_double(h, c->props.triangle_wave.r_series);
            h = fnv_bool(h, c->props.triangle_wave.ideal);
            h = fnv_sweep(h, &c->props.triangle_wave.amplitude_sweep);
            h = fnv_sweep(h, &c->props.triangle_wave.frequency_sweep);
            break;
        case COMP_SAWTOOTH_WAVE:
            h = fnv_double(h, c->props.sawtooth_wave.amplitude);
            h = fnv_double(h, c->props.sawtooth_wave.frequency);
            h = fnv_double(h, c->props.sawtooth_wave.phase);
            h = fnv_double(h, c->props.sawtooth_wave.offset);
            h = fnv_double(h, c->props.sawtooth_wave.r_series);
            h = fnv_bool(h, c->props.sawtooth_wave.ideal);
            h = fnv_sweep(h, &c->props.sawtooth_wave.amplitude_sweep);
            h = fnv_sweep(h, &c->props.sawtooth_wave.frequency_sweep);
            break;
        case COMP_PULSE_SOURCE: case COMP_PULSE_CURRENT:
            h = fnv_double(h, c->props.pulse_source.v_low);
            h = fnv_double(h, c->props.pulse_source.v_high);
            h = fnv_double(h, c->props.pulse_source.delay);
            h = fnv_double(h, c->props.pulse_source.rise_time);
            h = fnv_double(h, c->props.pulse_source.fall_time);
            h = fnv_double(h, c->props.pulse_source.pulse_width);
            h = fnv_double(h, c->props.pulse_source.period);
            h = fnv_double(h, c->props.pulse_source.r_series);
            h = fnv_bool(h, c->props.pulse_source.ideal);
            h = fnv_bool(h, c->props.pulse_source.spice_timing);
            h = fnv_double(h, c->props.pulse_source.ac_magnitude);
            break;
        case COMP_PWM_SOURCE:
            h = fnv_double(h, c->props.pwm_source.amplitude);
            h = fnv_double(h, c->props.pwm_source.frequency);
            h = fnv_double(h, c->props.pwm_source.duty);
            h = fnv_double(h, c->props.pwm_source.offset);
            h = fnv_double(h, c->props.pwm_source.r_series);
            h = fnv_bool(h, c->props.pwm_source.ideal);
            break;
        case COMP_CLOCK:
            h = fnv_double(h, c->props.clock.frequency);
            h = fnv_double(h, c->props.clock.v_low);
            h = fnv_double(h, c->props.clock.v_high);
            h = fnv_double(h, c->props.clock.duty);
            h = fnv_bool(h, c->props.clock.ideal);
            break;
        case COMP_SOURCE_3PH:
            h = fnv_double(h, c->props.source_3ph.v_peak);
            h = fnv_double(h, c->props.source_3ph.frequency);
            h = fnv_double(h, c->props.source_3ph.phase);
            h = fnv_double(h, c->props.source_3ph.r_series);
            h = fnv_double(h, c->props.source_3ph.l_series);
            break;
        case COMP_POTENTIOMETER:
            h = fnv_double(h, c->props.potentiometer.resistance);
            h = fnv_double(h, c->props.potentiometer.wiper_pos);
            h = fnv_double(h, c->props.potentiometer.tolerance);
            h = fnv_int(h, c->props.potentiometer.taper);
            h = fnv_bool(h, c->props.potentiometer.ideal);
            break;
        case COMP_PHOTORESISTOR:
            h = fnv_double(h, c->props.photoresistor.r_dark);
            h = fnv_double(h, c->props.photoresistor.r_light);
            h = fnv_double(h, c->props.photoresistor.light_level);
            h = fnv_double(h, c->props.photoresistor.gamma);
            h = fnv_bool(h, c->props.photoresistor.ideal);
            break;
        case COMP_THERMISTOR:
            h = fnv_double(h, c->props.thermistor.r_25);
            h = fnv_double(h, c->props.thermistor.beta);
            h = fnv_double(h, c->props.thermistor.temp);
            h = fnv_int(h, c->props.thermistor.type);
            h = fnv_bool(h, c->props.thermistor.ideal);
            break;
        case COMP_FUSE:
            h = fnv_double(h, c->props.fuse.rating);
            h = fnv_double(h, c->props.fuse.resistance);
            h = fnv_double(h, c->props.fuse.i2t);
            h = fnv_bool(h, c->props.fuse.blown);
            h = fnv_bool(h, c->props.fuse.ideal);
            break;
        case COMP_VCVS: case COMP_VCCS: case COMP_CCVS: case COMP_CCCS:
            h = fnv_double(h, c->props.controlled_source.gain);
            h = fnv_double(h, c->props.controlled_source.r_in);
            h = fnv_bool(h, c->props.controlled_source.ideal);
            break;
        case COMP_SCR:
            h = fnv_double(h, c->props.scr.vgt); h = fnv_double(h, c->props.scr.igt);
            h = fnv_double(h, c->props.scr.ih);  h = fnv_double(h, c->props.scr.vf);
            h = fnv_bool(h, c->props.scr.ideal);
            break;
        case COMP_TRIAC:
            h = fnv_double(h, c->props.triac.vgt); h = fnv_double(h, c->props.triac.igt);
            h = fnv_double(h, c->props.triac.ih);  h = fnv_double(h, c->props.triac.vf);
            h = fnv_bool(h, c->props.triac.ideal);
            break;
        case COMP_DIAC:
            h = fnv_double(h, c->props.diac.vbo); h = fnv_double(h, c->props.diac.vf);
            h = fnv_bool(h, c->props.diac.ideal);
            break;
        case COMP_UJT:
            h = fnv_double(h, c->props.ujt.eta);  h = fnv_double(h, c->props.ujt.rbb);
            h = fnv_double(h, c->props.ujt.tc);   h = fnv_double(h, c->props.ujt.is);
            h = fnv_double(h, c->props.ujt.n);    h = fnv_double(h, c->props.ujt.rs);
            h = fnv_double(h, c->props.ujt.a1);   h = fnv_double(h, c->props.ujt.a2);
            h = fnv_double(h, c->props.ujt.tau);
            break;
        case COMP_NOT_GATE: case COMP_AND_GATE: case COMP_OR_GATE:
        case COMP_NAND_GATE: case COMP_NOR_GATE: case COMP_XOR_GATE:
        case COMP_XNOR_GATE: case COMP_BUFFER: case COMP_TRISTATE_BUF:
        case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF:
        case COMP_D_FLIPFLOP: case COMP_JK_FLIPFLOP: case COMP_T_FLIPFLOP:
        case COMP_SR_LATCH: case COMP_MUX_2TO1: case COMP_DEMUX_1TO2:
        case COMP_DECODER: case COMP_HALF_ADDER: case COMP_FULL_ADDER:
        case COMP_ADC: case COMP_DAC:
            h = fnv_double(h, c->props.logic_gate.v_low);
            h = fnv_double(h, c->props.logic_gate.v_high);
            h = fnv_double(h, c->props.logic_gate.v_threshold);
            h = fnv_double(h, c->props.logic_gate.r_out);
            h = fnv_double(h, c->props.logic_gate.prop_delay);
            h = fnv_int(h, c->props.logic_gate.num_inputs);
            h = fnv_bool(h, c->props.logic_gate.ideal);
            break;
        case COMP_LOGIC_INPUT:
            h = fnv_bool(h, c->props.logic_input.state);
            h = fnv_double(h, c->props.logic_input.v_low);
            h = fnv_double(h, c->props.logic_input.v_high);
            h = fnv_double(h, c->props.logic_input.r_out);
            break;
        case COMP_LOGIC_OUTPUT:
            h = fnv_double(h, c->props.logic_output.v_threshold);
            break;
        case COMP_555_TIMER:
            h = fnv_double(h, c->props.timer_555.r1);
            h = fnv_double(h, c->props.timer_555.r2);
            h = fnv_double(h, c->props.timer_555.c);
            h = fnv_int(h, c->props.timer_555.mode);
            h = fnv_double(h, c->props.timer_555.vcc);
            h = fnv_bool(h, c->props.timer_555.ideal);
            break;
        case COMP_RELAY:
            h = fnv_double(h, c->props.relay.v_coil);
            h = fnv_double(h, c->props.relay.r_coil);
            h = fnv_double(h, c->props.relay.l_coil);
            h = fnv_double(h, c->props.relay.i_pickup);
            h = fnv_double(h, c->props.relay.i_dropout);
            h = fnv_double(h, c->props.relay.r_contact_on);
            h = fnv_double(h, c->props.relay.r_contact_off);
            h = fnv_bool(h, c->props.relay.ideal);
            break;
        case COMP_ANALOG_SWITCH:
            h = fnv_double(h, c->props.analog_switch.v_on);
            h = fnv_double(h, c->props.analog_switch.v_off);
            h = fnv_double(h, c->props.analog_switch.r_on);
            h = fnv_double(h, c->props.analog_switch.r_off);
            h = fnv_bool(h, c->props.analog_switch.manual);
            if (c->props.analog_switch.manual)
                h = fnv_bool(h, c->props.analog_switch.state);
            h = fnv_bool(h, c->props.analog_switch.ideal);
            h = fnv_bool(h, c->props.analog_switch.at_zero);
            break;
        case COMP_DPDT_DRIVEN: case COMP_SPDT_DRIVEN:
            h = fnv_double(h, c->props.dpdt_driven.v_on);
            h = fnv_double(h, c->props.dpdt_driven.r_on);
            h = fnv_double(h, c->props.dpdt_driven.r_off);
            h = fnv_bool(h, c->props.dpdt_driven.ideal);
            break;
        case COMP_VOLTMETER: case COMP_WATTMETER:
            h = fnv_double(h, c->props.voltmeter.r_in);
            h = fnv_bool(h, c->props.voltmeter.ideal);
            break;
        case COMP_AMMETER:
            h = fnv_double(h, c->props.ammeter.r_shunt);
            h = fnv_bool(h, c->props.ammeter.ideal);
            h = fnv_double(h, c->props.ammeter.average_period);
            break;
        case COMP_LAMP:
            h = fnv_double(h, c->props.lamp.power_rating);
            h = fnv_double(h, c->props.lamp.voltage_rating);
            h = fnv_bool(h, c->props.lamp.ideal);
            h = fnv_double(h, c->props.lamp.filament_k);
            break;
        case COMP_SPST_SWITCH:
            h = fnv_bool(h, c->props.switch_spst.closed);
            h = fnv_double(h, c->props.switch_spst.r_on);
            h = fnv_double(h, c->props.switch_spst.r_off);
            h = fnv_bool(h, c->props.switch_spst.momentary);
            h = fnv_bool(h, c->props.switch_spst.default_closed);
            break;
        case COMP_SPDT_SWITCH: case COMP_DPDT_SWITCH:
            h = fnv_int(h, c->props.switch_spdt.position);
            h = fnv_double(h, c->props.switch_spdt.r_on);
            h = fnv_double(h, c->props.switch_spdt.r_off);
            h = fnv_bool(h, c->props.switch_spdt.momentary);
            h = fnv_int(h, c->props.switch_spdt.default_pos);
            break;
        case COMP_PUSH_BUTTON:
            h = fnv_bool(h, c->props.push_button.pressed);
            h = fnv_double(h, c->props.push_button.r_on);
            h = fnv_double(h, c->props.push_button.r_off);
            break;
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT:
            h = fnv_double(h, c->props.transformer.l_primary);
            h = fnv_double(h, c->props.transformer.turns_ratio);
            h = fnv_double(h, c->props.transformer.coupling);
            h = fnv_double(h, c->props.transformer.r_primary);
            h = fnv_double(h, c->props.transformer.r_secondary);
            h = fnv_int(h, c->props.transformer.n_primary);
            h = fnv_int(h, c->props.transformer.n_secondary);
            h = fnv_bool(h, c->props.transformer.ideal);
            h = fnv_bool(h, c->props.transformer.center_tap);
            h = fnv_double(h, c->props.transformer.l_leak);
            h = fnv_double(h, c->props.transformer.r_core);
            h = fnv_double(h, c->props.transformer.i_sat);
            h = fnv_double(h, c->props.transformer.core_mu);
            break;
        case COMP_7SEG_DISPLAY:
            h = fnv_double(h, c->props.seven_seg.vf);
            h = fnv_double(h, c->props.seven_seg.max_current);
            h = fnv_bool(h, c->props.seven_seg.common_cathode);
            h = fnv_bool(h, c->props.seven_seg.ideal);
            h = fnv_bool(h, c->props.seven_seg.inline_inputs);
            break;
        case COMP_14SEG_DISPLAY:
            h = fnv_bool(h, c->props.display14.common_anode);
            break;
        case COMP_HEX_DISPLAY: case COMP_BCD_DISPLAY:
            h = fnv_double(h, c->props.digit_display.v_threshold);
            break;
        case COMP_BCD_DECODER:
            h = fnv_double(h, c->props.bcd_decoder.v_low);
            h = fnv_double(h, c->props.bcd_decoder.v_high);
            h = fnv_double(h, c->props.bcd_decoder.v_threshold);
            h = fnv_bool(h, c->props.bcd_decoder.active_low);
            h = fnv_bool(h, c->props.bcd_decoder.blanking);
            h = fnv_bool(h, c->props.bcd_decoder.lamp_test);
            h = fnv_bool(h, c->props.bcd_decoder.ideal);
            h = fnv_int(h, (int)c->props.bcd_decoder.top_bit);
            h = fnv_bool(h, c->props.bcd_decoder.bcd);
            break;
        case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT: {
            char text[FORMULA_TEXT];
            component_formula(c, text);
            h = fnv_strn(h, text, sizeof text);
            h = fnv_double(h, c->props.expr_source.r_series);
            h = fnv_bool(h, c->props.expr_source.ideal);
            break;
        }
        case COMP_BATTERY:
            h = fnv_double(h, c->props.battery.nominal_voltage);
            h = fnv_double(h, c->props.battery.capacity_mah);
            h = fnv_double(h, c->props.battery.internal_r);
            h = fnv_double(h, c->props.battery.sag_share);
            h = fnv_double(h, c->props.battery.sag_time);
            h = fnv_double(h, c->props.battery.v_cutoff);
            h = fnv_bool(h, c->props.battery.ideal);
            h = fnv_int(h, c->props.battery.chemistry);
            h = fnv_int(h, c->props.battery.cells_series);
            h = fnv_int(h, c->props.battery.cells_parallel);
            h = fnv_double(h, c->props.battery.c_rating);
            h = fnv_double(h, c->props.battery.cell_capacity_mah);
            h = fnv_double(h, c->props.battery.initial_depth);
            break;
        case COMP_ANTENNA_TX: case COMP_ANTENNA_RX:
            h = fnv_int(h, c->props.antenna.channel);
            h = fnv_double(h, c->props.antenna.r_series);
            h = fnv_double(h, c->props.antenna.gain);
            h = fnv_bool(h, c->props.antenna.ideal);
            break;
        case COMP_LED_MATRIX:
            h = fnv_double(h, c->props.led_matrix.vf);
            h = fnv_double(h, c->props.led_matrix.if_max);
            h = fnv_int(h, (int)c->props.led_matrix.color);
            h = fnv_bool(h, c->props.led_matrix.common_cathode);
            break;
        case COMP_LED_ARRAY:
            h = fnv_double(h, c->props.led_array.is);
            h = fnv_double(h, c->props.led_array.n);
            h = fnv_double(h, c->props.led_array.vf);
            h = fnv_double(h, c->props.led_array.max_current);
            h = fnv_int(h, c->props.led_array.color);
            for (int i = 0; i < 8; i++) h = fnv_bool(h, c->props.led_array.failed[i]);
            break;
        case COMP_BUS:
            h = fnv_int(h, c->props.bus.width);
            h = fnv_int(h, c->props.bus.bus_id);
            h = fnv_strn(h, c->props.bus.name, sizeof c->props.bus.name);
            break;
        case COMP_BUS_TAP:
            h = fnv_int(h, c->props.bus_tap.bus_id);
            h = fnv_int(h, c->props.bus_tap.tap_index);
            h = fnv_strn(h, c->props.bus_tap.signal_name, sizeof c->props.bus_tap.signal_name);
            break;
        case COMP_PIN:
            h = fnv_int(h, c->props.pin.pin_number);
            h = fnv_strn(h, c->props.pin.pin_name, sizeof c->props.pin.pin_name);
            break;
        case COMP_TEXT: case COMP_LABEL:
            h = fnv_strn(h, c->props.text.text, sizeof c->props.text.text);
            h = fnv_bool(h, c->props.text.starts);
            h = fnv_double(h, c->props.text.start);
            break;
        case COMP_SUBCIRCUIT:
            h = fnv_int(h, c->props.subcircuit.def_id);
            h = fnv_int(h, c->props.subcircuit.inst_def_id);
            h = fnv_int(h, c->props.subcircuit.inst_count);
            h = fnv_strn(h, c->props.subcircuit.name, sizeof c->props.subcircuit.name);
            if (c->props.subcircuit.def_id >= 0 && c->props.subcircuit.def_id < g_subcircuit_library.count) {
                const SubCircuitDef *def = &g_subcircuit_library.defs[c->props.subcircuit.def_id];
                h = fnv_int(h, def->num_components);
                h = fnv_int(h, def->num_wires);
                h = fnv_int(h, def->num_pins);
            }
            break;
        case COMP_SPARK_GAP:
            h = fnv_double(h, c->props.spark_gap.gap_mm);
            h = fnv_double(h, c->props.spark_gap.r_on);
            h = fnv_double(h, c->props.spark_gap.hold_current);
            h = fnv_double(h, c->props.spark_gap.quench_time);
            break;
        case COMP_TOROID:
            h = fnv_double(h, c->props.toroid.major_in);
            h = fnv_double(h, c->props.toroid.minor_in);
            break;
        case COMP_TLINE:
            h = fnv_double(h, c->props.tline.length_mi);
            h = fnv_double(h, c->props.tline.r_per_mi);
            h = fnv_double(h, c->props.tline.x_per_mi);
            h = fnv_double(h, c->props.tline.b_us_per_mi);
            h = fnv_int(h, c->props.tline.model);
            break;
        default:
            break;
    }
    return h;
}

uint64_t steady_fingerprint(const Circuit *circuit, const Simulation *sim) {
    if (!circuit || !sim) return 0;
    return fnv_bool(fnv_double(steady_circuit_fingerprint(circuit, sim), sim->time_step), sim->adaptive_enabled);
}

uint64_t steady_sheet_fingerprint(const Circuit *circuit) {
    uint64_t h = 14695981039346656037ULL;
    if (!circuit) return 0;
    h = fnv_int(h, circuit->num_components);
    h = fnv_int(h, circuit->num_nodes);
    h = fnv_int(h, circuit->num_wires);
    h = fnv_int(h, circuit->num_probes);        /* its ground net is found when a run begins, from the parts below */
    h = fnv_bool(h, circuit->fixed_steps);
    h = fnv_double(h, circuit->step_tolerance);
    h = fnv_double(h, circuit->longest_step);
    h = fnv_bool(h, circuit->zero_junctions);
    h = fnv_bool(h, circuit->resolve_startup);
    h = fnv_double(h, g_environment.light_level);
    h = fnv_double(h, g_environment.temperature);

    for (int i = 0; i < circuit->num_nodes && i < MAX_NODES; i++) {
        h = fnv_int(h, circuit->nodes[i].id);
        h = fnv_strn(h, circuit->nodes[i].name, sizeof circuit->nodes[i].name);
    }
    for (int i = 0; i < circuit->num_probes && i < MAX_PROBES; i++)
        h = fnv_int(h, circuit->probes[i].node_id);
    for (int i = 0; i < circuit->num_wires; i++) {
        h = fnv_int(h, circuit->wires[i].start_node_id);
        h = fnv_int(h, circuit->wires[i].end_node_id);
    }
    for (int i = 0; i < circuit->num_components; i++) {
        if (circuit->components[i])
            h = hash_component_config(h, circuit->components[i]);
    }
    return h;
}

uint64_t steady_blocks_fingerprint(const Simulation *sim) {
    uint64_t h = 14695981039346656037ULL;
    if (!sim || !sim->num_parts) return 0;
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part;
        if (p && sim->parts[i].block != NULL)
            h = hash_component_config(h, p);
    }
    return h;
}

uint64_t steady_circuit_fingerprint(const Circuit *circuit, const Simulation *sim) {
    if (!circuit || !sim) return 0;
    /* The parts inside a block count too, so that an edit in there is seen. */
    const uint64_t h = fnv_int(steady_sheet_fingerprint(circuit) ^ steady_blocks_fingerprint(sim), circuit->ground_node_id);
    return fnv_bool(h, circuit->topology_dirty);
}

/* ---- Allocation & cleanup ---- */

static void free_frame_buffers(SteadyCache *sc) {
    free(sc->comp_term_off);        sc->comp_term_off = NULL;
    free(sc->frames_sol);           sc->frames_sol = NULL;
    free(sc->frames_prev_step_sol); sc->frames_prev_step_sol = NULL;
    free(sc->frames_older_sol);     sc->frames_older_sol = NULL;
    free(sc->frames_iterm);         sc->frames_iterm = NULL;
    free(sc->frames_flags);         sc->frames_flags = NULL;
    free(sc->frames_range);         sc->frames_range = NULL;
    free(sc->frames_sim);           sc->frames_sim = NULL;
    free(sc->stateful_idx);         sc->stateful_idx = NULL;
    free(sc->frames_parts);         sc->frames_parts = NULL;
    free(sc->wake_peak);            sc->wake_peak = NULL;
    free(sc->wake_peak_tau);        sc->wake_peak_tau = NULL;
    free(sc->wake_most);            sc->wake_most = NULL;
    sc->num_stateful = 0;
    sc->num_wake_parts = 0;
}

static void free_buffers(SteadyCache *sc) {
    free_frame_buffers(sc);
    free(sc->ref_sol);     sc->ref_sol = NULL;
    free(sc->ref_state);   sc->ref_state = NULL;
    free(sc->looks);       sc->looks = NULL;
    free(sc->spread);      sc->spread = NULL;
    free(sc->low);         sc->low = NULL;
    free(sc->high);        sc->high = NULL;
    free(sc->leap);        sc->leap = NULL;
    free(sc->state_peak);  sc->state_peak = NULL;
    free(sc->watts);       sc->watts = NULL;
    free(sc->cyc_mean);    sc->cyc_mean = NULL;
    free(sc->cyc_square);  sc->cyc_square = NULL;
    free(sc->cycle_power); sc->cycle_power = NULL;
    free(sc->cycle_max_v); sc->cycle_max_v = NULL;
    free(sc->ring_sol);    sc->ring_sol = NULL;
    free(sc->ring_state);  sc->ring_state = NULL;
}

void steady_init(SteadyCache *sc) {
    if (!sc) return;
    memset(sc, 0, sizeof *sc);
}

void steady_free(SteadyCache *sc) {
    if (!sc) return;
    free_buffers(sc);
    memset(sc, 0, sizeof *sc);
}

void steady_reset(SteadyCache *sc) {
    if (!sc) return;
    unsigned long locked = sc->locked_frames;
    unsigned long wakes = sc->wake_count;
    free_buffers(sc);
    memset(sc, 0, sizeof *sc);
    sc->locked_frames = locked;
    sc->wake_count = wakes;
}

/* ---- Eligibility & period calculation ---- */

/* Exact rational LCM search (1e-9 relative tolerance rejects close beating tones). */
static bool combine_period(double *t_acc, double t_new, double *rel_err) {
    if (!(t_new > 0) || !isfinite(t_new)) return false;
    if (*t_acc <= 0) {
        *t_acc = t_new;
        return true;
    }
    double r = t_new / *t_acc;
    for (int q = 1; q <= 16; q++) {
        double pf = r * (double)q;
        int p = (int)llround(pf);
        if (p >= 1 && p <= 64) {
            double err = fabs(pf - (double)p) / (double)p;
            if (err <= 1e-9) {
                int a = p, b = q;
                while (b) { int t = a % b; a = b; b = t; }
                p /= a; q /= a;
                double lcm = (*t_acc) * (double)p;
                if (lcm <= STEADY_MAX_PERIOD_S * 1.0001) {
                    *t_acc = lcm;
                    if (rel_err && err > *rel_err) *rel_err = err;
                    return true;
                }
                return false;
            }
        }
    }
    return false;
}

/* Parts that remember, count, draw lots or follow a script: a circuit with one is never taken for settled. */
bool steady_always_solved(ComponentType type) {
    switch (type) {
        case COMP_CRYSTAL:          /* rings for tens of thousands of cycles, and eight do not tell where to */
        case COMP_NOISE_SOURCE:
        case COMP_MEMRISTOR:
        case COMP_MCU:
        case COMP_VA:
        case COMP_DELAY_LINE:
        case COMP_COUNTER:
        case COMP_SHIFT_REG:
        case COMP_SHIFT8:
        case COMP_MONOSTABLE:
        case COMP_LOGIC_CELL:
        case COMP_PLL:
        case COMP_VCO:
        case COMP_DC_MOTOR:
        case COMP_AM_SOURCE:
        case COMP_FM_SOURCE:
        case COMP_ARB_SOURCE:
        case COMP_PWL_SOURCE:
            return true;
        default:
            return false;
    }
}

static bool inspect_part_eligibility(const Component *c, double now, double dt,
                                     double *t_period, double *period_err,
                                     double *ready_after, double *valid_until,
                                     double *pulse_end_t, bool *has_periodic) {
    if (!c) return true;
    if (steady_always_solved(c->type)) return false;
    switch (c->type) {
        case COMP_BATTERY:
            return c->props.battery.ideal;
        case COMP_FUSE:
            return c->props.fuse.blown; /* intact fuse integrates I^2*t */
        case COMP_LAMP:
            return c->props.lamp.ideal;
        case COMP_AMMETER:
            return !(c->props.ammeter.average_period > 0);
        case COMP_EXPR_SOURCE:
        case COMP_EXPR_CURRENT: {
            char text[FORMULA_TEXT];
            component_formula(c, text);
            const Formula *f = formula_shared(text);
            if (!f || formula_reads_time(f)) return false;
            return true;
        }
        case COMP_DC_VOLTAGE:
            return !c->props.dc_voltage.voltage_sweep.enabled;
        case COMP_DC_CURRENT:
            return !c->props.dc_current.current_sweep.enabled;
        case COMP_AC_VOLTAGE:
            if (c->props.ac_voltage.amplitude_sweep.enabled ||
                c->props.ac_voltage.frequency_sweep.enabled) return false;
            if (c->props.ac_voltage.amplitude != 0 && fabs(c->props.ac_voltage.frequency) > 0) {
                *has_periodic = true;
                if (!combine_period(t_period, 1.0 / fabs(c->props.ac_voltage.frequency), period_err))
                    return false;
            }
            return true;
        case COMP_AC_CURRENT:
            if (c->props.ac_current.amplitude != 0 && fabs(c->props.ac_current.frequency) > 0) {
                *has_periodic = true;
                if (!combine_period(t_period, 1.0 / fabs(c->props.ac_current.frequency), period_err))
                    return false;
            }
            return true;
        case COMP_SOURCE_3PH:
            if (c->props.source_3ph.v_peak != 0 && fabs(c->props.source_3ph.frequency) > 0) {
                *has_periodic = true;
                if (!combine_period(t_period, 1.0 / fabs(c->props.source_3ph.frequency), period_err))
                    return false;
            }
            return true;
        case COMP_CLOCK:
            if (c->props.clock.v_high != c->props.clock.v_low && fabs(c->props.clock.frequency) > 0) {
                *has_periodic = true;
                if (!combine_period(t_period, 1.0 / fabs(c->props.clock.frequency), period_err))
                    return false;
            }
            return true;
        case COMP_SQUARE_WAVE:
            if (c->props.square_wave.amplitude_sweep.enabled ||
                c->props.square_wave.frequency_sweep.enabled) return false;
            if (c->props.square_wave.amplitude != 0 && fabs(c->props.square_wave.frequency) > 0) {
                *has_periodic = true;
                if (!combine_period(t_period, 1.0 / fabs(c->props.square_wave.frequency), period_err))
                    return false;
            }
            return true;
        case COMP_TRIANGLE_WAVE:
            if (c->props.triangle_wave.amplitude_sweep.enabled ||
                c->props.triangle_wave.frequency_sweep.enabled) return false;
            if (c->props.triangle_wave.amplitude != 0 && fabs(c->props.triangle_wave.frequency) > 0) {
                *has_periodic = true;
                if (!combine_period(t_period, 1.0 / fabs(c->props.triangle_wave.frequency), period_err))
                    return false;
            }
            return true;
        case COMP_SAWTOOTH_WAVE:
            if (c->props.sawtooth_wave.amplitude_sweep.enabled ||
                c->props.sawtooth_wave.frequency_sweep.enabled) return false;
            if (c->props.sawtooth_wave.amplitude != 0 && fabs(c->props.sawtooth_wave.frequency) > 0) {
                *has_periodic = true;
                if (!combine_period(t_period, 1.0 / fabs(c->props.sawtooth_wave.frequency), period_err))
                    return false;
            }
            return true;
        case COMP_PWM_SOURCE:
            if (c->props.pwm_source.amplitude != 0 && fabs(c->props.pwm_source.frequency) > 0) {
                *has_periodic = true;
                if (!combine_period(t_period, 1.0 / fabs(c->props.pwm_source.frequency), period_err))
                    return false;
            }
            return true;
        case COMP_PULSE_SOURCE:
        case COMP_PULSE_CURRENT: {
            const double delay = c->props.pulse_source.delay;
            const double per   = c->props.pulse_source.period;
            const double pw    = c->props.pulse_source.pulse_width;
            const double tr    = c->props.pulse_source.rise_time;
            const double tf    = c->props.pulse_source.fall_time;
            if (c->props.pulse_source.v_high == c->props.pulse_source.v_low) return true;
            if (per <= 0.0) {
                double end_t = delay + tr + pw + tf + 2.0 * dt;
                if (end_t > *ready_after) *ready_after = end_t;
                return true;
            }
            if (per >= 10.0 && pw < per * 0.01) {
                /* Effectively one-shot kick pulse (e.g. period = 100 s, width = 50 us).
                 * Steady inside the quiet gap between pulses, auto-waking before the next pulse
                 * and re-arming once the next pulse finishes. */
                double k_p = (now > delay) ? floor((now - delay) / per) : 0.0;
                double base = delay + k_p * per;
                double end_t = base + tr + pw + tf + 2.0 * dt;
                double next_t = base + per - 2.0 * dt;
                double next_end = base + per + tr + pw + tf + 2.0 * dt;
                if (now >= next_t) {
                    /* Currently at or inside the pulse edge: target the following quiet window. */
                    base += per;
                    end_t = base + tr + pw + tf + 2.0 * dt;
                    next_t = base + per - 2.0 * dt;
                    next_end = base + per + tr + pw + tf + 2.0 * dt;
                }
                if (end_t > *ready_after) *ready_after = end_t;
                if (next_t < *valid_until) {
                    *valid_until = next_t;
                    *pulse_end_t = next_end;
                }
                return true;
            }
            if (delay > *ready_after) *ready_after = delay + 2.0 * dt;
            *has_periodic = true;
            if (!combine_period(t_period, per, period_err)) return false;
            return true;
        }
        default:
            return true;
    }
}

/* Compute exact integer sample count N such that N * dt == k * T (k in 1..12, tol 1e-9). */
static int find_exact_cycle_samples(double T, double dt, int max_samples, double *rel_err) {
    if (!(T > 0) || !(dt > 0) || max_samples < 4) return 0;
    for (int k = 1; k <= 12; k++) {
        double kT = (double)k * T;
        if (kT > STEADY_MAX_PERIOD_S * 1.0001) break;
        double nf = kT / dt;
        if (nf > (double)max_samples + 0.5) break;
        int n = (int)llround(nf);
        if (n >= 4 && n <= max_samples) {
            double err = fabs(nf - (double)n) / (double)n;
            if (err <= 1e-9) {
                if (rel_err && err > *rel_err) *rel_err = err;
                return n;
            }
        }
    }
    return 0;
}

/* Decide whether a Simulation.parts[] entry needs a per-slot SteadyPartSnap
 * (all storage, nonlinear, switching, inspector-op, lamp, antenna, and LED-array parts). */
static bool part_needs_slot_snap(const Component *p) {
    if (!p) return false;
    switch (p->type) {
        case COMP_GROUND:
        case COMP_TEXT:
        case COMP_LABEL:
        case COMP_BUS:
        case COMP_BUS_TAP:
        case COMP_PIN:
        case COMP_TEST_POINT:
        case COMP_RESISTOR:
        case COMP_LOAD_HP:
        case COMP_POTENTIOMETER:
        case COMP_PHOTORESISTOR:
        case COMP_THERMISTOR:
        case COMP_SPST_SWITCH:
        case COMP_SPDT_SWITCH:
        case COMP_DPDT_SWITCH:
        case COMP_PUSH_BUTTON:
        case COMP_LOGIC_INPUT:
        case COMP_LOGIC_OUTPUT:
        case COMP_VOLTMETER:
        case COMP_AMMETER:
        case COMP_WATTMETER:
        case COMP_7SEG_DISPLAY:
        case COMP_14SEG_DISPLAY:
        case COMP_HEX_DISPLAY:
        case COMP_BCD_DISPLAY:
        case COMP_LED_MATRIX:
        case COMP_TOROID:
        case COMP_DC_VOLTAGE:
        case COMP_DC_CURRENT:
        case COMP_AC_VOLTAGE:
        case COMP_AC_CURRENT:
        case COMP_SOURCE_3PH:
        case COMP_SQUARE_WAVE:
        case COMP_TRIANGLE_WAVE:
        case COMP_SAWTOOTH_WAVE:
        case COMP_PULSE_SOURCE:
        case COMP_PULSE_CURRENT:
        case COMP_PWM_SOURCE:
        case COMP_CLOCK:
        case COMP_EXPR_SOURCE:
        case COMP_EXPR_CURRENT:
            return false;
        default:
            return true;
    }
}

/* ---- Thermal & transient safety checks ---- */

/* Check if a component is safe from thermal damage at the given sustained/cycle-mean power. */
static bool part_thermal_power_safe(const Circuit *c, const Component *p, double eff_power, double max_abs_v) {
    if (!p) return true;
    /* Never lock while magic smoke is actively animating, even on an already-failed part. */
    if (p->thermal.smoke_active) return false;
    if (p->thermal.failed) return true;
    if (p->thermal.damage > 0.0) return false;

    if (p->type == COMP_CAPACITOR_ELEC && p->props.capacitor_elec.max_voltage > 0) {
        double v = max_abs_v;
        if (v < 0.0) {
            const Node *a = circuit_get_node((Circuit *)c, p->node_ids[0]);
            const Node *b = circuit_get_node((Circuit *)c, p->node_ids[1]);
            v = (a && b) ? fabs(a->voltage - b->voltage) : 0.0;
        }
        if (v > 0.90 * p->props.capacitor_elec.max_voltage) return false;
    }

    if (p->type == COMP_LED_ARRAY && p->props.led_array.max_current > 0) {
        double lim = p->props.led_array.max_current * 1.7; /* blows at 2.0 * max_current */
        for (int k = 0; k < 8; k++) {
            if (!p->props.led_array.failed[k] && fabs(p->props.led_array.currents[k]) > lim &&
                fabs(p->props.led_array.currents[k]) > 0.00085)
                return false;
        }
    }

    if (p->type == COMP_INDUCTOR || component_is_transformer(p->type)) return true; /* they report watts without burning out */
    if (component_is_bipolar(p->type) && p->props.bjt.power_rating < 0) return true;

    bool self_heating = component_mos_self_heating(p);
    double rating = simulation_heat_rating(p);
    double thresh = p->thermal.damage_threshold > 0 ? p->thermal.damage_threshold : 1.0;

    if (p->thermal.max_temperature > 0) {
        if (p->thermal.temperature > 0.85 * p->thermal.max_temperature) return false;
    }

    if (!self_heating && rating > 0 && rating < 1e11) {
        if (eff_power > 0.85 * rating * thresh) return false;
        if (p->thermal.mean_power > 0.85 * rating * thresh) return false;
        /* Check projected steady-state temperature at current ambient (catches high T_amb). */
        double r_th = p->thermal.thermal_resistance;
        if (component_is_bipolar(p->type)) {
            if (r_th <= 0 && p->thermal.max_temperature > 25.0)
                r_th = (p->thermal.max_temperature - 25.0) / rating;
        } else if (p->thermal.max_temperature > p->thermal.ambient_temperature) {
            double calc_rth = (p->thermal.max_temperature - p->thermal.ambient_temperature) / rating;
            if (calc_rth > 0 && isfinite(calc_rth)) r_th = calc_rth;
        }
        if (p->thermal.max_temperature > 0 && r_th > 0) {
            double p_check = eff_power > p->thermal.mean_power ? eff_power : p->thermal.mean_power;
            if (g_environment.temperature + p_check * r_th > 0.85 * p->thermal.max_temperature)
                return false;
        }
    } else if (self_heating && p->thermal.max_temperature > 0) {
        double r_tot = 0.0;
        for (int k = 0; k < THERMAL_POLES; k++)
            if (p->props.mosfet.poles[k].r > 0) r_tot += p->props.mosfet.poles[k].r;
        if (r_tot > 0 && g_environment.temperature + eff_power * r_tot > 0.85 * p->thermal.max_temperature)
            return false;
    }

    return true;
}

static bool step_thermal_and_transient_safe(const Circuit *c, const Simulation *sim, bool dc_instant_check) {
    /* Check top-level components for smoke/damage/overload. */
    for (int i = 0; i < c->num_components; i++) {
        const Component *p = c->components[i];
        if (!p) continue;
        if (p->thermal.smoke_active || (!p->thermal.failed && p->thermal.damage > 0.0)) return false;
        if (dc_instant_check && !part_thermal_power_safe(c, p, p->thermal.power_dissipated, -1.0))
            return false;
    }
    for (int i = 0; i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part;
        if (!p) continue;
        if (p->thermal.smoke_active || (!p->thermal.failed && p->thermal.damage > 0.0)) return false;
        /* Block locking during any pending propagation delay, op-amp overload recovery,
         * thyristor turn-off tail, or spark-gap quench countdown. */
        if (p->switch_due > 0.0) return false;
        if ((p->type == COMP_OPAMP || p->type == COMP_OPAMP_FLIPPED || p->type == COMP_OPAMP_REAL) &&
            (p->history.hold > 0.0 || p->history.overloaded))
            return false;
        if ((p->type == COMP_SCR || p->type == COMP_TRIAC || p->type == COMP_DIAC) &&
            (p->latch.tail[0] > 1e-9 || p->latch.tail[1] > 1e-9))
            return false;
        if (p->type == COMP_SPARK_GAP && p->props.spark_gap.conducting) {
            int n0 = c->node_map[p->node_ids[0]], n1 = c->node_map[p->node_ids[1]];
            double v0 = (n0 > 0 && sim->solution) ? sim->solution->data[n0 - 1] : 0.0;
            double v1 = (n1 > 0 && sim->solution) ? sim->solution->data[n1 - 1] : 0.0;
            double r_on = p->props.spark_gap.r_on > 1e-3 ? p->props.spark_gap.r_on : 1e-3;
            double i_arc = fabs((v0 - v1) / r_on);
            if (i_arc <= p->props.spark_gap.hold_current) return false;
        }
        if (dc_instant_check && !part_thermal_power_safe(c, p, p->thermal.power_dissipated, -1.0))
            return false;
    }
    return true;
}

static bool cycle_thermal_is_safe(const SteadyCache *sc, const Circuit *c, const Simulation *sim) {
    if (sc->cycle_power_n <= 0) return false;
    double inv_n = 1.0 / (double)sc->cycle_power_n;
    for (int i = 0; i < sc->ref_parts && i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part;
        if (!p) continue;
        double avg_p = sc->cycle_power ? sc->cycle_power[i] * inv_n : p->thermal.power_dissipated;
        double max_v = sc->cycle_max_v ? sc->cycle_max_v[i] : -1.0;
        if (!part_thermal_power_safe(c, p, avg_p, max_v)) return false;
    }
    return true;
}

/* ---- Boundary state capture & comparison (type-safe DeviceHistory union) ---- */

static double pack_discrete_bits(const Component *p) {
    uint64_t bits = 0;
    if (p->switched) bits |= 1ULL << 0;
    if (p->latch.on[0]) bits |= 1ULL << 1;
    if (p->latch.on[1]) bits |= 1ULL << 2;
    if (p->switch_due > 0) bits |= 1ULL << 3;
    if (p->type == COMP_SPARK_GAP && p->props.spark_gap.conducting) bits |= 1ULL << 4;
    if (p->type == COMP_RELAY && p->props.relay.energized) bits |= 1ULL << 5;
    if (p->type == COMP_ANALOG_SWITCH && p->props.analog_switch.state) bits |= 1ULL << 6;
    if ((p->type == COMP_DPDT_DRIVEN || p->type == COMP_SPDT_DRIVEN) && p->props.dpdt_driven.thrown) bits |= 1ULL << 7;
    if (p->type == COMP_555_TIMER && p->props.timer_555.output) bits |= 1ULL << 8;
    if (p->thermal.failed) bits |= 1ULL << 9;
    if (p->type == COMP_LED_ARRAY) {
        for (int k = 0; k < 8; k++)
            if (p->props.led_array.failed[k]) bits |= 1ULL << (10 + k);
    }
    bits |= ((uint64_t)(p->logic.bits & 0xFFFFu)) << 18;
    bits |= ((uint64_t)(p->logic.in & 0xFFFFu)) << 34;
    return (double)bits;
}

static void capture_boundary_state(const Simulation *sim, double *sol_out, double *state_out, int nparts) {
    if (sol_out && sim->solution)
        memcpy(sol_out, sim->solution->data, (size_t)sim->solution_size * sizeof(double));
    if (!state_out) return;

    for (int i = 0; i < nparts; i++) {
        const Component *p = sim->parts[i].part;
        double *s = &state_out[i * STATE_STRIDE];
        if (!p) {
            memset(s, 0, STATE_STRIDE * sizeof(double));
            continue;
        }
        s[0] = p->cap_vc;
        s[1] = p->trap_i_prev;
        s[2] = p->thermal.damage * 100.0;
        s[3] = pack_discrete_bits(p);
        s[4] = 0.0;
        s[5] = 0.0;

        /* Type-safe read of the active DeviceHistory union member and hidden state variables. */
        switch (p->type) {
            case COMP_NMOS: case COMP_PMOS:
                if (component_mos_self_heating(p)) {
                    for (int k = 0; k < THERMAL_POLES; k++) s[2] += p->history.rise[k];
                }
                break;
            case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL:
                s[2] += p->history.junction_rise;
                s[4] = p->history.hold + (p->history.overloaded ? 1.0 : 0.0);
                s[5] = p->props.opamp.prev_output;
                break;
            case COMP_CAPACITOR:
                s[4] = p->history.loss_v[0] + p->history.loss_v[1] + p->history.loss_v[2];
                s[5] = p->history.esl_v;
                break;
            case COMP_INDUCTOR:
                if (p->props.inductor.i_coerc > 0) {
                    s[4] = p->history.core.flux;
                    s[5] = p->history.core.play[0] + p->history.core.play[1] + p->history.core.play[2];
                }
                break;
            case COMP_TLINE:
                s[4] = p->tline_ic_prev[0];
                s[5] = p->tline_ic_prev[1];
                break;
            case COMP_RELAY:
                s[4] = p->props.relay.i_coil;
                break;
            case COMP_SCR: case COMP_TRIAC: case COMP_DIAC:
                s[4] = p->latch.tail[0];
                s[5] = p->latch.tail[1];
                break;
            default:
                break;
        }
    }
}

static bool compare_boundary_state(const double *sol_a, const double *sol_b, const double *scale_sol, int sol_size,
                                   const double *st_a, const double *st_b, const double *peak_st, int nparts,
                                   double rel_tol, double abs_tol, double temp_tol) {
    for (int i = 0; i < sol_size; i++) {
        double scale = fabs(sol_a[i]);
        if (fabs(sol_b[i]) > scale) scale = fabs(sol_b[i]);
        if (scale_sol && scale_sol[i] > scale) scale = scale_sol[i];
        if (fabs(sol_a[i] - sol_b[i]) > rel_tol * scale + abs_tol)
            return false;
    }
    for (int i = 0; i < nparts; i++) {
        const double *a = &st_a[i * STATE_STRIDE];
        const double *b = &st_b[i * STATE_STRIDE];
        if (a[3] != b[3]) return false;
        if (fabs(a[2] - b[2]) > temp_tol) return false;
        double s0 = fabs(a[0]) > fabs(b[0]) ? fabs(a[0]) : fabs(b[0]);
        double s1 = fabs(a[1]) > fabs(b[1]) ? fabs(a[1]) : fabs(b[1]);
        if (peak_st) {
            if (peak_st[i * 2 + 0] > s0) s0 = peak_st[i * 2 + 0];
            if (peak_st[i * 2 + 1] > s1) s1 = peak_st[i * 2 + 1];
        }
        if (fabs(a[0] - b[0]) > rel_tol * s0 + abs_tol) return false;
        if (fabs(a[1] - b[1]) > rel_tol * s1 + abs_tol) return false;
        double s4 = fabs(a[4]) > fabs(b[4]) ? fabs(a[4]) : fabs(b[4]);
        double s5 = fabs(a[5]) > fabs(b[5]) ? fabs(a[5]) : fabs(b[5]);
        if (fabs(a[4] - b[4]) > rel_tol * s4 + abs_tol) return false;
        if (fabs(a[5] - b[5]) > rel_tol * s5 + abs_tol) return false;
    }
    return true;
}

/* ---- Per-slot wake snapshot save & restore ---- */

static void save_part_snap(SteadyPartSnap *d, const Component *p) {
    memset(d, 0, sizeof *d);
    if (!p) return;
    d->comp_id = p->id;
    d->type = p->type;
    d->trap_i_prev = p->trap_i_prev;
    d->trap_i_solve = p->trap_i_solve;
    d->cap_vc = p->cap_vc;
    d->cap_vc_solve = p->cap_vc_solve;
    d->history = p->history;
    d->history_solve = p->history_solve;
    d->state_w_solve = p->state_w_solve;
    d->state_i_solve = p->state_i_solve;
    d->tline_ic_prev[0] = p->tline_ic_prev[0];
    d->tline_ic_prev[1] = p->tline_ic_prev[1];
    d->bjt_vbe_lin = p->bjt_vbe_lin;
    d->bjt_vbc_lin = p->bjt_vbc_lin;
    d->driver_be_lin = p->driver_be_lin;
    d->driver_bc_lin = p->driver_bc_lin;
    d->storage = p->storage;
    memcpy(d->charge, p->charge, sizeof d->charge);
    d->charges = p->charges;
    memcpy(d->charge_solve, p->charge_solve, sizeof d->charge_solve);
    d->latch = p->latch;
    d->latch_solve = p->latch_solve;
    d->latch_gate_lin = p->latch_gate_lin;
    d->latch_main_lin = p->latch_main_lin;
    d->switched = p->switched;
    d->switched_solve = p->switched_solve;
    d->switched_start = p->switched_start;
    d->switch_due = p->switch_due;
    d->switch_due_start = p->switch_due_start;
    d->logic = p->logic;
    d->logic_solve = p->logic_solve;
    d->logic_start = p->logic_start;
    d->mos_vds_lin = p->mos_vds_lin;
    d->mos_body_lin = p->mos_body_lin;
    d->sat_last_rail = p->sat_last_rail;
    d->sat_flips = p->sat_flips;
    d->sat_left = p->sat_left;
    d->sat_left_at = p->sat_left_at;
    d->slew_latch = p->slew_latch;
    d->slew_tried = p->slew_tried;
    d->fuse_open_solve = p->fuse_open_solve;
    d->varactor_cap = p->varactor_cap;
    d->sweep_phase = p->sweep_phase;
    d->therm_temp = p->thermal.temperature;
    d->therm_power = p->thermal.power_dissipated;
    d->therm_conduction = p->thermal.conduction;

    switch (p->type) {
        case COMP_CAPACITOR_ELEC:
            d->aux_d[0] = p->props.capacitor_elec.voltage;
            break;
        case COMP_INDUCTOR:
            d->aux_d[0] = p->props.inductor.current;
            break;
        case COMP_NPN_BJT: case COMP_PNP_BJT:
        case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
            d->op_region = p->props.bjt.op_region;
            d->aux_d[0] = p->props.bjt.op_vbe;
            d->aux_d[1] = p->props.bjt.op_vce;
            d->aux_d[2] = p->props.bjt.op_ic;
            d->aux_d[3] = p->props.bjt.op_ib;
            d->aux_d[4] = p->props.bjt.op_gm;
            d->aux_d[5] = p->props.bjt.op_heat;
            d->aux_d[6] = p->props.bjt.op_base_heat;
            d->aux_d[7] = p->props.bjt.op_rb;
            break;
        case COMP_NMOS: case COMP_PMOS:
            d->op_region = p->props.mosfet.op_region;
            d->aux_d[0] = p->props.mosfet.vgs_prev;
            d->aux_d[1] = p->props.mosfet.vgd_prev;
            d->aux_d[2] = p->props.mosfet.i_cgs;
            d->aux_d[3] = p->props.mosfet.i_cgd;
            d->aux_d[4] = p->props.mosfet.op_vgs;
            d->aux_d[5] = p->props.mosfet.op_vds;
            d->aux_d[6] = p->props.mosfet.op_id;
            d->aux_d[7] = p->props.mosfet.op_gm;
            d->aux_d[8] = p->props.mosfet.op_vov;
            break;
        case COMP_MOS_BSIM3:
            d->op_region = p->props.bsim3.op_region;
            d->aux_d[0] = p->props.bsim3.op_vgs;
            d->aux_d[1] = p->props.bsim3.op_vds;
            d->aux_d[2] = p->props.bsim3.op_vbs;
            d->aux_d[3] = p->props.bsim3.op_id;
            d->aux_d[4] = p->props.bsim3.op_gm;
            d->aux_d[5] = p->props.bsim3.op_vth;
            d->aux_d[6] = p->props.bsim3.op_heat;
            break;
        case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL:
            d->aux_d[0] = p->props.opamp.prev_output;
            break;
        case COMP_555_TIMER:
            d->aux_d[0] = p->props.timer_555.cap_voltage;
            d->aux_b[0] = p->props.timer_555.output;
            break;
        case COMP_RELAY:
            d->aux_d[0] = p->props.relay.i_coil;
            d->aux_b[0] = p->props.relay.energized;
            break;
        case COMP_ANALOG_SWITCH:
            d->aux_b[0] = p->props.analog_switch.state;
            break;
        case COMP_DPDT_DRIVEN: case COMP_SPDT_DRIVEN:
            d->aux_b[0] = p->props.dpdt_driven.thrown;
            break;
        case COMP_SPARK_GAP:
            d->aux_b[0] = p->props.spark_gap.conducting;
            d->aux_d[0] = p->props.spark_gap.last_conduct_time;
            break;
        case COMP_NOT_GATE: case COMP_AND_GATE: case COMP_OR_GATE:
        case COMP_NAND_GATE: case COMP_NOR_GATE: case COMP_XOR_GATE:
        case COMP_XNOR_GATE: case COMP_BUFFER: case COMP_TRISTATE_BUF:
        case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF:
            d->aux_b[0] = p->props.logic_gate.state;
            break;
        case COMP_LAMP:
            d->aux_d[0] = p->props.lamp.brightness;
            break;
        case COMP_ANTENNA_TX: case COMP_ANTENNA_RX:
            d->aux_d[0] = p->props.antenna.voltage;
            break;
        case COMP_LED_ARRAY: {
            uint8_t m = 0;
            for (int k = 0; k < 8; k++)
                if (p->props.led_array.failed[k]) m |= (uint8_t)(1u << k);
            d->led_failed_mask = m;
            break;
        }
        default:
            break;
    }
}

static void apply_part_display_props(Component *p, const SteadyPartSnap *s) {
    if (!p || !s || p->id != s->comp_id || p->type != s->type) return;
    p->varactor_cap = s->varactor_cap;
    p->thermal.power_dissipated = s->therm_power;
    p->thermal.conduction = s->therm_conduction;
    switch (p->type) {
        case COMP_CAPACITOR_ELEC:
            p->props.capacitor_elec.voltage = s->aux_d[0];
            break;
        case COMP_INDUCTOR:
            p->props.inductor.current = s->aux_d[0];
            break;
        case COMP_NPN_BJT: case COMP_PNP_BJT:
        case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
            p->props.bjt.op_region = s->op_region;
            p->props.bjt.op_vbe = s->aux_d[0];
            p->props.bjt.op_vce = s->aux_d[1];
            p->props.bjt.op_ic  = s->aux_d[2];
            p->props.bjt.op_ib  = s->aux_d[3];
            p->props.bjt.op_gm  = s->aux_d[4];
            p->props.bjt.op_heat = s->aux_d[5];
            p->props.bjt.op_base_heat = s->aux_d[6];
            p->props.bjt.op_rb  = s->aux_d[7];
            break;
        case COMP_NMOS: case COMP_PMOS:
            p->props.mosfet.op_region = s->op_region;
            p->props.mosfet.op_vgs = s->aux_d[4];
            p->props.mosfet.op_vds = s->aux_d[5];
            p->props.mosfet.op_id  = s->aux_d[6];
            p->props.mosfet.op_gm  = s->aux_d[7];
            p->props.mosfet.op_vov = s->aux_d[8];
            break;
        case COMP_MOS_BSIM3:
            p->props.bsim3.op_region = s->op_region;
            p->props.bsim3.op_vgs = s->aux_d[0];
            p->props.bsim3.op_vds = s->aux_d[1];
            p->props.bsim3.op_vbs = s->aux_d[2];
            p->props.bsim3.op_id  = s->aux_d[3];
            p->props.bsim3.op_gm  = s->aux_d[4];
            p->props.bsim3.op_vth = s->aux_d[5];
            p->props.bsim3.op_heat = s->aux_d[6];
            break;
        case COMP_555_TIMER:
            p->props.timer_555.cap_voltage = s->aux_d[0];
            p->props.timer_555.output = s->aux_b[0];
            break;
        case COMP_RELAY:
            p->props.relay.i_coil = s->aux_d[0];
            p->props.relay.energized = s->aux_b[0];
            break;
        case COMP_ANALOG_SWITCH:
            if (!p->props.analog_switch.manual)
                p->props.analog_switch.state = s->aux_b[0];
            p->latch.on[0] = s->latch.on[0];
            break;
        case COMP_DPDT_DRIVEN: case COMP_SPDT_DRIVEN:
            p->props.dpdt_driven.thrown = s->aux_b[0];
            break;
        case COMP_SPARK_GAP:
            p->props.spark_gap.conducting = s->aux_b[0];
            break;
        case COMP_NOT_GATE: case COMP_AND_GATE: case COMP_OR_GATE:
        case COMP_NAND_GATE: case COMP_NOR_GATE: case COMP_XOR_GATE:
        case COMP_XNOR_GATE: case COMP_BUFFER: case COMP_TRISTATE_BUF:
        case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF:
            p->props.logic_gate.state = s->aux_b[0];
            break;
        case COMP_LAMP:
            p->props.lamp.brightness = s->aux_d[0];
            break;
        case COMP_ANTENNA_TX: case COMP_ANTENNA_RX:
            p->props.antenna.voltage = s->aux_d[0];
            break;
        default:
            break;
    }
}

static void restore_vector(Vector *dst, const double *src, int n) {
    if (!dst || !src || dst->size != n) return;
    memcpy(dst->data, src, (size_t)n * sizeof(double));
    if (dst->low) memset(dst->low, 0, (size_t)n * sizeof(double));
}

static void restore_slot_wake(const SteadyCache *sc, Simulation *sim, int slot) {
    if (!sc || !sim || !sim->solution || !sc->frames_sol || !sc->frames_sim) return;
    if (slot < 0 || slot >= sc->N || sim->solution_size != sc->sol_size) return;
    if (sim->num_parts != sc->num_wake_parts) return;

    const SteadySlotSim *ss = &((const SteadySlotSim *)sc->frames_sim)[slot];
    const double *sol_slot = &sc->frames_sol[(size_t)slot * (size_t)sc->sol_size];
    const double *prev_slot = &sc->frames_prev_step_sol[(size_t)slot * (size_t)sc->sol_size];
    const double *older_slot = &sc->frames_older_sol[(size_t)slot * (size_t)sc->sol_size];
    double delta_t = sim->time - ss->time_at_snap;

    restore_vector(sim->solution,           sol_slot,   sc->sol_size);
    restore_vector(sim->prev_solution,      sol_slot,   sc->sol_size);
    restore_vector(sim->prev_step_solution, prev_slot,  sc->sol_size);
    restore_vector(sim->older_solution,     older_slot, sc->sol_size);
    restore_vector(sim->last_linearization, sol_slot,   sc->sol_size);
    if (sc->wake_peak)     restore_vector(sim->peak,     sc->wake_peak,     sc->sol_size);
    if (sc->wake_peak_tau) restore_vector(sim->peak_tau, sc->wake_peak_tau, sc->sol_size);
    if (sc->wake_most)     restore_vector(sim->most,     sc->wake_most,     sc->sol_size);

    sim->top             = ss->top;
    /* Preserve a newly requested time_step if dt changed while locked. */
    sim->dt_actual       = (sim->time_step != sc->dt) ? sim->time_step : ss->dt_actual;
    sim->last_step_dt    = ss->last_step_dt;
    sim->before_last_dt  = ss->before_last_dt;
    sim->swing           = ss->swing;
    sim->smooth_steps    = ss->smooth_steps;
    memcpy(sim->solved_to, ss->solved_to, sizeof sim->solved_to);
    simulation_sync_islands(sim);
    sim->mid_sample      = false;
    sim->sample_end      = sim->time;
    sim->settle_switches = ss->settle_switches;
    sim->settle_corner   = ss->settle_corner;
    sim->jump_taken      = ss->jump_taken;
    sim->after_jump_dt   = ss->after_jump_dt;
    sim->restart_storage = ss->restart_storage;
    sim->switch_by       = ss->switch_by > 0 ? ss->switch_by + delta_t : 0.0;
    sim->jump_by         = ss->jump_by > 0 ? ss->jump_by + delta_t : 0.0;
    sim->events_from     = ss->events_from > 0 ? ss->events_from + delta_t : 0.0;
    sim->events          = ss->events;
    sim->last_event      = ss->last_event > 0 ? ss->last_event + delta_t : 0.0;
    sim->retune_countdown = ss->retune_countdown;
    sim->retune_done      = ss->retune_done;
    sim->retune_looks     = ss->retune_looks;

    if (!sc->frames_parts || !sc->stateful_idx || sc->num_stateful <= 0) return;
    const SteadyPartSnap *ps = &((const SteadyPartSnap *)sc->frames_parts)[(size_t)slot * (size_t)sc->num_stateful];

    for (int k = 0; k < sc->num_stateful; k++) {
        int pi = sc->stateful_idx[k];
        if (pi < 0 || pi >= sim->num_parts) continue;
        Component *p = sim->parts[pi].part;
        const SteadyPartSnap *s = &ps[k];
        if (!p || p->id != s->comp_id || p->type != s->type) continue;

        p->trap_i_prev = s->trap_i_prev;
        p->trap_i_solve = s->trap_i_solve;
        p->cap_vc = s->cap_vc;
        p->cap_vc_solve = s->cap_vc_solve;
        p->history = s->history;
        p->history_solve = s->history_solve;
        p->state_w_solve = s->state_w_solve;
        p->state_i_solve = s->state_i_solve;
        p->tline_ic_prev[0] = s->tline_ic_prev[0];
        p->tline_ic_prev[1] = s->tline_ic_prev[1];
        p->bjt_vbe_lin = s->bjt_vbe_lin;
        p->bjt_vbc_lin = s->bjt_vbc_lin;
        p->driver_be_lin = s->driver_be_lin;
        p->driver_bc_lin = s->driver_bc_lin;
        p->storage = s->storage;
        memcpy(p->charge, s->charge, sizeof p->charge);
        p->charges = s->charges;
        memcpy(p->charge_solve, s->charge_solve, sizeof p->charge_solve);
        p->latch = s->latch;
        p->latch_solve = s->latch_solve;
        p->latch_gate_lin = s->latch_gate_lin;
        p->latch_main_lin = s->latch_main_lin;
        p->switched = s->switched;
        p->switched_solve = s->switched_solve;
        p->switched_start = s->switched_start;
        p->switch_due = s->switch_due > 0 ? s->switch_due + delta_t : 0.0;
        p->switch_due_start = s->switch_due_start > 0 ? s->switch_due_start + delta_t : 0.0;
        p->logic = s->logic;
        p->logic_solve = s->logic_solve;
        p->logic_start = s->logic_start;
        p->mos_vds_lin = s->mos_vds_lin;
        p->mos_body_lin = s->mos_body_lin;
        p->sat_last_rail = s->sat_last_rail;
        p->sat_flips = s->sat_flips;
        p->sat_left = s->sat_left;
        p->sat_left_at = s->sat_left_at;
        p->slew_latch = s->slew_latch;
        p->slew_tried = s->slew_tried;
        p->fuse_open_solve = s->fuse_open_solve;
        p->varactor_cap = s->varactor_cap;
        p->sweep_phase = s->sweep_phase;
        /* The parts that heat themselves have settled. All others went on warming up while the cycle played. */
        if (component_mos_self_heating(p) || component_lm741_self_heating(p)) p->thermal.temperature = s->therm_temp;
        p->thermal.power_dissipated = s->therm_power;
        p->thermal.conduction = s->therm_conduction;
        p->diode_kept = 0; /* drop cached diode stamps across wake */

        apply_part_display_props(p, s);
        switch (p->type) {
            case COMP_NMOS: case COMP_PMOS:
                p->props.mosfet.vgs_prev = s->aux_d[0];
                p->props.mosfet.vgd_prev = s->aux_d[1];
                p->props.mosfet.i_cgs = s->aux_d[2];
                p->props.mosfet.i_cgd = s->aux_d[3];
                break;
            case COMP_OPAMP: case COMP_OPAMP_FLIPPED: case COMP_OPAMP_REAL:
                p->props.opamp.prev_output = s->aux_d[0];
                break;
            case COMP_SPARK_GAP:
                p->props.spark_gap.last_conduct_time =
                    s->aux_d[0] > 0 ? s->aux_d[0] + delta_t : 0.0;
                break;
            case COMP_LED_ARRAY:
                for (int b = 0; b < 8; b++)
                    p->props.led_array.failed[b] = ((s->led_failed_mask >> b) & 1u) != 0;
                break;
            default:
                break;
        }
    }
}

/* ---- Frame recording & playback helpers ---- */

static size_t compute_per_slot_bytes(const Circuit *c, const Simulation *sim,
                                     int *total_terms_out, int *num_stateful_out) {
    int total_terms = 0;
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]) total_terms += c->components[i]->num_terminals;
    int n_stateful = 0;
    for (int i = 0; i < sim->num_parts; i++)
        if (part_needs_slot_snap(sim->parts[i].part)) n_stateful++;
    if (total_terms_out) *total_terms_out = total_terms;
    if (num_stateful_out) *num_stateful_out = n_stateful;

    return (size_t)sim->solution_size * 3 * sizeof(double)
         + (size_t)total_terms * sizeof(double)
         + (size_t)c->num_components * sizeof(uint8_t)
         + (size_t)c->num_probes * sizeof(ProbeRange)
         + sizeof(SteadySlotSim)
         + (size_t)n_stateful * sizeof(SteadyPartSnap);
}

static bool alloc_capture_frames(SteadyCache *sc, const Circuit *c, const Simulation *sim, int N) {
    int total_terms = 0, n_stateful = 0;
    size_t per_frame = compute_per_slot_bytes(c, sim, &total_terms, &n_stateful);
    if (N <= 0 || per_frame == 0 || (size_t)N * per_frame > STEADY_MAX_BYTES) return false;

    free_frame_buffers(sc);

    sc->N = N;
    sc->sol_size = sim->solution_size;
    sc->num_comps = c->num_components;
    sc->total_terms = total_terms;
    sc->num_wake_parts = sim->num_parts;
    sc->num_stateful = n_stateful;
    sc->num_probes = MIN(c->num_probes, MAX_PROBES);

    size_t sol_total = (size_t)N * (size_t)sc->sol_size;
    sc->comp_term_off        = malloc((size_t)(c->num_components > 0 ? c->num_components : 1) * sizeof(int));
    sc->frames_sol           = malloc(sol_total * sizeof(double));
    sc->frames_prev_step_sol = malloc(sol_total * sizeof(double));
    sc->frames_older_sol     = malloc(sol_total * sizeof(double));
    sc->frames_iterm         = total_terms > 0 ? malloc((size_t)N * (size_t)total_terms * sizeof(double)) : NULL;
    sc->frames_flags         = c->num_components > 0 ? calloc((size_t)N * (size_t)c->num_components, sizeof(uint8_t)) : NULL;
    sc->frames_range         = sc->num_probes > 0 ? calloc((size_t)N * (size_t)sc->num_probes, sizeof(ProbeRange)) : NULL;
    sc->frames_sim           = calloc((size_t)N, sizeof(SteadySlotSim));
    sc->stateful_idx         = n_stateful > 0 ? malloc((size_t)n_stateful * sizeof(int)) : NULL;
    sc->frames_parts         = n_stateful > 0 ? calloc((size_t)N * (size_t)n_stateful, sizeof(SteadyPartSnap)) : NULL;
    sc->wake_peak            = calloc((size_t)sc->sol_size, sizeof(double));
    sc->wake_peak_tau        = calloc((size_t)sc->sol_size, sizeof(double));
    sc->wake_most            = calloc((size_t)sc->sol_size, sizeof(double));

    if (!sc->comp_term_off || !sc->frames_sol || !sc->frames_prev_step_sol || !sc->frames_older_sol ||
        (total_terms > 0 && !sc->frames_iterm) || (c->num_components > 0 && !sc->frames_flags) ||
        (sc->num_probes > 0 && !sc->frames_range) ||
        !sc->frames_sim || (n_stateful > 0 && (!sc->stateful_idx || !sc->frames_parts)) ||
        !sc->wake_peak || !sc->wake_peak_tau || !sc->wake_most) {
        free_frame_buffers(sc);
        return false;
    }

    int off = 0;
    for (int i = 0; i < c->num_components; i++) {
        sc->comp_term_off[i] = off;
        if (c->components[i]) off += c->components[i]->num_terminals;
    }
    int si = 0;
    for (int i = 0; i < sim->num_parts; i++) {
        if (part_needs_slot_snap(sim->parts[i].part))
            sc->stateful_idx[si++] = i;
    }
    return true;
}

static void save_common_wake(SteadyCache *sc, const Simulation *sim) {
    if (!sc || !sim || sim->solution_size != sc->sol_size) return;
    size_t bytes = (size_t)sc->sol_size * sizeof(double);
    if (sc->wake_peak) {
        if (sim->peak) memcpy(sc->wake_peak, sim->peak->data, bytes);
        else memset(sc->wake_peak, 0, bytes);
    }
    if (sc->wake_peak_tau) {
        if (sim->peak_tau) memcpy(sc->wake_peak_tau, sim->peak_tau->data, bytes);
        else memset(sc->wake_peak_tau, 0, bytes);
    }
    if (sc->wake_most) {
        if (sim->most) memcpy(sc->wake_most, sim->most->data, bytes);
        else memset(sc->wake_most, 0, bytes);
    }
}

static void record_display_frame(SteadyCache *sc, Circuit *c, Simulation *sim, int slot) {
    if (slot < 0 || slot >= sc->N || !sc->frames_sol || !sim->solution) return;
    if (!sim->step_has_currents) simulation_compute_terminal_currents(sim);

    size_t s_off = (size_t)slot * (size_t)sc->sol_size;
    size_t s_bytes = (size_t)sc->sol_size * sizeof(double);
    memcpy(&sc->frames_sol[s_off], sim->solution->data, s_bytes);
    if (sim->prev_step_solution && sim->prev_step_solution->size == sc->sol_size)
        memcpy(&sc->frames_prev_step_sol[s_off], sim->prev_step_solution->data, s_bytes);
    else
        memcpy(&sc->frames_prev_step_sol[s_off], sim->solution->data, s_bytes);
    if (sim->older_solution && sim->older_solution->size == sc->sol_size)
        memcpy(&sc->frames_older_sol[s_off], sim->older_solution->data, s_bytes);
    else
        memcpy(&sc->frames_older_sol[s_off], &sc->frames_prev_step_sol[s_off], s_bytes);

    SteadySlotSim *ss = &((SteadySlotSim *)sc->frames_sim)[slot];
    ss->time_at_snap     = sim->time;
    ss->top              = sim->top;
    ss->dt_actual        = sim->dt_actual;
    ss->last_step_dt     = sim->last_step_dt;
    ss->before_last_dt   = sim->before_last_dt;
    ss->swing            = sim->swing;
    ss->smooth_steps     = sim->smooth_steps;
    memcpy(ss->solved_to, sim->solved_to, sizeof ss->solved_to);
    ss->settle_switches  = sim->settle_switches;
    ss->settle_corner    = sim->settle_corner;
    ss->jump_taken       = sim->jump_taken;
    ss->after_jump_dt    = sim->after_jump_dt;
    ss->restart_storage  = sim->restart_storage;
    ss->switch_by        = sim->switch_by;
    ss->jump_by          = sim->jump_by;
    ss->events_from      = sim->events_from;
    ss->events           = sim->events;
    ss->last_event       = sim->last_event;
    ss->retune_countdown = sim->retune_countdown;
    ss->retune_done      = sim->retune_done;
    ss->retune_looks     = sim->retune_looks;

    for (int p = 0; p < sc->num_probes; p++) {
        ProbeRange *r = &sc->frames_range[(size_t)slot * (size_t)sc->num_probes + (size_t)p];
        *r = sim->sample_range[p];
        r->low_at -= sim->time;
        r->high_at -= sim->time;
    }

    if (sc->frames_parts && sc->stateful_idx && sc->num_stateful > 0) {
        SteadyPartSnap *ps = &((SteadyPartSnap *)sc->frames_parts)[(size_t)slot * (size_t)sc->num_stateful];
        for (int k = 0; k < sc->num_stateful; k++) {
            int pi = sc->stateful_idx[k];
            if (pi >= 0 && pi < sim->num_parts)
                save_part_snap(&ps[k], sim->parts[pi].part);
        }
    }

    double *it_dst = sc->frames_iterm ? &sc->frames_iterm[(size_t)slot * (size_t)sc->total_terms] : NULL;
    uint8_t *fl_dst = sc->frames_flags ? &sc->frames_flags[(size_t)slot * (size_t)sc->num_comps] : NULL;
    for (int i = 0; i < sc->num_comps && i < c->num_components; i++) {
        const Component *p = c->components[i];
        if (!p) continue;
        if (it_dst && p->num_terminals > 0) {
            memcpy(&it_dst[sc->comp_term_off[i]], p->terminal_current,
                   (size_t)p->num_terminals * sizeof(double));
        }
        if (fl_dst) {
            uint8_t f = 0;
            if (p->type == COMP_SPARK_GAP && p->props.spark_gap.conducting) f |= SFLAG_SPARK_ARC;
            if (p->type == COMP_ANALOG_SWITCH) {
                if (p->props.analog_switch.state) f |= SFLAG_ASW_STATE;
                if (p->latch.on[0]) f |= SFLAG_ASW_ARC;
            }
            if (p->type == COMP_RELAY && p->props.relay.energized) f |= SFLAG_RELAY_ENERG;
            if ((p->type == COMP_DPDT_DRIVEN || p->type == COMP_SPDT_DRIVEN) && p->props.dpdt_driven.thrown) f |= SFLAG_DPDT_THROWN;
            if (p->type == COMP_555_TIMER && p->props.timer_555.output) f |= SFLAG_555_OUT;
            switch (p->type) {
                case COMP_NOT_GATE: case COMP_AND_GATE: case COMP_OR_GATE:
                case COMP_NAND_GATE: case COMP_NOR_GATE: case COMP_XOR_GATE:
                case COMP_XNOR_GATE: case COMP_BUFFER: case COMP_TRISTATE_BUF:
                case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF:
                    if (p->props.logic_gate.state) f |= SFLAG_GATE_STATE;
                    break;
                default:
                    break;
            }
            fl_dst[i] = f;
        }
    }
}

static void apply_display_frame(const SteadyCache *sc, Circuit *c, Simulation *sim, int slot) {
    if (slot < 0 || slot >= sc->N || !sc->frames_sol || !sim->solution) return;
    if (sim->solution_size != sc->sol_size) return;

    restore_vector(sim->solution, &sc->frames_sol[(size_t)slot * (size_t)sc->sol_size], sc->sol_size);
    circuit_update_voltages(c, sim->solution);

    const double *it_src = sc->frames_iterm ? &sc->frames_iterm[(size_t)slot * (size_t)sc->total_terms] : NULL;
    const uint8_t *fl_src = sc->frames_flags ? &sc->frames_flags[(size_t)slot * (size_t)sc->num_comps] : NULL;

    for (int i = 0; i < sc->num_comps && i < c->num_components; i++) {
        Component *p = c->components[i];
        if (!p) continue;
        if (it_src && p->num_terminals > 0) {
            memcpy(p->terminal_current, &it_src[sc->comp_term_off[i]],
                   (size_t)p->num_terminals * sizeof(double));
        }
        uint8_t f = fl_src ? fl_src[i] : 0;
        switch (p->type) {
            case COMP_RESISTOR: case COMP_LOAD_HP: {
                const Node *a = circuit_get_node(c, p->node_ids[0]);
                const Node *b = circuit_get_node(c, p->node_ids[1]);
                double v = (a && b) ? (a->voltage - b->voltage) : 0.0;
                double pw = fabs(v * p->terminal_current[0]);
                p->props.resistor.power_dissipated = pw;
                p->thermal.power_dissipated = pw;
                break;
            }
            case COMP_SPARK_GAP:
                p->props.spark_gap.conducting = (f & SFLAG_SPARK_ARC) != 0;
                break;
            case COMP_ANALOG_SWITCH:
                if (!p->props.analog_switch.manual)
                    p->props.analog_switch.state = (f & SFLAG_ASW_STATE) != 0;
                p->latch.on[0] = (f & SFLAG_ASW_ARC) != 0;
                break;
            case COMP_RELAY:
                p->props.relay.energized = (f & SFLAG_RELAY_ENERG) != 0;
                break;
            case COMP_DPDT_DRIVEN: case COMP_SPDT_DRIVEN:
                p->props.dpdt_driven.thrown = (f & SFLAG_DPDT_THROWN) != 0;
                break;
            case COMP_555_TIMER:
                p->props.timer_555.output = (f & SFLAG_555_OUT) != 0;
                break;
            case COMP_NOT_GATE: case COMP_AND_GATE: case COMP_OR_GATE:
            case COMP_NAND_GATE: case COMP_NOR_GATE: case COMP_XOR_GATE:
            case COMP_XNOR_GATE: case COMP_BUFFER: case COMP_TRISTATE_BUF:
            case COMP_SCHMITT_INV: case COMP_SCHMITT_BUF:
                p->props.logic_gate.state = (f & SFLAG_GATE_STATE) != 0;
                break;
            case COMP_TOROID: {
                const Node *n0 = circuit_get_node(c, p->node_ids[0]);
                p->props.toroid.voltage = n0 ? n0->voltage : 0.0;
                break;
            }
            case COMP_LAMP: {
                const Node *a = circuit_get_node(c, p->node_ids[0]);
                const Node *b = circuit_get_node(c, p->node_ids[1]);
                double v = (a && b) ? (a->voltage - b->voltage) : 0.0;
                double R = component_lamp_ohms(p);
                if (R > 0 && p->props.lamp.power_rating > 0) {
                    double br = (v * v / R) / p->props.lamp.power_rating;
                    p->props.lamp.brightness = br > 4.0 ? 4.0 : br;
                } else {
                    p->props.lamp.brightness = 0.0;
                }
                break;
            }
            case COMP_ANTENNA_TX: {
                const Node *a = circuit_get_node(c, p->node_ids[0]);
                const Node *b = circuit_get_node(c, p->node_ids[1]);
                double v = (a && b) ? (a->voltage - b->voltage) : 0.0;
                p->props.antenna.voltage = v * p->props.antenna.gain;
                break;
            }
            default:
                break;
        }
    }

    /* Refresh exact per-slot inspector & runtime fields (BJT/MOSFET/BSIM3 op_*, varactor_cap,
     * inductor.current, capacitor_elec.voltage, lamp.brightness, antenna.voltage, etc.). */
    if (sc->frames_parts && sc->stateful_idx && sc->num_stateful > 0 &&
        sim->num_parts == sc->num_wake_parts) {
        const SteadyPartSnap *ps = &((const SteadyPartSnap *)sc->frames_parts)[(size_t)slot * (size_t)sc->num_stateful];
        for (int k = 0; k < sc->num_stateful; k++) {
            int pi = sc->stateful_idx[k];
            if (pi >= 0 && pi < sim->num_parts)
                apply_part_display_props(sim->parts[pi].part, &ps[k]);
        }
    }

    circuit_update_meter_readings(c);
}

static void push_history_point(const SteadyCache *sc, const Circuit *c, Simulation *sim, int slot, double t) {
    if (!sc || !sc->frames_sol || slot < 0 || slot >= sc->N) return;
    const double *sol = &sc->frames_sol[(size_t)slot * (size_t)sc->sol_size];
    double values[MAX_PROBES] = {0};
    for (int i = 0; i < c->num_probes && i < MAX_PROBES; i++) {
        int nid = c->probes[i].node_id;
        int idx = (nid >= 0 && nid < MAX_NODES) ? c->node_map[nid] : 0;
        values[i] = (idx > 0 && idx <= sc->sol_size) ? sol[idx - 1] : 0.0;
    }
    simulation_record_point(sim, t, values, sim->point_range);
}

/* What the probes did in `n` samples of the cycle from slot `from` on, the last of which ends at `t`. After a whole
 * cycle it is the same again, so no more than one is looked at. */
static void join_slots(const SteadyCache *sc, Simulation *sim, int64_t from, int64_t n, double t) {
    if (n <= 0 || !sc->frames_range) return;
    ProbeRange seen[MAX_PROBES] = {{0}};
    int64_t first = n > sc->N ? n - sc->N : 0;
    int slot = (int)(((from + first) % sc->N + sc->N) % sc->N);
    for (int64_t k = first; k < n; k++) {
        const ProbeRange *r = &sc->frames_range[(size_t)slot * (size_t)sc->num_probes];
        const double end = t - (double)(n - 1 - k) * sc->dt;
        for (int p = 0; p < sc->num_probes; p++) {
            const ProbeRange now = { r[p].low, r[p].high, end + r[p].low_at, end + r[p].high_at };
            if (k == first) seen[p] = now;
            else probe_range_join(&seen[p], &now);
        }
        if (++slot == sc->N) slot = 0;
    }
    simulation_join_point(sim, seen);
}

static void reset_cycle_power(SteadyCache *sc) {
    if (sc->cycle_power && sc->ref_parts > 0)
        memset(sc->cycle_power, 0, (size_t)sc->ref_parts * sizeof(double));
    if (sc->cycle_max_v && sc->ref_parts > 0)
        memset(sc->cycle_max_v, 0, (size_t)sc->ref_parts * sizeof(double));
    sc->cycle_power_n = 0;
}

/* ---- Has it settled? ----
 *
 * One cycle that looks like the one before is not enough. A filter with a time constant of 500 cycles changes by a
 * five-hundredth of what is left in each, so its cycles look alike long before it is there. What counts is how far it
 * still has to go. That is read from its last eight cycles: a value that closes in on something by a fixed share each
 * cycle went a in the first four and b in the next four, and has b²/(a - b) to go. */

/* A part that can turn a steady supply into a swing. A circuit with one may be balancing on a point it is about to
 * leave, and starts from less than the solver's rounding, so it is never taken for being at rest. The parts are listed
 * the other way round, for a new kind of part to be solved on until somebody has looked at it. */
static bool part_can_start(const Component *p) {
    switch (p->type) {
        case COMP_GROUND: case COMP_TEXT: case COMP_LABEL: case COMP_PIN: case COMP_BUS: case COMP_BUS_TAP:
        case COMP_TEST_POINT:
        case COMP_RESISTOR: case COMP_LOAD_HP: case COMP_POTENTIOMETER: case COMP_PHOTORESISTOR: case COMP_THERMISTOR:
        case COMP_CAPACITOR: case COMP_CAPACITOR_ELEC: case COMP_INDUCTOR: case COMP_TLINE:
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT: case COMP_TOROID: case COMP_LAMP: case COMP_FUSE:
        case COMP_DIODE: case COMP_ZENER: case COMP_SCHOTTKY: case COMP_LED: case COMP_PHOTODIODE: case COMP_VARACTOR:
        case COMP_LED_ARRAY: case COMP_LED_MATRIX: case COMP_7SEG_DISPLAY: case COMP_14SEG_DISPLAY:
        case COMP_HEX_DISPLAY: case COMP_BCD_DISPLAY:
        case COMP_DC_VOLTAGE: case COMP_DC_CURRENT: case COMP_AC_VOLTAGE: case COMP_AC_CURRENT: case COMP_SOURCE_3PH:
        case COMP_SQUARE_WAVE: case COMP_TRIANGLE_WAVE: case COMP_SAWTOOTH_WAVE: case COMP_CLOCK:
        case COMP_PULSE_SOURCE: case COMP_PULSE_CURRENT: case COMP_PWM_SOURCE: case COMP_BATTERY:
        case COMP_SPST_SWITCH: case COMP_SPDT_SWITCH: case COMP_DPDT_SWITCH: case COMP_PUSH_BUTTON:
        case COMP_LOGIC_INPUT: case COMP_LOGIC_OUTPUT: case COMP_VOLTMETER: case COMP_AMMETER: case COMP_WATTMETER:
            return false;
        case COMP_ANALOG_SWITCH:
            return !p->props.analog_switch.manual;
        default:
            return true;
    }
}

static void clear_extent(SteadyCache *sc) {
    for (int i = 0; i < sc->sol_size; i++) { sc->low[i] = 1e300; sc->high[i] = -1e300; sc->leap[i] = 0; }
    for (int i = 0; i < 2 * sc->ref_parts; i++) sc->state_peak[i] = 0;
}

/* The largest value of a row since the last look */
static double extent(const SteadyCache *sc, int row) {
    return sc->low[row] > sc->high[row] ? 0 : larger(fabs(sc->low[row]), fabs(sc->high[row]));
}

/* Look afresh: whatever was seen so far says nothing about what comes now */
static void forget_looks(SteadyCache *sc) {
    sc->look_count = sc->spread_at = 0;
    sc->obs_samples = sc->moved_at = 0;
    sc->capturing = false;
    sc->cap_pos = 0;
    sc->ring_count = sc->ring_head = 0;
    sc->cross_count = 0;
    sc->cyc_len = 0;
    clear_extent(sc);
    reset_cycle_power(sc);
}

static double *next_look(SteadyCache *sc) {
    return &sc->looks[(size_t)(sc->look_count++ % STEADY_LOOKS) * (size_t)sc->look_size];
}

/* Whether entry `e` of the looks has at most `tol` left to go. A drift of `creep` in four cycles is no matter, nor are
 * jumps to and fro by `jitter`. */
static bool nearly_there(const SteadyCache *sc, int e, double tol, double creep, double jitter) {
    double x[STEADY_LOOKS], low = 1e300, high = -1e300;
    int up = 0, down = 0;
    for (int k = 0; k < STEADY_LOOKS; k++) {
        x[k] = sc->looks[(size_t)((sc->look_count + k) % STEADY_LOOKS) * (size_t)sc->look_size + (size_t)e];
        if (!isfinite(x[k])) return false;
        low = smaller(low, x[k]);
        high = larger(high, x[k]);
        if (k) { up += x[k] > x[k - 1]; down += x[k] < x[k - 1]; }
    }
    if (high - low <= STEADY_ROUNDING * larger(fabs(low), fabs(high))) return true;
    if (up > 1 && down > 1) return high - low <= tol + jitter;      /* the solver's steps, and no direction */
    const double a = x[STEADY_LOOKS / 2] - x[0], b = x[STEADY_LOOKS - 1] - x[STEADY_LOOKS / 2];
    if (fabs(b) <= creep) return true;
    if (!(a * b > 0 && fabs(b) < fabs(a))) return false;    /* it turned round, or it does not slow down */
    return fabs(b) + b * b / (fabs(a) - fabs(b)) <= tol;
}

static bool looks_alike(const SteadyCache *sc, int e) {
    for (int k = 1; k < STEADY_LOOKS; k++)
        if (sc->looks[(size_t)k * (size_t)sc->look_size + (size_t)e] != sc->looks[e]) return false;
    return true;
}

/* How far entry `e` moved over the looks */
static double spread(const SteadyCache *sc, int e) {
    double low = 1e300, high = -1e300;
    for (int k = 0; k < STEADY_LOOKS; k++) {
        const double x = sc->looks[(size_t)k * (size_t)sc->look_size + (size_t)e];
        low = smaller(low, x);
        high = larger(high, x);
    }
    return high - low;
}

/* An oscillator that has not started yet is far below anything that is asked here, and grows. So what seems settled is
 * looked at again some cycles later, and has to move no more than it did. */
static bool nothing_grows(SteadyCache *sc) {
    if (!sc->can_start) return true;
    if (sc->spread_at && sc->look_count - sc->spread_at < STEADY_GROWTH) return false;
    bool grew = sc->spread_at == 0;
    for (int e = 0; !grew && e < sc->look_size; e++)
        grew = spread(sc, e) > 1.5 * sc->spread[e] + STEADY_ROUNDING * fabs(sc->looks[e]);
    if (!grew) return true;
    for (int e = 0; e < sc->look_size; e++) sc->spread[e] = spread(sc, e);
    sc->spread_at = sc->look_count;
    return false;
}

static bool has_settled(const SteadyCache *sc, double share, double floor, double creep) {
    if (sc->look_count < STEADY_LOOKS) return false;
    for (int i = 0; i < sc->sol_size; i++) {
        const double tol = share * extent(sc, i) + floor;
        if (!nearly_there(sc, i, tol, creep * tol, 0)) return false;
    }
    const double *last = &sc->looks[(size_t)((sc->look_count - 1) % STEADY_LOOKS) * (size_t)sc->look_size];
    for (int i = 0; i < sc->ref_parts; i++) {
        const int e = sc->sol_size + i * STATE_STRIDE;
        const double tol[STATE_STRIDE] = {
            share * sc->state_peak[2 * i] + floor, share * sc->state_peak[2 * i + 1] + floor,
            1e-3,                                                                   /* kelvin */
            0,                                                                      /* what is on and off */
            share * fabs(last[e + 4]) + floor, share * fabs(last[e + 5]) + floor };
        for (int k = 0; k < STATE_STRIDE; k++)
            if (k == 3 ? !looks_alike(sc, e + k) : !nearly_there(sc, e + k, tol[k], creep * tol[k], 0)) return false;
    }
    return true;
}

/* ---- Setup observation for current circuit ---- */

static void start_observing(SteadyCache *sc, Circuit *c, Simulation *sim, uint64_t fp) {
    steady_reset(sc);
    sc->fingerprint = fp;
    sc->dt = sim ? sim->time_step : 0.0;
    sc->ready_after = 0.0;
    sc->valid_until = 1e300;
    sc->pulse_end_t = 1e300;
    sc->period_rel_err = 0.0;

    if (!c || !sim || !sim->solution || sim->solution_size <= 0 || sim->num_parts <= 0 ||
        !(sim->time_step > 0.0) || !isfinite(sim->time_step) ||
        c->topology_dirty || sim->has_error || circuit_has_active_sweep(c)) {
        sc->status = STEADY_INELIGIBLE;
        return;
    }

    double t_period = 0.0;
    double period_err = 0.0;
    bool has_periodic = false;

    for (int i = 0; i < c->num_components; i++) {
        if (!inspect_part_eligibility(c->components[i], sim->time, sim->time_step,
                                      &t_period, &period_err, &sc->ready_after,
                                      &sc->valid_until, &sc->pulse_end_t, &has_periodic)) {
            sc->status = STEADY_INELIGIBLE;
            return;
        }
    }
    for (int i = 0; i < sim->num_parts; i++) {
        if (!inspect_part_eligibility(sim->parts[i].part, sim->time, sim->time_step,
                                      &t_period, &period_err, &sc->ready_after,
                                      &sc->valid_until, &sc->pulse_end_t, &has_periodic)) {
            sc->status = STEADY_INELIGIBLE;
            return;
        }
    }

    if (sc->valid_until <= sc->ready_after + 4.0 * sim->time_step) {
        sc->status = STEADY_INELIGIBLE;
        return;
    }

    size_t per_frame = compute_per_slot_bytes(c, sim, NULL, NULL);
    int max_N = per_frame > 0 ? (int)(STEADY_MAX_BYTES / per_frame) : 0;
    if (max_N > STEADY_MAX_SAMPLES) max_N = STEADY_MAX_SAMPLES;

    if (has_periodic) {
        int N = find_exact_cycle_samples(t_period, sim->time_step, max_N, &period_err);
        if (N <= 0) {
            sc->status = STEADY_INELIGIBLE;
            return;
        }
        sc->mode = STEADY_MODE_DRIVEN;
        sc->N = N;
        sc->period_rel_err = period_err;
    } else {
        sc->mode = STEADY_MODE_DC;
        sc->N = 1;
    }

    sc->sol_size = sim->solution_size;
    sc->ref_parts = sim->num_parts;
    for (int i = 0; i < sim->num_parts && !sc->can_start; i++)
        sc->can_start = sim->parts[i].part && part_can_start(sim->parts[i].part);
    const size_t rows = (size_t)sc->sol_size, np = (size_t)sc->ref_parts;
    const size_t at_end = rows + np * STATE_STRIDE, of_own = 2 * rows + 1 + np;
    sc->look_size   = (int)(at_end > of_own ? at_end : of_own);
    sc->looks       = calloc((size_t)STEADY_LOOKS * (size_t)sc->look_size, sizeof(double));
    sc->spread      = calloc((size_t)sc->look_size, sizeof(double));
    sc->low         = calloc(rows, sizeof(double));
    sc->high        = calloc(rows, sizeof(double));
    sc->leap        = calloc(rows, sizeof(double));
    sc->cyc_mean    = calloc(rows, sizeof(double));
    sc->cyc_square  = calloc(rows, sizeof(double));
    sc->ref_sol     = calloc(rows, sizeof(double));
    sc->ref_state   = calloc(np * STATE_STRIDE, sizeof(double));
    sc->state_peak  = calloc(np * 2, sizeof(double));
    sc->cycle_power = calloc(np, sizeof(double));
    sc->cycle_max_v = calloc(np, sizeof(double));
    sc->watts       = calloc(np, sizeof(double));
    if (!sc->looks || !sc->spread || !sc->low || !sc->high || !sc->leap || !sc->cyc_mean || !sc->cyc_square || !sc->ref_sol || !sc->ref_state ||
        !sc->state_peak || !sc->cycle_power || !sc->cycle_max_v || !sc->watts) {
        steady_reset(sc);
        sc->status = STEADY_INELIGIBLE;
        return;
    }
    forget_looks(sc);
    sc->status = STEADY_OBSERVING;
}

static bool promote_to_auto_osc(SteadyCache *sc, const Circuit *c, const Simulation *sim) {
    int ring_cap = STEADY_AUTO_RING;
    size_t row_bytes = (size_t)sc->sol_size * sizeof(double)
                     + (size_t)(sc->ref_parts > 0 ? sc->ref_parts : 1) * STATE_STRIDE * sizeof(double);
    if (row_bytes == 0) return false;
    if ((size_t)ring_cap * row_bytes > (STEADY_MAX_BYTES / 2))
        ring_cap = (int)((STEADY_MAX_BYTES / 2) / row_bytes);
    if (ring_cap < 128) return false;

    free(sc->ring_sol);
    free(sc->ring_state);
    sc->ring_sol   = malloc((size_t)ring_cap * (size_t)sc->sol_size * sizeof(double));
    sc->ring_state = malloc((size_t)ring_cap * (size_t)(sc->ref_parts > 0 ? sc->ref_parts : 1) * STATE_STRIDE * sizeof(double));
    if (!sc->ring_sol || !sc->ring_state) {
        free(sc->ring_sol); sc->ring_sol = NULL;
        free(sc->ring_state); sc->ring_state = NULL;
        return false;
    }

    int watch = 0;
    if (c->num_probes > 0) {
        int nid = c->probes[0].node_id;
        int idx = (nid >= 0 && nid < MAX_NODES) ? c->node_map[nid] : 0;
        if (idx > 0 && idx <= sim->solution_size) watch = idx - 1;
    }
    sc->mode = STEADY_MODE_AUTO_OSC;
    sc->ring_cap = ring_cap;
    sc->watch_row = watch;
    sc->watch_min = sc->watch_max = 0;      /* known after the first 256 samples */
    memset(sc->cyc_mean, 0, (size_t)sc->sol_size * sizeof(double));
    memset(sc->cyc_square, 0, (size_t)sc->sol_size * sizeof(double));
    forget_looks(sc);
    sc->N = 0;
    return true;
}

static void accumulate_cycle_power(SteadyCache *sc, const Circuit *c, const Simulation *sim) {
    if (!sc->cycle_power || !sc->cycle_max_v) return;
    for (int i = 0; i < sc->ref_parts && i < sim->num_parts; i++) {
        const Component *p = sim->parts[i].part;
        if (!p) continue;
        sc->cycle_power[i] += p->thermal.power_dissipated;
        if (p->type == COMP_CAPACITOR_ELEC) {
            const Node *a = circuit_get_node((Circuit *)c, p->node_ids[0]);
            const Node *b = circuit_get_node((Circuit *)c, p->node_ids[1]);
            double v = (a && b) ? fabs(a->voltage - b->voltage) : 0.0;
            if (v > sc->cycle_max_v[i]) sc->cycle_max_v[i] = v;
        }
    }
    sc->cycle_power_n++;
}

static void apply_phase_slip_cap(SteadyCache *sc, double now) {
    if (sc->mode == STEADY_MODE_DRIVEN && sc->period_rel_err > 1e-13 && sc->N > 0 && sc->dt > 0) {
        /* Cap replay duration so cumulative phase slip never exceeds 1e-4 cycles (0.036 deg). */
        double max_cycles = 1e-4 / sc->period_rel_err;
        double cap_t = now + max_cycles * (double)sc->N * sc->dt;
        if (cap_t < sc->valid_until) sc->valid_until = cap_t;
    }
}

/* ---- Public API ---- */

void steady_wake(SteadyCache *sc, Circuit *circuit, Simulation *sim, bool topology_changed) {
    if (!sc || sc->status != STEADY_LOCKED) return;
    sc->wake_count++;

    if (!topology_changed && circuit && sim && sc->frames_sol && sc->frames_sim &&
        sim->solution && sim->solution_size == sc->sol_size &&
        sim->num_parts == sc->num_wake_parts && sc->N > 0) {
        int slot = (sc->phase + sc->N - 1) % sc->N;
        restore_slot_wake(sc, sim, slot);
        circuit_update_voltages(circuit, sim->solution);
        circuit_update_meter_readings(circuit);
    }
    steady_reset(sc);
}

bool steady_prepare_frame(SteadyCache *sc, Circuit *circuit, Simulation *sim, bool allow_steady) {
    if (!sc || !circuit || !sim) return false;

    if (!allow_steady || sim->state != SIM_RUNNING || sim->has_error ||
        circuit->topology_dirty || sim->history_decimate_factor == 0) {
        if (sc->status == STEADY_LOCKED) {
            bool topo = circuit->topology_dirty || sim->has_error || sim->state != SIM_RUNNING;
            steady_wake(sc, circuit, sim, topo);
        } else if (!allow_steady || circuit->topology_dirty) {
            steady_reset(sc);
        }
        return false;
    }

    uint64_t fp = steady_fingerprint(circuit, sim);

    if (sc->status == STEADY_LOCKED) {
        if (fp != sc->fingerprint || sim->time_step != sc->dt ||
            sim->solution_size != sc->sol_size || sim->num_parts != sc->num_wake_parts ||
            sim->time + 3.0 * sc->dt >= sc->valid_until) {
            steady_wake(sc, circuit, sim, false);
            start_observing(sc, circuit, sim, fp);
            return false;
        }
        return true;
    }

    /* Re-arm observation once an expired kick-pulse window has passed so we can re-lock. */
    if (sc->status == STEADY_OBSERVING && sc->valid_until < 1e299 && sim->time >= sc->pulse_end_t) {
        start_observing(sc, circuit, sim, fp);
        return false;
    }

    if (sc->status == STEADY_IDLE || fp != sc->fingerprint ||
        sim->time_step != sc->dt ||
        (sc->status == STEADY_OBSERVING && (sim->solution_size != sc->sol_size || sim->num_parts != sc->ref_parts))) {
        start_observing(sc, circuit, sim, fp);
    }
    return false;
}

static void lock_cycle(SteadyCache *sc, const Simulation *sim) {
    save_common_wake(sc, sim);
    for (int i = 0; i < sc->ref_parts && i < sim->num_parts; i++)
        sc->watts[i] = sc->cycle_power_n > 0 ? sc->cycle_power[i] / sc->cycle_power_n
                     : sim->parts[i].part ? sim->parts[i].part->thermal.power_dissipated : 0;
    sc->phase = 0;
    sc->capturing = false;
    sc->status = STEADY_LOCKED;
}

/* Nothing in it moves by itself: at rest once it has stopped moving. */
static void observe_at_rest(SteadyCache *sc, Circuit *circuit, Simulation *sim) {
    if (++sc->obs_samples % STEADY_DC_LOOK) return;
    double *look = next_look(sc);
    capture_boundary_state(sim, look, look + sc->sol_size, sc->ref_parts);
    bool quiet = true, moved = false;
    for (int i = 0; quiet && i < sc->sol_size; i++) {
        const double by = sc->high[i] - sc->low[i];
        moved = moved || by > STEADY_ROUNDING * larger(extent(sc, i), 1e-3);
        quiet = by <= STEADY_DC_SHARE * extent(sc, i) + STEADY_DC_FLOOR;
    }
    if (moved || !quiet) sc->moved_at = sc->obs_samples;
    const bool may_start = sc->can_start && sc->obs_samples - sc->moved_at < STEADY_LONG_REST;
    if (quiet && !may_start && has_settled(sc, STEADY_DC_SHARE, STEADY_DC_FLOOR, 0)) {
        if (alloc_capture_frames(sc, circuit, sim, 1)) {
            record_display_frame(sc, circuit, sim, 0);
            reset_cycle_power(sc);
            lock_cycle(sc, sim);
        } else {
            sc->status = STEADY_INELIGIBLE;
        }
        return;
    }
    clear_extent(sc);
    if (!quiet && sc->look_count > 1) promote_to_auto_osc(sc, circuit, sim);
}

static void observe_driven(SteadyCache *sc, Circuit *circuit, Simulation *sim) {
    if (sc->obs_samples > 0) accumulate_cycle_power(sc, circuit, sim);
    if (sc->capturing) record_display_frame(sc, circuit, sim, sc->cap_pos++);
    if (sc->obs_samples++ % sc->N) return;

    double *look = next_look(sc);
    capture_boundary_state(sim, look, look + sc->sol_size, sc->ref_parts);
    if (has_settled(sc, 1e-4, 1e-7, STEADY_CREEP) && cycle_thermal_is_safe(sc, circuit, sim) &&
        (sc->capturing || nothing_grows(sc))) {
        if (sc->capturing && sc->cap_pos == sc->N) {
            lock_cycle(sc, sim);
            apply_phase_slip_cap(sc, sim->time);
            return;
        }
        if (alloc_capture_frames(sc, circuit, sim, sc->N)) {
            sc->capturing = true;
            sc->cap_pos = 0;
        } else {
            sc->status = STEADY_INELIGIBLE;
        }
    } else {
        sc->capturing = false;
    }
    clear_extent(sc);
    reset_cycle_power(sc);
}

/* The end of the recorded cycle has to meet its beginning. A cycle is not a whole number of samples long, so the two
 * are up to a thousandth of a cycle apart. */
static void finish_own_cycle(SteadyCache *sc, Circuit *circuit, Simulation *sim) {
    double *state = malloc((size_t)(sc->ref_parts > 0 ? sc->ref_parts : 1) * STATE_STRIDE * sizeof(double));
    double *size = malloc((size_t)sc->sol_size * sizeof(double));
    bool ok = state && size && cycle_thermal_is_safe(sc, circuit, sim);
    if (ok) {
        capture_boundary_state(sim, NULL, state, sc->ref_parts);
        for (int r = 0; r < sc->sol_size; r++) {
            double swing = sc->high[r] - sc->low[r], big = extent(sc, r);
            size[r] = swing > 1e-3 ? swing : larger(big, 1.0);
        }
        ok = compare_boundary_state(sim->solution->data, sc->ref_sol, size, sc->sol_size, state, sc->ref_state,
                                    sc->state_peak, sc->ref_parts, 1.5e-2, 5e-4, 1e-3);
    }
    free(state);
    free(size);
    if (ok) lock_cycle(sc, sim);
    else forget_looks(sc);
}

/* An earlier crossing that lies a whole number of samples back, to within a thousandth of the time between: the
 * recording is that much too fast or too slow. */
static int own_cycle_samples(const SteadyCache *sc, int slot, int now, double alpha) {
    const size_t n = (size_t)sc->sol_size;
    const int before = (slot + sc->ring_cap - 1) % sc->ring_cap;
    const double *x = &sc->ring_sol[(size_t)slot * n], *x_before = &sc->ring_sol[(size_t)before * n];
    int best = 0;
    double best_off = 1e-3;
    for (int c = sc->cross_count - 2; c >= 0; c--) {
        const int samples = now - sc->cross_hist[c];
        if (samples < 8) continue;
        if (samples >= sc->ring_count - 2 || (double)samples * sc->dt > STEADY_MAX_PERIOD_S) break;
        const double off = fabs(alpha - sc->cross_alpha[c]) / samples;
        if (off >= best_off) continue;
        const int then = (slot + sc->ring_cap - samples) % sc->ring_cap, then_before = (then + sc->ring_cap - 1) % sc->ring_cap;
        const double *y = &sc->ring_sol[(size_t)then * n], *y_before = &sc->ring_sol[(size_t)then_before * n];
        const double beta = sc->cross_alpha[c];
        bool same = true;
        for (int r = 0; same && r < sc->sol_size; r++) {
            const double swing = sc->high[r] - sc->low[r];
            const double size = swing > 1e-3 ? swing : larger(extent(sc, r), 1.0);
            same = fabs(x_before[r] + alpha * (x[r] - x_before[r]) - y_before[r] - beta * (y[r] - y_before[r]))
                   <= 2e-3 * size + 1e-4;
        }
        const size_t states = (size_t)sc->ref_parts * STATE_STRIDE;
        for (int i = 0; same && i < sc->ref_parts; i++)
            same = sc->ring_state[(size_t)slot * states + (size_t)(i * STATE_STRIDE + 3)] ==
                   sc->ring_state[(size_t)then * states + (size_t)(i * STATE_STRIDE + 3)];
        if (same) { best = samples; best_off = off; }
    }
    return best;
}

/* An edge takes one sample or two, and a wave with edges does not say where in the sample they were. */
static bool has_edges(double leap, double swing) { return leap > .25 * swing; }

/* Whether each cycle of an oscillator is like the last: the mean and the effective value of every row, and its length.
 * They are taken between the crossings themselves and not between samples, or they would jitter by a sample. */
static bool own_cycle_settled(const SteadyCache *sc) {
    if (sc->look_count < STEADY_LOOKS) return false;
    const int n = sc->sol_size;
    const double *last = &sc->looks[(size_t)((sc->look_count - 1) % STEADY_LOOKS) * (size_t)sc->look_size];
    const double length = last[2 * n];
    const int w = sc->watch_row;
    const bool timed = !has_edges(sc->leap[w], sc->high[w] - sc->low[w]);       /* to a small part of a sample */
    for (int r = 0; r < n; r++) {
        /* An edge falls between two samples, now nearer to one and now to the other. A cycle of 208.06 samples moves it by
           .06 of one each time, all in one direction, and its mean with it. With the cycle timed by a smooth wave that is
           known for what it is, and the smooth waves show whether anything really drifts. */
        const double swing = sc->high[r] - sc->low[r], tol = 2e-3 * last[n + r] + 1e-6, jitter = swing / length;
        if (timed && has_edges(sc->leap[r], swing) && spread(sc, r) <= tol + jitter && spread(sc, n + r) <= tol + jitter) continue;
        if (!nearly_there(sc, r, tol, STEADY_CREEP * tol, jitter) ||
            !nearly_there(sc, n + r, tol, STEADY_CREEP * tol, jitter)) return false;
    }
    if (!nearly_there(sc, 2 * n, 1e-3 * length, STEADY_CREEP * 1e-3 * length, 1)) return false;
    for (int i = 0; i < sc->ref_parts; i++)
        if (!nearly_there(sc, 2 * n + 1 + i, 1e-3, STEADY_CREEP * 1e-3, 0)) return false;
    return true;
}

static void observe_auto_osc(SteadyCache *sc, Circuit *circuit, Simulation *sim) {
    const int n = sc->sol_size;
    /* The solver picks an oscillator's sample time by its own look at it. Before that its frequency may be off. */
    if (!sc->capturing && (sim->retune_looks < 1 || (sim->retune_done == 1 && sim->retune_looks < 2))) return;

    if (sc->capturing) {
        accumulate_cycle_power(sc, circuit, sim);
        record_display_frame(sc, circuit, sim, sc->cap_pos++);
        if (sc->cap_pos >= sc->N) finish_own_cycle(sc, circuit, sim);
        return;
    }

    const int slot = sc->ring_head, before = (slot + sc->ring_cap - 1) % sc->ring_cap;
    double *x = &sc->ring_sol[(size_t)slot * (size_t)n];
    const double *was = &sc->ring_sol[(size_t)before * (size_t)n];
    capture_boundary_state(sim, x, &sc->ring_state[(size_t)slot * (size_t)sc->ref_parts * STATE_STRIDE], sc->ref_parts);
    sc->ring_head = (slot + 1) % sc->ring_cap;
    if (sc->ring_count < sc->ring_cap) sc->ring_count++;
    const int now = sc->obs_samples++;

    /* Every so often: the row to follow, its middle, and whether anything moves at all */
    if (sc->obs_samples % 256 == 0) {
        const int window = sc->ring_count < 512 ? sc->ring_count : 512;
        int best = 0, smooth = -1;
        double best_low = 0, best_high = 0, best_leap = 0, smooth_low = 0, smooth_high = 0, low = 0, high = 0, leap = 0;
        bool quiet = true;
        for (int r = 0; r < n; r++) {
            double lo = 1e300, hi = -1e300, most = 0, after = 0;
            for (int k = 0; k < window; k++) {
                double v = sc->ring_sol[(size_t)((slot + sc->ring_cap - k) % sc->ring_cap) * (size_t)n + (size_t)r];
                lo = smaller(lo, v);
                hi = larger(hi, v);
                if (k) most = larger(most, fabs(v - after));
                after = v;
            }
            if (r == sc->watch_row) { low = lo; high = hi; leap = most; }
            if (hi - lo > best_high - best_low) { best = r; best_low = lo; best_high = hi; best_leap = most; }
            if (most <= .1 * (hi - lo) && hi - lo > smooth_high - smooth_low) { smooth = r; smooth_low = lo; smooth_high = hi; }
            quiet = quiet && hi - lo <= STEADY_DC_SHARE * larger(fabs(lo), fabs(hi)) + STEADY_DC_FLOOR;
        }
        /* The widest wave tells the cycles apart best, unless it is all edges and a smooth one can say when each one ends:
           the ramp of the capacitor and not the output of the comparator. */
        if (has_edges(best_leap, best_high - best_low) && smooth_high - smooth_low > larger(1e-3, .01 * (best_high - best_low))) {
            best = smooth;
            best_low = smooth_low;
            best_high = smooth_high;
            best_leap = 0;
        }
        if (quiet) {
            sc->mode = STEADY_MODE_DC;
            sc->N = 1;
            forget_looks(sc);
            return;
        }
        if (best != sc->watch_row && (high - low < 1e-3 || (has_edges(leap, high - low) && !best_leap))) {
            sc->watch_row = best;
            low = best_low;
            high = best_high;
            sc->cross_count = sc->look_count = sc->spread_at = 0;
            sc->watch_min = low;
            sc->watch_max = high;
            return;
        }
        sc->watch_min = low;
        sc->watch_max = high;
    }
    if (now == 0) return;

    const int w = sc->watch_row;
    const double middle = 0.5 * (sc->watch_min + sc->watch_max);
    const bool crossed = sc->watch_max - sc->watch_min > 1e-3 && was[w] < middle && x[w] >= middle;
    const double alpha = crossed ? (middle - was[w]) / (x[w] - was[w]) : 1;
    for (int r = 0; r < n; r++) {
        const double c = was[r] + alpha * (x[r] - was[r]);
        sc->leap[r] = larger(sc->leap[r], fabs(x[r] - was[r]));
        sc->cyc_mean[r] += alpha * (was[r] + c) / 2;
        sc->cyc_square[r] += alpha * (was[r] * was[r] + was[r] * c + c * c) / 3;
    }
    sc->cyc_len += alpha;
    if (!crossed) return;

    if (sc->cross_count == 16) {
        memmove(sc->cross_hist, sc->cross_hist + 1, 15 * sizeof sc->cross_hist[0]);
        memmove(sc->cross_alpha, sc->cross_alpha + 1, 15 * sizeof sc->cross_alpha[0]);
        sc->cross_count--;
    }
    const bool whole = sc->cross_count > 0;             /* the first crossing only starts a cycle */
    sc->cross_hist[sc->cross_count] = now;
    sc->cross_alpha[sc->cross_count++] = alpha;
    if (whole) {
        double *look = next_look(sc);
        for (int r = 0; r < n; r++) {
            look[r] = sc->cyc_mean[r] / sc->cyc_len;
            look[n + r] = sqrt(sc->cyc_square[r] / sc->cyc_len);
        }
        look[2 * n] = sc->cyc_len;
        for (int i = 0; i < sc->ref_parts; i++)
            look[2 * n + 1 + i] = sc->ring_state[((size_t)slot * (size_t)sc->ref_parts + (size_t)i) * STATE_STRIDE + 2];
    }
    for (int r = 0; r < n; r++) {
        const double c = was[r] + alpha * (x[r] - was[r]);
        sc->cyc_mean[r] = (1 - alpha) * (c + x[r]) / 2;
        sc->cyc_square[r] = (1 - alpha) * (c * c + c * x[r] + x[r] * x[r]) / 3;
    }
    sc->cyc_len = 1 - alpha;

    const int samples = own_cycle_settled(sc) && nothing_grows(sc) ? own_cycle_samples(sc, slot, now, alpha) : 0;
    clear_extent(sc);
    if (samples > 0 && alloc_capture_frames(sc, circuit, sim, samples)) {
        memcpy(sc->ref_sol, x, (size_t)n * sizeof(double));
        memcpy(sc->ref_state, &sc->ring_state[(size_t)slot * (size_t)sc->ref_parts * STATE_STRIDE],
               (size_t)sc->ref_parts * STATE_STRIDE * sizeof(double));
        reset_cycle_power(sc);
        sc->capturing = true;
        sc->cap_pos = 0;
    }
}

void steady_observe_sample(SteadyCache *sc, Circuit *circuit, Simulation *sim) {
    if (!sc || sc->status != STEADY_OBSERVING || !circuit || !sim || !sim->solution || sim->mid_sample) return;
    if (sim->solution_size != sc->sol_size || sim->num_parts != sc->ref_parts) {
        steady_reset(sc);
        return;
    }
    /* Once the scope is populated, past a start-up kick or delay, and safely before the next one */
    if (sim->history_count < 200 || sim->time < sc->ready_after) return;
    if (sim->time + 3.0 * sc->dt >= sc->valid_until || !sim->converged || sim->stuck || sim->has_error ||
        !step_thermal_and_transient_safe(circuit, sim, sc->mode == STEADY_MODE_DC)) {
        forget_looks(sc);
        return;
    }
    for (int i = 0; i < sc->sol_size; i++) {
        const double v = sim->solution->data[i];
        if (v < sc->low[i]) sc->low[i] = v;
        if (v > sc->high[i]) sc->high[i] = v;
    }
    /* A probe that moves between two samples and is back in time for the next is not at rest. */
    for (int p = 0; sc->mode == STEADY_MODE_DC && p < circuit->num_probes && p < MAX_PROBES; p++) {
        const int node = circuit->probes[p].node_id, row = node >= 0 && node < MAX_NODES ? circuit->node_map[node] - 1 : -1;
        if (row < 0 || row >= sc->sol_size) continue;
        sc->low[row] = smaller(sc->low[row], sim->sample_range[p].low);
        sc->high[row] = larger(sc->high[row], sim->sample_range[p].high);
    }
    for (int i = 0; i < sc->ref_parts; i++) {
        const Component *p = sim->parts[i].part;
        if (!p) continue;
        sc->state_peak[2 * i] = larger(sc->state_peak[2 * i], fabs(p->cap_vc));
        sc->state_peak[2 * i + 1] = larger(sc->state_peak[2 * i + 1], fabs(p->trap_i_prev));
    }
    if (sc->mode == STEADY_MODE_DC) observe_at_rest(sc, circuit, sim);
    else if (sc->mode == STEADY_MODE_DRIVEN) observe_driven(sc, circuit, sim);
    else if (sc->mode == STEADY_MODE_AUTO_OSC) observe_auto_osc(sc, circuit, sim);
}

long steady_replay(SteadyCache *sc, Circuit *circuit, Simulation *sim,
                   long target, bool show_flow, double display_dt,
                   unsigned int *flow_phase) {
    if (!sc || sc->status != STEADY_LOCKED || !circuit || !sim || target <= 0) return 0;

    /* Clamp target so exact-slot wake-up always happens strictly before valid_until. */
    bool hit_limit = false;
    double stop_t = sc->valid_until - 3.0 * sc->dt;
    if (sim->time + (double)target * sc->dt >= stop_t) {
        double avail = (stop_t - sim->time) / sc->dt;
        int64_t max_t = (avail >= 1.0 && avail < (double)INT64_MAX) ? (int64_t)floor(avail) : 0;
        if (max_t <= 0) {
            steady_wake(sc, circuit, sim, false);
            return 0;
        }
        if ((int64_t)target > max_t) {
            target = (long)max_t;
            hit_limit = true;
        }
    }

    int N = sc->N > 0 ? sc->N : 1;
    int decim = sim->history_decimate_factor > 0 ? sim->history_decimate_factor : 1;
    int64_t p0 = sc->phase % N;
    if (p0 < 0) p0 += N;
    int64_t cnt = sim->history_decimate_counter % decim;
    if (cnt < 0) cnt += decim;

    /* O(1) fast-forward in 64-bit arithmetic (avoids 32-bit LLP64 long overflow for decim >= 214749). */
    int64_t max_keep = (int64_t)MAX_HISTORY * (int64_t)decim;
    int64_t remain = (int64_t)target;
    if (remain > max_keep) {
        int64_t skip = remain - max_keep;
        sim->time += (double)skip * sc->dt;
        p0 = (p0 + skip) % N;
        cnt = (cnt + skip) % decim;
        remain = max_keep;
        sim->point_open = false;
        join_slots(sc, sim, p0 - cnt, cnt, sim->time);
    }

    /* Emit only the decimated history points over `remain` samples in O(remain / decim) time. */
    int64_t to_first = (int64_t)decim - cnt;
    int64_t pos = 0;
    while (pos + to_first <= remain) {
        pos += to_first;
        double t_sample = sim->time + (double)pos * sc->dt;
        int slot = (int)((p0 + pos - 1) % N);
        join_slots(sc, sim, p0 + pos - to_first, to_first, t_sample);
        push_history_point(sc, circuit, sim, slot, t_sample);
        to_first = decim;
    }
    sim->history_decimate_counter = (int)((cnt + remain) % decim);
    sim->time += (double)remain * sc->dt;
    join_slots(sc, sim, p0 + pos, remain - pos, sim->time);
    sc->phase = (int)((p0 + remain) % N);

    /* Keep flow animation sampling identical to the live loop (two observation points per frame
     * when target >= 16 so rectifier pulses and 60 Hz waves animate smoothly without aliasing). */
    int end_slot = (sc->phase + N - 1) % N;
    for (int i = 0; i < sc->ref_parts && i < sim->num_parts; i++)
        if (sim->parts[i].part && !sim->parts[i].block)
            simulation_replay_heat(sim->parts[i].part, sc->watts[i], (double)target * sc->dt);
    if (show_flow && flow_phase && target >= 16) {
        long mid_step = flow_sample_step(flow_phase, target / 2);
        int mid_slot = (int)((p0 + (int64_t)mid_step - 1) % N);
        if (mid_slot < 0) mid_slot += N;
        apply_display_frame(sc, circuit, sim, mid_slot);
        circuit_update_wire_currents(circuit);
        circuit_observe_flow(circuit, display_dt * 0.5);
        apply_display_frame(sc, circuit, sim, end_slot);
        circuit_update_wire_currents(circuit);
        circuit_observe_flow(circuit, display_dt * 0.5);
    } else {
        apply_display_frame(sc, circuit, sim, end_slot);
        if (show_flow) {
            circuit_update_wire_currents(circuit);
            circuit_observe_flow(circuit, display_dt);
        }
    }

    sim->step_has_currents = true;
    sim->converged = true;
    sim->stuck = false;
    sim->step_rejections = 0;
    sim->adaptive_factor = 1.0;
    sim->sample_end = sim->time;
    sc->locked_frames++;
    if (hit_limit) steady_wake(sc, circuit, sim, false);
    return target;
}
