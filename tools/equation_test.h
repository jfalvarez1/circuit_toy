/* ---------------------------------------------------------------------------------------
 * --equation-test [NAME]: what a circuit's sheet says is what its parts give.
 *
 * The equations and numbers beside a circuit are typed, and so are the values of its parts, and nothing held the two
 * together: a phase shift oscillator said 6.5 kHz and ran at 5.8, a capacitor "done in 10 ms" was done in 3.
 *
 * Each number is read out of the text itself (the circuit's name, its description, its captions and its note), never
 * typed a second time here. What it has to be is worked out from the parts as placed, and for a claim about what the
 * circuit does, from a run. So a changed text fails, and so does a changed part. Every number with a unit has to be
 * in the table, checked or given with the reason why it cannot be, and so has every circuit: a new one that is not
 * here fails. With a name, it shows all it did for that circuit.
 *
 * What a row says: the words around the number, which is the #. Blanks do not count, | separates several places, and
 * every place that matches has to be right. An @ stands before the name, the description and the sheet. LaTeX is read
 * as plain text: \frac{I}{2fC} = 0.9\,\text{V} is (I)/(2fC) = 0.9 V.
 * What it is: a formula. R3 is the third thing placed, a resistor (X3 where the part's own name starts with a digit),
 * R3.b.max the highest voltage on its second pin, R3.v, R3.i and R3.p the voltage across it, the current into its
 * first pin and its power, OUT.avg the mean at the probe called OUT, was.OUT.avg the same before the change in `set`.
 * ------------------------------------------------------------------------------------- */

#include <limits.h>

#define EQ_ROWS 26

typedef struct {
    const char *says, *is, *set;
    double tol;                 /* a share of the value, on top of the rounding of the number as printed */
    const char *why;            /* the reason for tol, or for a number that is not checked */
} EqRow;

typedef struct {
    double run, from, dt;       /* one run for the whole sheet: its length, where the looking starts, its step */
    const char *none;           /* why there is no number to check */
    EqRow row[EQ_ROWS];
} EqSheet;

#define GIVEN(words, reason) { words, NULL, NULL, 0, reason }
#define TRY "a value for the reader to try"
#define ABOUT "said as \"about\""

#include "equation_table.h"

#define EQ_TRACES 24
#define EQ_TEXT 8192

typedef struct { bool was; int plus, minus, part; } EqTrace;    /* nodes, or the part whose current or power it is */

typedef struct {
    CircuitTemplateType t;
    Circuit *c;
    const EqSheet *sheet;
    EqTrace trace[EQ_TRACES];
    int traces;
    double *wave[EQ_TRACES], *at[2];    /* [1]: before the change in `set` */
    int n[2], room[2];
    bool ran;
    int asked, measured;
    char err[160];
} EqBench;

/* ---- the parts ---- */
#define EQP(type, name, field) { type, name, offsetof(Component, props.field) }
static const struct { ComponentType type; const char *name; size_t at; } eq_props[] = {
    EQP(COMP_RESISTOR, "", resistor.resistance), EQP(COMP_RESISTOR, "pmax", resistor.power_rating),
    EQP(COMP_CAPACITOR, "", capacitor.capacitance), EQP(COMP_CAPACITOR, "esr", capacitor.esr), EQP(COMP_CAPACITOR, "v0", capacitor.voltage),
    EQP(COMP_CAPACITOR_ELEC, "", capacitor_elec.capacitance),
    EQP(COMP_INDUCTOR, "", inductor.inductance), EQP(COMP_INDUCTOR, "dcr", inductor.dcr),
    EQP(COMP_DC_VOLTAGE, "", dc_voltage.voltage), EQP(COMP_DC_VOLTAGE, "rs", dc_voltage.r_series),
    EQP(COMP_AC_VOLTAGE, "", ac_voltage.amplitude), EQP(COMP_AC_VOLTAGE, "f", ac_voltage.frequency),
    EQP(COMP_AC_VOLTAGE, "off", ac_voltage.offset), EQP(COMP_AC_VOLTAGE, "ph", ac_voltage.phase),
    EQP(COMP_DC_CURRENT, "", dc_current.current), EQP(COMP_AC_CURRENT, "", ac_current.amplitude),
    EQP(COMP_SQUARE_WAVE, "", square_wave.amplitude), EQP(COMP_SQUARE_WAVE, "off", square_wave.offset), EQP(COMP_SQUARE_WAVE, "f", square_wave.frequency),
    EQP(COMP_CLOCK, "f", clock.frequency), EQP(COMP_SOURCE_3PH, "", source_3ph.v_peak),
    EQP(COMP_PULSE_SOURCE, "", pulse_source.v_high), EQP(COMP_PULSE_SOURCE, "delay", pulse_source.delay),
    EQP(COMP_PULSE_SOURCE, "pw", pulse_source.pulse_width), EQP(COMP_PULSE_SOURCE, "T", pulse_source.period),
    EQP(COMP_ZENER, "", zener.vz), EQP(COMP_BATTERY, "", battery.nominal_voltage), EQP(COMP_BATTERY, "mah", battery.capacity_mah),
    EQP(COMP_BATTERY, "c", battery.c_rating),
    EQP(COMP_NPN_BJT, "bf", bjt.bf), EQP(COMP_NMOS, "vth", mosfet.vth), EQP(COMP_NMOS, "L", mosfet.l),
    EQP(COMP_OPAMP, "vmax", opamp.vmax), EQP(COMP_OPAMP, "gbw", opamp.gbw),
    EQP(COMP_TRANSFORMER, "", transformer.turns_ratio), EQP(COMP_TLINE, "", tline.length_mi),
    EQP(COMP_ANALOG_SWITCH, "ron", analog_switch.r_on), EQP(COMP_DELAY_LINE, "z0", delay_line.z0), EQP(COMP_DELAY_LINE, "delay", delay_line.delay),
    EQP(COMP_THERMISTOR, "", thermistor.r_25), EQP(COMP_THERMISTOR, "beta", thermistor.beta), EQP(COMP_NOT_GATE, "th", logic_gate.v_threshold),
    EQP(COMP_VCVS, "", controlled_source.gain), EQP(COMP_TOROID, "d", toroid.minor_in), EQP(COMP_CRYSTAL, "ls", crystal.ls),
    EQP(COMP_CRYSTAL, "cs", crystal.cs), EQP(COMP_ANTENNA_TX, "rs", antenna.r_series),
};

static double *eq_prop(Component *k, const char *name) {
    for (int i = 0; i < (int)(sizeof eq_props / sizeof *eq_props); i++)
        if (eq_props[i].type == k->type && !strcmp(eq_props[i].name, name)) return (double *)((char *)k + eq_props[i].at);
    return NULL;
}

static bool eq_worked_out(const Component *k, const char *name, double *value) {
    if (k->type == COMP_NMOS && !strcmp(name, "k")) *value = k->props.mosfet.kp * k->props.mosfet.w / k->props.mosfet.l;
    else if (k->type == COMP_TOROID && !strcmp(name, "C")) *value = toroid_capacitance(k);
    else if (k->type == COMP_TLINE && *name && strchr("RXC", *name) && !name[1]) {
        double r, l, c_end;
        tline_params(k, &r, &l, &c_end);
        *value = *name == 'R' ? r : *name == 'C' ? c_end : 2 * M_PI * 60 * l;
    } else return false;
    return true;
}

/* Parts are numbered as they are placed, from 1 in a circuit that is placed alone */
static int eq_part(const Circuit *c, const char *name) {
    int first = INT_MAX;
    for (int i = 0; i < c->num_components; i++) if (c->components[i]->id < first) first = c->components[i]->id;
    size_t letters = strcspn(name, "0123456789");
    int want = atoi(name + letters) + first - 1;
    for (int i = 0; i < c->num_components; i++) {
        const Component *k = c->components[i];
        const char *label = k->label + (*k->label == '~');
        if (k->id == want) return letters == 1 && *name == 'X' ? i : letters && !strncmp(name, label, letters) && isdigit((unsigned char)label[letters]) ? i : -1;
    }
    return -1;
}

/* A probe by its name, without what a formula cannot have in a name: "50 OHM" is _50OHM */
static int eq_probe(const Circuit *c, const char *name) {
    for (int i = 0; i < c->num_probes; i++) {
        char bare[32] = "";
        int n = 0;
        for (const char *s = c->probes[i].label; *s && n < 30; s++) {
            if (!n && isdigit((unsigned char)*s)) bare[n++] = '_';
            if (isalnum((unsigned char)*s)) bare[n++] = *s;
        }
        bare[n] = 0;
        if (!strcmp(bare, name)) return i;
    }
    return -1;
}

/* ---- what was measured ---- */
static double eq_frequency(const double *v, const double *at, int n, double *start, double *stop) {
    double low = v[0], high = v[0], first = 0, last = 0;
    int ups = 0;
    for (int i = 1; i < n; i++) { low = fmin(low, v[i]); high = fmax(high, v[i]); }
    double mid = (low + high) / 2;
    for (int i = 1; i < n; i++) {
        if (v[i - 1] >= mid || v[i] < mid) continue;
        last = at[i - 1] + (at[i] - at[i - 1]) * (mid - v[i - 1]) / (v[i] - v[i - 1]);
        if (!ups++) first = last;
    }
    if (start) { *start = first; *stop = last; }
    return ups > 1 ? (ups - 1) / (last - first) : 0;
}

static bool eq_stat(const double *v, const double *at, int n, const char *what, double *out) {
    double low = v[0], high = v[0], sum = 0, square = 0, span = at[n - 1] - at[0];
    for (int i = 1; i < n; i++) {
        double h = at[i] - at[i - 1];
        low = fmin(low, v[i]); high = fmax(high, v[i]);
        sum += v[i] * h; square += v[i] * v[i] * h;
    }
    if (!strcmp(what, "avg")) *out = sum / span;
    else if (!strcmp(what, "rms")) *out = sqrt(square / span);
    else if (!strcmp(what, "max")) *out = high;
    else if (!strcmp(what, "min")) *out = low;
    else if (!strcmp(what, "pp")) *out = high - low;
    else if (!strcmp(what, "f")) *out = eq_frequency(v, at, n, NULL, NULL);
    else if (!strcmp(what, "done")) {      /* how long until the last hundredth of the way */
        int i = n - 1;
        while (i > 0 && fabs(v[i] - v[n - 1]) <= 0.01 * fabs(v[0] - v[n - 1])) i--;
        *out = at[i] - at[0];
    } else if (!strcmp(what, "h3")) {      /* the third harmonic beside the first, in dB */
        double start, stop, f = eq_frequency(v, at, n, &start, &stop), size[2];
        for (int k = 0; k < 2; k++) {
            double c = 0, s = 0, w = 2 * M_PI * f * (k ? 3 : 1);
            for (int i = 1; i < n; i++) {
                if (at[i] <= start || at[i] > stop) continue;
                double h = at[i] - at[i - 1];
                c += v[i] * cos(w * at[i]) * h; s += v[i] * sin(w * at[i]) * h;
            }
            size[k] = hypot(c, s);
        }
        *out = 20 * log10(size[1] / size[0]);
    } else return false;
    return true;
}

/* A name in a formula. Before the run it only notes what the run has to record. */
static bool eq_find(void *context, const char *name, double *value) {
    EqBench *b = context;
    if (!strcmp(name, "tdiv")) { *value = circuit_template_scope_time_div(b->t); return true; }
    EqTrace want = { .part = -1 };
    if (!strncmp(name, "was.", 4)) { want.was = true; name += 4; }
    char word[3][32] = { "", "", "" };
    if (sscanf(name, "%31[^.].%31[^.].%31s", word[0], word[1], word[2]) < 1) return false;
    const char *stat;
    int probe = eq_probe(b->c, word[0]), part = probe < 0 ? eq_part(b->c, word[0]) : -1;
    if (probe >= 0) {
        want.plus = b->c->probes[probe].node_id;
        stat = word[1];
        want.minus = -1;
    } else {
        if (part < 0) return false;
        Component *k = b->c->components[part];
        if (!word[2][0]) {
            const double *p = eq_prop(k, word[1]);
            if (p) *value = *p;
            return p || eq_worked_out(k, word[1], value);
        }
        stat = word[2];
        const char *pins = "abcdefgh", *pin = strchr(pins, word[1][0]);
        if (word[1][1]) return false;
        if (pin && pin - pins < k->num_terminals) { want.plus = k->node_ids[pin - pins]; want.minus = -1; }
        else if (word[1][0] == 'v') { want.plus = k->node_ids[0]; want.minus = k->node_ids[1]; }
        else if (word[1][0] == 'i' || word[1][0] == 'p') { want.part = part; want.plus = want.minus = word[1][0] == 'p' ? -1 : -2; }
        else return false;
    }
    int i = 0;
    b->asked++;
    while (i < b->traces && (b->trace[i].was != want.was || b->trace[i].part != want.part || b->trace[i].plus != want.plus || b->trace[i].minus != want.minus)) i++;
    if (!b->ran) {
        if (i == b->traces) {
            if (i == EQ_TRACES) return false;
            b->trace[b->traces++] = want;
        }
        *value = 1;
        return true;
    }
    return i < b->traces && b->n[want.was] > 2 && eq_stat(b->wave[i], b->at[want.was], b->n[want.was], stat, value);
}

/* "R9=10k;SW7=1": what the reader is told to change. TEMP is the slider, V1.sweep=0 stops a sweep. */
static bool eq_change(Circuit *c, const char *set) {
    while (set && *set) {
        char name[32] = "", text[32] = "", field[16] = "", err[80];
        double v;
        if (sscanf(set, "%31[^=]=%31[^;]", name, text) != 2 || !formula_constant(text, NULL, NULL, &v, err, sizeof err)) return false;
        char *dot = strchr(name, '.');
        if (dot) { *dot = 0; snprintf(field, sizeof field, "%s", dot + 1); }
        if (!strcmp(name, "TEMP")) g_environment.temperature = v;
        else {
            int i = eq_part(c, name);
            if (i < 0) return false;
            Component *k = c->components[i];
            double *p = eq_prop(k, field);
            if (p) *p = v;
            else if (k->type == COMP_SPST_SWITCH) k->props.switch_spst.closed = v != 0;
            else if (k->type == COMP_AC_VOLTAGE && !strcmp(field, "sweep")) k->props.ac_voltage.amplitude_sweep.enabled = k->props.ac_voltage.frequency_sweep.enabled = false;
            else return false;
        }
        set = strchr(set, ';');
        if (set) set++;
    }
    return true;
}

static void eq_record(EqBench *b, Circuit *c, bool was, double now) {
    if (b->n[was] == b->room[was]) {
        int room = b->room[was] = b->room[was] ? 2 * b->room[was] : 4096;
        b->at[was] = realloc(b->at[was], room * sizeof(double));
        for (int i = 0; i < b->traces; i++) if (b->trace[i].was == was) b->wave[i] = realloc(b->wave[i], room * sizeof(double));
    }
    int n = b->n[was]++;
    b->at[was][n] = now;
    for (int i = 0; i < b->traces; i++) {
        const EqTrace *q = &b->trace[i];
        if (q->was != was) continue;
        double v = 0;
        if (q->part < 0) v = node_v(c, q->plus) - (q->minus >= 0 ? node_v(c, q->minus) : 0);
        else {
            const Component *k = c->components[q->part];
            if (q->plus == -2) v = k->terminal_current[0];
            else for (int j = 0; j < k->num_terminals; j++) v += k->terminal_current[j] * node_v(c, k->node_ids[j]);
        }
        b->wave[i][n] = v;
    }
}

static bool eq_simulate(EqBench *b, const char *set, bool was) {
    double ambient = g_environment.temperature;
    Circuit *c = circuit_create();
    circuit_place_template(c, b->t, 0, 0);
    bool ok = eq_change(c, set);
    if (!ok) snprintf(b->err, sizeof b->err, "cannot set %s", set);
    circuit_build_node_map(c);
    Simulation *sim = simulation_create(c);
    ok = ok && simulation_dc_analysis(sim);
    simulation_set_time_step(sim, b->sheet->dt);
    simulation_start(sim);
    bool currents = false;
    for (int i = 0; i < b->traces; i++) if (b->trace[i].part >= 0) currents = true;
    while (ok && sim->time < b->sheet->run) {
        if (!simulation_step(sim)) { ok = false; break; }
        if (sim->time < b->sheet->from) continue;
        if (currents) simulation_compute_terminal_currents(sim);
        eq_record(b, c, was, sim->time);
    }
    if (!ok && !b->err[0]) snprintf(b->err, sizeof b->err, "the run failed: %s", simulation_get_error(sim));
    simulation_free(sim);
    circuit_free(c);
    g_environment.temperature = ambient;
    return ok;
}

/* ---- the text ---- */
static void eq_plain(const char *s, char *out, int size) {
    static const char *const name[][2] = {
        {"text", ""}, {"mathrm", ""}, {"rm", ""}, {"operatorname", ""}, {"frac", ""}, {"left", ""}, {"right", ""}, {"times", "x"}, {"pm", "+-"}, {"mp", "-+"},
        {"approx", "~"}, {"Omega", "ohm"}, {"mu", "u"}, {"degree", "deg"},
    };
    int n = 0, depth = 0;
    bool plain[32] = {0}, text = false;         /* braces that only hold words are left out */
    #define EQ_PUT(str) for (const char *q_ = (str); *q_ && n < size - 1; q_++) if (*q_ != ' ' || (n && out[n - 1] != ' ')) out[n++] = *q_
    for (; *s; s++) {
        if (*s == '$') continue;
        if (*s == '\\') {
            char cmd[24] = "";
            int k = 0;
            while (isalpha((unsigned char)s[1]) && k < 23) cmd[k++] = *++s;
            if (!k && !s[1]) break;
            if (!k) { s++; EQ_PUT(strchr(",:; ", *s) ? " " : *s == '%' ? "%" : ""); continue; }
            const char *as = cmd;
            for (int i = 0; i < (int)(sizeof name / sizeof *name); i++) if (!strcmp(cmd, name[i][0])) { as = name[i][1]; text = i < 4; }
            EQ_PUT(as);
        } else if (*s == '{') {
            if (depth < 31) plain[++depth] = text;
            EQ_PUT(text ? "" : "(");
            text = false;
        } else if (*s == '}') {
            EQ_PUT(plain[depth] ? "" : s[1] == '{' ? ")/" : ")");
            if (depth) depth--;
        } else { char one[2] = { *s, 0 }; EQ_PUT(one); }
    }
    #undef EQ_PUT
    out[n] = 0;
}

/* Everything a reader is shown about the circuit, in one line */
static void eq_words(Circuit *c, CircuitTemplateType t, char *out) {
    const CircuitTemplateInfo *ti = circuit_template_get_info(t);
    char raw[EQ_TEXT];
    int n = snprintf(raw, sizeof raw, "@ %s @ %s @", ti->name, ti->description);
    for (int i = 0; i < c->num_components; i++)
        if (c->components[i]->type == COMP_TEXT && n < EQ_TEXT) n += snprintf(raw + n, EQ_TEXT - n, " %s", c->components[i]->props.text.text);
    eq_plain(raw, out, EQ_TEXT);
}

typedef struct { int at, end; double value, unit, last; bool checked; } EqNumber;   /* last: what one more in the last digit is worth */

static bool eq_in_word(char c) { return isalnum((unsigned char)c) || c == '_'; }

static int eq_numbers(const char *s, EqNumber *list, int most) {
    static const struct { const char *name; double scale; } unit[] = {
        {"kohm", 1e3}, {"Mohm", 1e6}, {"mohm", 1e-3}, {"ohm", 1}, {"MVA", 1e6}, {"kHz", 1e3}, {"MHz", 1e6}, {"Hz", 1}, {"miles", 1}, {"mile", 1}, {"mi", 1}, {"degC", 1},
        {"kV", 1e3}, {"mV", 1e-3}, {"uV", 1e-6}, {"V", 1}, {"kA", 1e3}, {"mA", 1e-3}, {"uA", 1e-6}, {"A", 1}, {"MW", 1e6}, {"kW", 1e3}, {"mW", 1e-3}, {"W", 1}, {"mJ", 1e-3},
        {"pF", 1e-12}, {"nF", 1e-9}, {"uF", 1e-6}, {"nH", 1e-9}, {"mH", 1e-3}, {"ms", 1e-3}, {"us", 1e-6}, {"ns", 1e-9}, {"s", 1}, {"um", 1e-6}, {"k", 1e3}, {"C", 1},
        {"dB", 1}, {"LSB", 1}, {"hp", 1}, {"pu", 1}, {"pf", 1}, {"ft", 1}, {"%", 0.01},
    };
    int n = 0;
    for (int i = 0; s[i]; i++) {
        if (!isdigit((unsigned char)s[i])) continue;
        bool own = !i || (!eq_in_word(s[i - 1]) && s[i - 1] != '.');
        char *end;
        EqNumber q = { .at = i, .last = 1 };
        int stop = i;
        while (isdigit((unsigned char)s[stop]) || (s[stop] == '.' && isdigit((unsigned char)s[stop + 1]))) stop++;
        char digits[32];
        snprintf(digits, sizeof digits, "%.*s", stop - i, s + i);
        q.value = strtod(digits, &end);
        const char *point = strchr(digits, '.');
        if (point) q.last = pow(10, -(double)strlen(point + 1));
        if (i && s[i - 1] == '-' && (i < 2 || strchr(" (=@", s[i - 2]))) { q.value = -q.value; q.at--; }
        q.end = stop;
        const char *u = s + stop + (s[stop] == ' ');
        for (int k = 0; own && k < (int)(sizeof unit / sizeof *unit); k++) {
            size_t len = strlen(unit[k].name);
            if (strncmp(u, unit[k].name, len) || (*unit[k].name != '%' && eq_in_word(u[len]))) continue;
            q.unit = unit[k].scale;
            break;
        }
        if (own && n < most) list[n++] = q;
        i = stop - 1;
    }
    return n;
}

/* Whether the words of a row stand around the number */
static bool eq_matches(const char *s, const EqNumber *q, const char *words, int len) {
    const char *hash = memchr(words, '#', len);
    if (!hash) return false;
    int i = q->at - 1, k = (int)(hash - words) - 1;
    while (k >= 0) {
        if (words[k] == ' ') { k--; continue; }
        while (i >= 0 && s[i] == ' ') i--;
        if (i < 0 || s[i--] != words[k--]) return false;
    }
    if (hash > words && isalpha((unsigned char)words[0]) && i >= 0 && isalpha((unsigned char)s[i])) return false;
    i = q->end;
    for (k = (int)(hash - words) + 1; k < len; k++) {
        if (words[k] == ' ') continue;
        while (s[i] == ' ') i++;
        if (s[i++] != words[k]) return false;
    }
    return !(eq_in_word(words[len - 1]) && eq_in_word(s[i]));
}

static int eq_fail(CircuitTemplateType t, const char *format, ...) {
    va_list args;
    va_start(args, format);
    printf("FAIL equation #%d %s: ", t, circuit_template_get_info(t)->name);
    vprintf(format, args);
    printf("\n");
    va_end(args);
    return 1;
}

static bool eq_formula(EqBench *b, const EqRow *r, double *value) {
    char err[120] = "";
    b->err[0] = 0;
    if (formula_constant(r->is, eq_find, b, value, err, sizeof err) && isfinite(*value)) return true;
    snprintf(b->err, sizeof b->err, "%s", err[0] ? err : "no finite value");
    return false;
}

static void eq_reset(EqBench *b) {
    for (int i = 0; i < EQ_TRACES; i++) { free(b->wave[i]); b->wave[i] = NULL; }
    for (int i = 0; i < 2; i++) { free(b->at[i]); b->at[i] = NULL; b->n[i] = b->room[i] = 0; }
    b->traces = 0; b->ran = false; b->err[0] = 0;
}

/* Rows with the same change share one run */
static bool eq_together(const EqRow *a, const EqRow *b) {
    return a->is && b->is && !strcmp(a->set ? a->set : "", b->set ? b->set : "");
}

static int eq_work_out(EqBench *b, int first, int rows, double *value, bool *have) {
    const EqRow *row = b->sheet->row;
    double ambient = g_environment.temperature;
    eq_reset(b);
    b->c = circuit_create();
    circuit_place_template(b->c, b->t, 0, 0);
    int fails = eq_change(b->c, row[first].set) ? 0 : eq_fail(b->t, "cannot set %s", row[first].set);
    g_environment.temperature = ambient;
    for (int pass = 0; pass < 2 && !fails; pass++) {        /* first what there is to record, then what came out */
        for (int i = first; i < rows; i++) {
            if (!eq_together(&row[first], &row[i])) continue;
            int asked = b->asked;
            have[i] = eq_formula(b, &row[i], &value[i]);
            if (!have[i] && (pass || strcmp(b->err, "no finite value"))) fails += eq_fail(b->t, "%s: %s", row[i].is, b->err);
            if (pass && b->asked > asked) b->measured++;
        }
        if (pass || fails) break;
        bool now = false, was = false;
        for (int k = 0; k < b->traces; k++) if (b->trace[k].was) was = true; else now = true;
        b->err[0] = 0;
        if (b->traces && !(b->sheet->run > 0)) fails += eq_fail(b->t, "its rows need a run, and the sheet gives no time for one");
        else if ((now && !eq_simulate(b, row[first].set, false)) || (was && !eq_simulate(b, NULL, true))) fails += eq_fail(b->t, "%s", b->err);
        b->ran = true;
    }
    if (fails) for (int i = first; i < rows; i++) if (eq_together(&row[first], &row[i])) have[i] = false;
    circuit_free(b->c);
    return fails;
}

static int equation_test(const char *only) {
    static char text[EQ_TEXT];
    static EqNumber number[256];
    int fails = 0, circuits = 0, silent = 0, checked = 0, measured = 0, given = 0;
    for (int t = CIRCUIT_NONE + 1; t < CIRCUIT_TYPE_COUNT; t++) {
        EqBench b = { .t = (CircuitTemplateType)t, .sheet = &eq_sheets[t] };
        const EqRow *row = b.sheet->row;
        if (shard_skip(t) || (only && strcmp(circuit_template_get_info(b.t)->name, only))) continue;
        circuits++;
        Circuit *c = circuit_create();
        circuit_place_template(c, b.t, 0, 0);
        eq_words(c, b.t, text);
        circuit_free(c);
        if (only) printf("%s\n", text);

        int numbers = eq_numbers(text, number, 256), rows = 0;
        double value[EQ_ROWS] = {0};
        bool have[EQ_ROWS] = {0};
        while (rows < EQ_ROWS && row[rows].says) rows++;
        if (!rows && b.sheet->none) silent++;
        else if (!rows) fails += eq_fail(b.t, "not in tools/equation_table.h, neither with a number nor with the reason why it has none");
        for (int i = 0; i < rows; i++) {
            if (!row[i].is) continue;
            int first = 0;
            while (!eq_together(&row[first], &row[i])) first++;
            if (first == i) fails += eq_work_out(&b, i, rows, value, have);
        }
        eq_reset(&b);
        measured += b.measured;

        for (int i = 0; i < rows; i++) {
            const EqRow *r = &row[i];
            const char *with = r->set ? " with " : "", *set = r->set ? r->set : "";
            if ((!r->is || r->tol > 0) && !r->why) fails += eq_fail(b.t, "\"%s\" needs its reason", r->says);
            for (const char *w = r->says; w; ) {
                const char *bar = strchr(w, '|');
                int len = bar ? (int)(bar - w) : (int)strlen(w), places = 0;
                for (int k = 0; k < numbers; k++) {
                    EqNumber *q = &number[k];
                    if (!eq_matches(text, q, w, len)) continue;
                    places++;
                    q->checked = true;
                    if (!r->is) given++;
                    if (!have[i]) continue;
                    checked++;
                    double scale = q->unit > 0 ? q->unit : 1, said = q->value * scale;
                    bool right = fabs(said - value[i]) <= 0.5000001 * q->last * scale + r->tol * fabs(value[i]);
                    if (only) printf("  %-5s %.*s: %g, and %s%s%s = %.5g\n", right ? "ok" : "wrong", len, w, said, r->is, with, set, value[i]);
                    if (!right) fails += eq_fail(b.t, "it says %.*s and %s%s%s is %.4g", q->end - q->at + 12, text + q->at, r->is, with, set, value[i] / scale);
                }
                if (!places) fails += eq_fail(b.t, "no number stands in the words \"%.*s\" any more", len, w);
                w = bar ? bar + 1 : NULL;
            }
        }
        for (int k = 0; k < numbers; k++) {
            if (number[k].checked) continue;
            int from = number[k].at > 15 ? number[k].at - 15 : 0, len = number[k].end - from + 20;
            if (number[k].unit > 0) fails += eq_fail(b.t, "nothing checks \"%.*s\"", len, text + from);
            else if (only) printf("  no unit, not in the table: \"%.*s\"\n", len, text + from);
        }
    }
    if (none_matched(circuits, only)) return 1;
    printf("equation-test: %d circuits, %d numbers checked against their parts (%d formulas from a run), %d given with a reason, %d circuits without a number, %d wrong\n",
           circuits, checked, measured, given, silent, fails);
    return fails ? 1 : 0;
}
