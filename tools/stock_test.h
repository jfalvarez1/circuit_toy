/* ---------------------------------------------------------------------------------------
 * --stock-test: the plain parts as they come out of the palette, each against its equation.
 *
 * Every pin gets a source behind a resistance, and one voltage or one reading is compared with
 * a number worked out on paper. A part with a data sheet is in --part-test. What neither holds
 * is listed in tools/part_proof.txt.
 * ------------------------------------------------------------------------------------- */
#define OPEN 1e9            /* ohms on a pin that is left alone */

typedef struct {
    ComponentType type;
    double volt[4], ohm[4];                 /* the source on each pin, and what it is behind. 0 ohm is the source itself */
    int pin;                                /* whose voltage is read, when there is no reading */
    double want, within;
    const char *why;
    double at;                              /* seconds from the start, 0 for the circuit at rest */
    double celsius;                         /* 0 for 25 */
    void (*set)(Component *);
    double (*reading)(const Component *);
} StockCheck;

static void set_wiper(Component *c)     { c->props.potentiometer.wiper_pos = 0.25; }
static void set_ptc(Component *c)       { c->props.thermistor.type = 1; }
static void set_thrown(Component *c)    { c->props.switch_spdt.position = 1; }
static void set_pressed(Component *c)   { c->props.push_button.pressed = true; }
static void set_high(Component *c)      { c->props.logic_input.state = true; }
static void set_two_mm(Component *c)    { c->props.spark_gap.gap_mm = 2; }
static double read_meter(const Component *c) { return c->props.voltmeter.reading; }
static double read_lit(const Component *c)   { return c->props.logic_output.state; }
static void set_light_dark(Component *c)   { (void)c; g_environment.light_level = 0.0; }
static void set_light_mid(Component *c)    { (void)c; g_environment.light_level = 0.5; }
static void set_light_bright(Component *c) { (void)c; g_environment.light_level = 1.0; }

static const StockCheck stock_checks[] = {
    /* resistors */
    {COMP_LOAD_HP,       {200, 0}, {1000, 0},              0, 100,     0.01,  "high-power load: 1k of 2k across 200 V"},
    {COMP_LOAD_HP,       {20, 0},  {3000, 0},              0, 5,       0.001, "a quarter of 20 V"},
    {COMP_LOAD_HP,       {-8, 0},  {1000, 0},              0, -4,      0.001, "the other way round"},
    {COMP_POTENTIOMETER, {10, 0, 0}, {0, 0, OPEN},         2, 5,       0.001, "potentiometer: its wiper halfway along 10k"},
    {COMP_POTENTIOMETER, {10, 0, 0}, {0, 0, 10e3},         2, 4,       0.001, "5 V behind 2.5k into 10k"},
    {COMP_POTENTIOMETER, {10, 0, 0}, {0, 0, OPEN},         2, 7.5,     0.001, "a quarter of the way from pin 1", 0, 0, set_wiper},
    {COMP_THERMISTOR,    {10, 0},  {10e3, 0},              0, 5,       0.001, "thermistor: 10k at 25 C"},
    {COMP_THERMISTOR,    {10, 0},  {10e3, 0},              0, 0.9802,  0.001, "10k exp(3950 (1/358.15 - 1/298.15)) = 1087 ohm at 85 C", 0, 85},
    {COMP_THERMISTOR,    {10, 0},  {10e3, 0},              0, 9.7572,  0.001, "401.8k at -40 C", 0, -40},
    {COMP_THERMISTOR,    {10, 0},  {10e3, 0},              0, 9.0199,  0.001, "as a PTC, 92.0k at 85 C", 0, 85, set_ptc},
    /* photoresistor: R = R_dark * (R_light / R_dark)^(light^gamma), 1 MOhm dark, 100 Ohm bright, gamma 0.7 */
    {COMP_PHOTORESISTOR, {10, 0},  {10e3, 0},              0, 9.9010,  0.002, "photoresistor: 1 MOhm in darkness (light = 0)", 0, 0, set_light_dark},
    {COMP_PHOTORESISTOR, {10, 0},  {10e3, 0},              0, 2.5648,  0.002, "photoresistor: 3449.6 ohm at mid light (light = 0.5)", 0, 0, set_light_mid},
    {COMP_PHOTORESISTOR, {10, 0},  {10e3, 0},              0, 0.0990,  0.001, "photoresistor: 100 ohm in bright light (light = 1)", 0, 0, set_light_bright},
    /* waves, 5 V at 1 kHz */
    {COMP_SAWTOOTH_WAVE, {0, 0},   {OPEN, 0},              0, -4,      0.02,  "sawtooth: up from -5 V to 5 V in a period", 0.1e-3},
    {COMP_SAWTOOTH_WAVE, {0, 0},   {OPEN, 0},              0, -1,      0.02,  "0.4 of the way", 0.4e-3},
    {COMP_SAWTOOTH_WAVE, {0, 0},   {OPEN, 0},              0, 4,       0.02,  "0.9 of the way in the second period", 1.9e-3},
    {COMP_SQUARE_WAVE,   {0, 0},   {OPEN, 0},              0, 5,       0.02,  "square wave: its first half", 0.4e-3},
    {COMP_SQUARE_WAVE,   {0, 0},   {OPEN, 0},              0, -5,      0.02,  "its second half", 0.6e-3},
    {COMP_SQUARE_WAVE,   {0, 0},   {OPEN, 0},              0, 5,       0.02,  "and round again", 1.1e-3},
    {COMP_PWM_SOURCE,    {0, 0},   {OPEN, 0},              0, 5,       0.02,  "PWM source: high for half of the period", 0.4e-3},
    {COMP_PWM_SOURCE,    {0, 0},   {OPEN, 0},              0, 0,       0.02,  "at 0 V for the rest", 0.6e-3},
    {COMP_PWM_SOURCE,    {0, 0},   {OPEN, 0},              0, 5,       0.02,  "and round again", 1.1e-3},
    /* controlled sources. A current source's current goes in at its + pin, as in a netlist */
    {COMP_VCCS,          {2, 0, 0, 0}, {0, 0, 1000, 0},    2, -2,      0.001, "VCCS: 1 mS at 2 V, 2 mA through 1k"},
    {COMP_VCCS,          {0, 3, 0, 0}, {0, 0, 1000, 0},    2, 3,       0.001, "the control the other way round"},
    {COMP_VCCS,          {2, 0, 0, 0}, {0, 0, 500, 0},     2, -1,      0.001, "the same 2 mA through 500 ohm"},
    {COMP_CCVS,          {2, 0, 0, 0}, {1000, 0, OPEN, 0}, 2, 2,       0.002, "CCVS: 2 mA by 1k"},
    {COMP_CCVS,          {2, 0, 0, 0}, {1000, 0, 10, 0},   2, 2,       0.002, "a source without resistance: still 2 V into 10 ohm"},
    {COMP_CCVS,          {2, 0, 0, 0}, {1000, 0, 1e-3, 0}, 2, 2,       1e-4,  "exact MNA branch: still 2 V into 1 mohm"},
    {COMP_CCVS,          {3, 1, 0, 1}, {1000, 0, 100, 0},  2, 3,       0.002, "CCVS with non-grounded I- and - pins"},
    {COMP_CCVS,          {-1, 0, 0, 0}, {1000, 0, 100, 0}, 2, -1,      0.002, "-1 mA"},
    {COMP_CCCS,          {2, 0, 0, 0}, {1000, 0, 1000, 0}, 2, -2,      0.002, "CCCS: 2 mA in, 2 mA out, through 1k"},
    {COMP_CCCS,          {2, 0, 0, 0}, {1000, 0, 500, 0},  2, -1,      0.002, "and through 500 ohm"},
    {COMP_CCCS,          {-1, 0, 0, 0}, {1000, 0, 1000, 0},2, 1,       0.002, "-1 mA"},
    /* switches, 10 V behind 100 ohm into 100 ohm */
    {COMP_SPDT_SWITCH,   {10, 0, 0}, {100, 100, 100},      1, 5,       0.001, "SPDT switch: C is on A"},
    {COMP_SPDT_SWITCH,   {10, 0, 0}, {100, 100, 100},      2, 0,       0.001, "and not on B"},
    {COMP_SPDT_SWITCH,   {10, 0, 0}, {100, 100, 100},      1, 0,       0.001, "thrown, C is off A", 0, 0, set_thrown},
    {COMP_SPDT_SWITCH,   {10, 0, 0}, {100, 100, 100},      2, 5,       0.001, "and on B", 0, 0, set_thrown},
    {COMP_DPDT_SWITCH,   {10, -6, 0, 0}, {100, 100, 100, 100}, 2, 5,   0.001, "DPDT switch: C1 is on A"},
    {COMP_DPDT_SWITCH,   {10, -6, 0, 0}, {100, 100, 100, 100}, 3, -3,  0.001, "and C2 on B"},
    {COMP_DPDT_SWITCH,   {10, -6, 0, 0}, {100, 100, 100, 100}, 2, -3,  0.001, "thrown, C2 is on A", 0, 0, set_thrown},
    {COMP_DPDT_SWITCH,   {10, -6, 0, 0}, {100, 100, 100, 100}, 3, 5,   0.001, "and C1 on B", 0, 0, set_thrown},
    {COMP_PUSH_BUTTON,   {10, 0},  {100, 100},             1, 0,       0.001, "push button: open at rest"},
    {COMP_PUSH_BUTTON,   {10, 0},  {100, 100},             1, 5,       0.001, "closed while it is pressed", 0, 0, set_pressed},
    {COMP_SPARK_GAP,     {4400, 0}, {100e3, 0},            0, 4400,    1,     "spark gap: 1 mm of air holds 4.4 kV", 1e-6},
    {COMP_SPARK_GAP,     {4700, 0}, {100e3, 0},            0, 0.047,   0.001, "and breaks down at 4.7 kV: 47 mA through 1 ohm", 1e-6},
    {COMP_SPARK_GAP,     {7700, 0}, {100e3, 0},            0, 7700,    1,     "2 mm holds 7.7 kV, less than twice as much", 1e-6, 0, set_two_mm},
    {COMP_SPARK_GAP,     {-8000, 0}, {100e3, 0},           0, -0.080,  0.001, "and not 8 kV, either way round", 1e-6, 0, set_two_mm},
    {COMP_BUS,           {10, 0},  {100, 100},             1, 5,       0.001, "bus: a wire"},
    {COMP_BUS_TAP,       {10, 0},  {100, 100},             1, 5,       0.001, "bus tap: a wire"},
    /* logic, 0 V and 5 V behind 100 ohm */
    {COMP_LOGIC_INPUT,   {0},      {100},                  0, 0,       0.001, "logic input: low"},
    {COMP_LOGIC_INPUT,   {0},      {OPEN},                 0, 5,       0.001, "high", 0, 0, set_high},
    {COMP_LOGIC_INPUT,   {0},      {100},                  0, 2.5,     0.001, "high, into its own 100 ohm", 0, 0, set_high},
    {COMP_LOGIC_OUTPUT,  {2.4},    {0},                    0, 0,       0,     "logic output: dark below 2.5 V", 0, 0, NULL, read_lit},
    {COMP_LOGIC_OUTPUT,  {2.6},    {0},                    0, 1,       0,     "lit above it", 0, 0, NULL, read_lit},
    {COMP_LOGIC_OUTPUT,  {-5},     {0},                    0, 0,       0,     "and dark at -5 V", 0, 0, NULL, read_lit},
    /* meters */
    {COMP_VOLTMETER,     {7, 2},   {0, 0},                 0, 5,       1e-6,  "voltmeter: 7 V less 2 V", 0, 0, NULL, read_meter},
    {COMP_VOLTMETER,     {1, 4},   {0, 0},                 0, -3,      1e-6,  "1 V less 4 V", 0, 0, NULL, read_meter},
    {COMP_VOLTMETER,     {5, 0},   {1e6, 0},               0, 5,       1e-4,  "no load for 1M", 0, 0, NULL, read_meter},
    {COMP_WATTMETER,     {10, 0, 5, 0}, {0, 0, 100, 0},    0, 0.5,     1e-4,  "wattmeter: 10 V by 50 mA", 0, 0, NULL, read_meter},
    {COMP_WATTMETER,     {0, 4, 5, 0},  {0, 0, 100, 0},    0, -0.2,    1e-4,  "-4 V by 50 mA", 0, 0, NULL, read_meter},
    {COMP_WATTMETER,     {10, 0, 0, 2}, {0, 0, 100, 0},    0, -0.2,    1e-4,  "10 V by -20 mA", 0, 0, NULL, read_meter},
};

/* A truth table: bit i of an output's row is what it says to the inputs i, whose lowest bit is the first input */
typedef struct { ComponentType type; int inputs, outputs; unsigned row[3]; const char *why; } GateCheck;
static const GateCheck gate_checks[] = {
    {COMP_NOT_GATE,    1, 1, {1},      "inverter: not A"},
    {COMP_BUFFER,      1, 1, {2},      "buffer: A"},
    {COMP_SCHMITT_INV, 1, 1, {1},      "Schmitt inverter: not A"},
    {COMP_SCHMITT_BUF, 1, 1, {2},      "Schmitt buffer: A"},
    {COMP_AND_GATE,    2, 1, {8},      "AND gate: both"},
    {COMP_NAND_GATE,   2, 1, {7},      "NAND gate: not both"},
    {COMP_OR_GATE,     2, 1, {14},     "OR gate: either"},
    {COMP_NOR_GATE,    2, 1, {1},      "NOR gate: neither"},
    {COMP_XOR_GATE,    2, 1, {6},      "XOR gate: one of them"},
    {COMP_XNOR_GATE,   2, 1, {9},      "XNOR gate: both or neither"},
    {COMP_DECODER,     1, 3, {1, 2, 0},"decoder: the output its input names"},
};

/* The part on its pins' sources. Nodes are made for the pins only, so nothing else can join them */
static Component *stock_bench(Circuit *c, ComponentType type, const double *volt, const double *ohm, int *nodes) {
    Component *part = pt_add(c, type, 1000, 1000, 0), *ground = pt_add(c, COMP_GROUND, 0, 0, 0);
    if (!part || !ground) return NULL;
    int zero = ground->node_ids[0] = pt_node(c, 0, -20);
    for (int k = 0; k < part->num_terminals; k++) {
        int pin = part->node_ids[k] = nodes[k] = pt_node(c, 2000 + 100.0f * k, 0), top = pin;
        if (ohm[k] > 0) {
            Component *r = pt_add(c, COMP_RESISTOR, 2000 + 100.0f * k, 300, 0);
            if (!r) return NULL;
            r->props.resistor.resistance = ohm[k];
            r->node_ids[0] = top = pt_node(c, 2000 + 100.0f * k, 600);
            r->node_ids[1] = pin;
        }
        Component *v = pt_add(c, COMP_DC_VOLTAGE, 2000 + 100.0f * k, 900, 0);
        if (!v) return NULL;
        v->props.dc_voltage.voltage = volt[k];
        v->node_ids[0] = top;
        v->node_ids[1] = zero;
    }
    return part;
}

/* Where a slow triangle from 0 V to 5 V and back flips a gate: rising and falling */
static bool schmitt_flips(ComponentType type, double dt, double *up, double *down) {
    static const double volt[2] = {0, 0}, ohm[2] = {0, OPEN};
    int nodes[4];
    Circuit *c = circuit_create();
    Component *gate = c ? stock_bench(c, type, volt, ohm, nodes) : NULL, *wave = NULL;
    for (int i = 0; gate && i < c->num_components; i++)
        if (c->components[i]->type == COMP_DC_VOLTAGE && c->components[i]->node_ids[0] == nodes[0]) {
            int zero = c->components[i]->node_ids[1];
            circuit_remove_component(c, c->components[i]->id);
            if (!(wave = pt_add(c, COMP_TRIANGLE_WAVE, 3000, 900, 0))) break;
            wave->props.triangle_wave.amplitude = wave->props.triangle_wave.offset = 2.5;
            wave->props.triangle_wave.frequency = 100;
            wave->node_ids[0] = nodes[0];
            wave->node_ids[1] = zero;
            break;
        }
    Simulation *sim = wave ? simulation_create(c) : NULL;
    bool ok = sim && simulation_dc_analysis(sim);
    if (ok) {
        simulation_set_time_step(sim, dt);
        simulation_start(sim);
    }
    *up = *down = NAN;
    double in_was = 0;
    int out_was = -1;
    while (ok && sim->time < 25e-3) {
        ok = simulation_step(sim);
        double in = circuit_get_node(c, nodes[0])->voltage;
        int out = circuit_get_node(c, nodes[1])->voltage > 2.5;
        if (out_was >= 0 && out != out_was) *(in > in_was ? up : down) = 0.5 * (in_was + in);
        in_was = in;
        out_was = out;
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok;
}

/* The outputs of a two-stage register a moment after each of four clock edges, as bits */
static unsigned shift_run(double dt) {
    static const char deck[] = "Vd d 0 PULSE(0 5 1m 1u 1u 1m 100m)\n"      /* high from 1 ms to 2 ms */
                               "Vc c 0 PULSE(0 5 0.5m 1u 1u 0.4m 1m)\n"    /* up at 0.5, 1.5, 2.5 and 3.5 ms */
                               "X1 d c q0 q1 SHIFT2 5\nR0 q0 0 10k\nR1 q1 0 10k\n";
    char why[160];
    unsigned seen = 0;
    Circuit *c = circuit_create();
    Simulation *sim = c && netlist_build(c, deck, why, sizeof why) > 0 ? simulation_create(c) : NULL;
    bool ok = sim && simulation_dc_analysis(sim);
    if (ok) {
        simulation_set_time_step(sim, dt);
        simulation_start(sim);
    }
    for (int edge = 0; ok && edge < 4; edge++) {
        while (ok && sim->time < (edge + 0.7) * 1e-3) ok = simulation_step(sim);
        for (int i = 0; i < c->num_nodes; i++)
            for (int q = 0; q < 2; q++)
                if (!_stricmp(c->nodes[i].name, q ? "q1" : "q0") && c->nodes[i].voltage > 2.5) seen |= 1u << (2 * edge + q);
    }
    if (sim) simulation_free(sim);
    circuit_free(c);
    return ok ? seen : ~0u;
}

static int stock_test(void) {
    int fails = 0, total = 0;
    printf("stock-test: the plain parts as placed, each against its equation\n\n");
    const EnvironmentState was = g_environment;
    for (size_t i = 0; i < sizeof stock_checks / sizeof *stock_checks; i++) {
        const StockCheck *s = &stock_checks[i];
        int nodes[4];
        Circuit *c = circuit_create();
        Component *part = c ? stock_bench(c, s->type, s->volt, s->ohm, nodes) : NULL;
        if (part && s->set) s->set(part);
        g_environment.temperature = s->celsius ? s->celsius : 25;
        Simulation *sim = part ? simulation_create(c) : NULL;
        bool ok = sim && simulation_dc_analysis(sim);
        if (ok && s->at > 0) {
            simulation_set_time_step(sim, s->at / 200);
            simulation_start(sim);
            for (int k = 0; ok && k < 200; k++) ok = simulation_step(sim);
        }
        if (ok) circuit_update_meter_readings(c);
        double got = !ok ? NAN : s->reading ? s->reading(part) : circuit_get_node(c, nodes[s->pin])->voltage;
        bool good = fabs(got - s->want) <= s->within;
        total++;
        fails += !good;
        printf("%s stock %-16s %11.6g  for %-9.6g %s\n", good ? " OK " : "FAIL", component_get_info(s->type)->name, got, s->want, s->why);
        g_environment = was;
        if (sim) simulation_free(sim);
        circuit_free(c);
    }
    g_environment = was;
    for (size_t i = 0; i < sizeof gate_checks / sizeof *gate_checks; i++) {
        const GateCheck *g = &gate_checks[i];
        unsigned row[3] = {0};
        bool ok = true;
        for (unsigned in = 0; in < 1u << g->inputs; in++) {
            double volt[4] = {0}, ohm[4] = {OPEN, OPEN, OPEN, OPEN};
            int nodes[4];
            for (int k = 0; k < g->inputs; k++) volt[k] = in >> k & 1 ? 5 : 0, ohm[k] = 0;
            Circuit *c = circuit_create();
            Component *part = c ? stock_bench(c, g->type, volt, ohm, nodes) : NULL;
            Simulation *sim = part ? simulation_create(c) : NULL;
            ok = ok && sim && simulation_dc_analysis(sim);
            for (int k = 0; ok && k < g->outputs; k++) {
                double v = circuit_get_node(c, nodes[g->inputs + k])->voltage;
                if (fabs(v - 5) < 0.01) row[k] |= 1u << in;
                else if (fabs(v) > 0.01) ok = false;                /* neither high nor low */
            }
            if (sim) simulation_free(sim);
            circuit_free(c);
        }
        bool good = ok && !memcmp(row, g->row, sizeof row);
        total++;
        fails += !good;
        printf("%s stock %-16s rows %x %x %x  %s\n", good ? " OK " : "FAIL", component_get_info(g->type)->name, row[0], row[1], row[2], g->why);
    }
    static const double schmitt_dts[3] = {1.25e-6, 5e-6, 20e-6};
    for (int k = 0; k < 2; k++) {
        double up = NAN, down = NAN;
        bool good = true;
        for (int s = 0; s < 3; s++) {
            double u, d;
            double tol = 0.5 * schmitt_dts[s] * 1000.0 + 0.005;
            if (!schmitt_flips(k ? COMP_SCHMITT_BUF : COMP_SCHMITT_INV, schmitt_dts[s], &u, &d) ||
                fabs(u - 2.75) >= tol || fabs(d - 1.75) >= tol) good = false;
            if (s == 1) { up = u; down = d; }
        }
        total++;
        fails += !good;
        printf("%s stock %-16s flips at %.3f V going up and %.3f V going down, for 2.75 and 1.75 (3 step sizes)\n",
               good ? " OK " : "FAIL", component_get_info(k ? COMP_SCHMITT_BUF : COMP_SCHMITT_INV)->name, up, down);
    }
    static const double shift_dts[3] = {2.5e-6, 10e-6, 40e-6};
    unsigned seen = 0;
    bool shift_ok = true;
    for (int s = 0; s < 3; s++) {
        unsigned r = shift_run(shift_dts[s]);
        if (s == 1) seen = r;
        if (r != 0x24) shift_ok = false;
    }
    total++;
    fails += !shift_ok;
    printf("%s stock shift register   one pulse moves along a stage at each edge across 3 step sizes: %02x for 24\n",
           shift_ok ? " OK " : "FAIL", seen);
    /* Freshly placed COMP_ZENER honors Iz_test = 5 mA, Rz = 5 ohm, 0 V off leakage, and the Vz/10 cap. */
    for (int mode = 0; mode < 2; mode++) {
        double rz = mode ? 500.0 : 5.0;
        double v_at[2] = {NAN, NAN}, i_at[2] = {NAN, NAN}, i_zero = NAN;
        double vsup[2] = {10.05, 10.15};        /* 4.95 mA and 5.05 mA through 1k at Vz = 5.1 V */
        for (int s = 0; s < 3; s++) {
            double volt[2] = {0, s < 2 ? vsup[s] : 0.0};
            double ohm[2]  = {0, s < 2 ? 1000.0 : 1e6};
            int nodes[4];
            Circuit *c = circuit_create();
            Component *z = c ? stock_bench(c, COMP_ZENER, volt, ohm, nodes) : NULL;
            if (z) z->props.zener.rz = rz;
            Simulation *sim = z ? simulation_create(c) : NULL;
            if (sim && simulation_dc_analysis(sim)) {
                double vk = circuit_get_node(c, nodes[1])->voltage;
                if (s < 2) { v_at[s] = vk; i_at[s] = (vsup[s] - vk) / 1000.0; }
                else i_zero = fabs(vk) / 1e6;
            }
            if (sim) simulation_free(sim);
            circuit_free(c);
        }
        double v5 = 0.5 * (v_at[0] + v_at[1]);
        double zz = (v_at[1] - v_at[0]) / (i_at[1] - i_at[0]);
        double want_zz = mode ? 102.0 : 5.0;
        bool good = fabs(v5 - 5.1) < 0.005 && fabs(zz - want_zz) < 0.05 * want_zz && i_zero < 1e-12;
        total++;
        fails += !good;
        printf("%s stock %-16s V(5mA)=%.4f V, Zz=%.2f ohm (want %.0f), I(0V)=%.2e A  rz=%.0f\n",
               good ? " OK " : "FAIL", "Zener Diode", v5, zz, want_zz, i_zero, rz);
    }
    /* COMP_ANTENNA_RX works identically when placed before COMP_ANTENNA_TX, isolates channels, and averages all TX. */
    {
        Circuit *c = circuit_create();
        Component *gnd = c ? pt_add(c, COMP_GROUND, 0, 0, 0) : NULL;
        int zero = gnd ? (gnd->node_ids[0] = pt_node(c, 0, -20)) : -1;
        /* Place all three RX antennas BEFORE TX */
        Component *rx0 = gnd ? pt_add(c, COMP_ANTENNA_RX, 200, 0, 0) : NULL;
        Component *rx1 = gnd ? pt_add(c, COMP_ANTENNA_RX, 200, 200, 0) : NULL;
        Component *rx2 = gnd ? pt_add(c, COMP_ANTENNA_RX, 200, 400, 0) : NULL;
        Component *tx  = gnd ? pt_add(c, COMP_ANTENNA_TX, 500, 0, 0) : NULL;
        Component *src = gnd ? pt_add(c, COMP_DC_VOLTAGE, 700, 0, 0) : NULL;
        Component *r0  = gnd ? pt_add(c, COMP_RESISTOR, 350, 0, 0) : NULL;
        Component *r1  = gnd ? pt_add(c, COMP_RESISTOR, 350, 200, 0) : NULL;
        Component *r2  = gnd ? pt_add(c, COMP_RESISTOR, 350, 400, 0) : NULL;
        int n0 = -1, n1 = -1, n2 = -1, ntx = -1;
        bool ok = rx0 && rx1 && rx2 && tx && src && r0 && r1 && r2;
        if (ok) {
            rx0->props.antenna.channel = 0; rx0->props.antenna.gain = 1.0; rx0->props.antenna.r_series = 50.0;
            rx1->props.antenna.channel = 1; rx1->props.antenna.gain = 1.0; rx1->props.antenna.r_series = 50.0;
            rx2->props.antenna.channel = 0; rx2->props.antenna.gain = 2.0; rx2->props.antenna.r_series = 50.0;
            tx->props.antenna.channel  = 0; tx->props.antenna.gain  = 1.0; tx->props.antenna.r_series  = 50.0;
            src->props.dc_voltage.voltage = 2.0;
            r0->props.resistor.resistance = r1->props.resistor.resistance = r2->props.resistor.resistance = 50.0;
            n0 = rx0->node_ids[0] = r0->node_ids[0] = pt_node(c, 260, 0);   rx0->node_ids[1] = r0->node_ids[1] = zero;
            n1 = rx1->node_ids[0] = r1->node_ids[0] = pt_node(c, 260, 200); rx1->node_ids[1] = r1->node_ids[1] = zero;
            n2 = rx2->node_ids[0] = r2->node_ids[0] = pt_node(c, 260, 400); rx2->node_ids[1] = r2->node_ids[1] = zero;
            ntx = tx->node_ids[0] = src->node_ids[0] = pt_node(c, 600, 0);  tx->node_ids[1] = src->node_ids[1] = zero;
        }
        Simulation *sim = ok ? simulation_create(c) : NULL;
        ok = sim && simulation_dc_analysis(sim);
        double v0 = ok ? circuit_get_node(c, n0)->voltage : NAN;
        double v1 = ok ? circuit_get_node(c, n1)->voltage : NAN;
        double v2 = ok ? circuit_get_node(c, n2)->voltage : NAN;
        bool good = ok && fabs(v0 - 1.0) < 1e-4 && fabs(v1) < 1e-6 && fabs(v2 - 2.0) < 1e-4;
        total++;
        fails += !good;
        printf("%s stock %-16s RX-before-TX: ch0=%.4f V (1.0), ch1=%.4f V (0.0), 2x=%.4f V (2.0)\n",
               good ? " OK " : "FAIL", "Antenna RX", v0, v1, v2);
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }
    {
        /* TX1 (2 V), RX (ch0, 50 ohm load), TX2 (4 V) -> average 3 V -> 1.5 V into 50/50 divider */
        Circuit *c = circuit_create();
        Component *gnd = c ? pt_add(c, COMP_GROUND, 0, 0, 0) : NULL;
        int zero = gnd ? (gnd->node_ids[0] = pt_node(c, 0, -20)) : -1;
        Component *tx1 = gnd ? pt_add(c, COMP_ANTENNA_TX, 100, 0, 0) : NULL;
        Component *rx  = gnd ? pt_add(c, COMP_ANTENNA_RX, 300, 0, 0) : NULL;
        Component *tx2 = gnd ? pt_add(c, COMP_ANTENNA_TX, 500, 0, 0) : NULL;
        Component *s1  = gnd ? pt_add(c, COMP_DC_VOLTAGE, 100, 200, 0) : NULL;
        Component *s2  = gnd ? pt_add(c, COMP_DC_VOLTAGE, 500, 200, 0) : NULL;
        Component *rl  = gnd ? pt_add(c, COMP_RESISTOR, 300, 200, 0) : NULL;
        int nr = -1;
        bool ok = tx1 && rx && tx2 && s1 && s2 && rl;
        if (ok) {
            tx1->props.antenna.channel = rx->props.antenna.channel = tx2->props.antenna.channel = 0;
            tx1->props.antenna.r_series = rx->props.antenna.r_series = tx2->props.antenna.r_series = 50.0;
            s1->props.dc_voltage.voltage = 2.0; s2->props.dc_voltage.voltage = 4.0;
            rl->props.resistor.resistance = 50.0;
            tx1->node_ids[0] = s1->node_ids[0] = pt_node(c, 100, 100); tx1->node_ids[1] = s1->node_ids[1] = zero;
            nr = rx->node_ids[0] = rl->node_ids[0] = pt_node(c, 300, 100); rx->node_ids[1] = rl->node_ids[1] = zero;
            tx2->node_ids[0] = s2->node_ids[0] = pt_node(c, 500, 100); tx2->node_ids[1] = s2->node_ids[1] = zero;
        }
        Simulation *sim = ok ? simulation_create(c) : NULL;
        ok = sim && simulation_dc_analysis(sim);
        double vr = ok ? circuit_get_node(c, nr)->voltage : NAN;
        bool good = ok && fabs(vr - 1.5) < 1e-4;
        total++;
        fails += !good;
        printf("%s stock %-16s TX1-RX-TX2 average: %.4f V (want 1.5)\n",
               good ? " OK " : "FAIL", "Antenna RX", vr);
        if (sim) simulation_free(sim);
        if (c) circuit_free(c);
    }
    printf("\nstock-test: %d checks, %d failed\n", total, fails);
    return fails ? 1 : 0;
}
#undef OPEN
