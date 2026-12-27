/* ---------------------------------------------------------------------------------------
 * --bms-test: the battery management system protects its cells.
 *
 * What it should do is worked out here from the parts, not read from the program inside it: a cell of 40 mAh holds
 * 144 C, 4.3k is what a 10k thermistor of B 3950 has at 45.3 C, three amps is the limit. Every case runs at three step
 * sizes, because a program that measures, waits and decides is the sort of thing whose answer comes to hang on them.
 * ------------------------------------------------------------------------------------- */

typedef struct {
    Circuit *c;
    Simulation *sim;
    Component *cell[3], *drain[3], *charge, *load, *load_on, *plug, *shunt, *mcu;
    bool ok;
} Bms;

static Bms bms_open(double dt, double a, double b, double c, bool plugged, double load_ohms) {
    Bms m = { circuit_create() };
    int cells = 0, switches = 0, levers = 0;
    double at[3] = { a, b, c };
    m.ok = circuit_place_template(m.c, CIRCUIT_BMI_BMS, 0, 0) > 0;
    for (int i = 0; i < m.c->num_components; i++) {
        Component *p = m.c->components[i];
        if (p->type == COMP_BATTERY && cells < 3) m.cell[cells++] = p;
        if (p->type == COMP_MCU) m.mcu = p;
        if (p->type == COMP_RESISTOR && p->props.resistor.power_rating > 40) m.load = p;
        if (p->type == COMP_RESISTOR && p->props.resistor.resistance < .1) m.shunt = p;
        if (p->type == COMP_SPST_SWITCH) { if (levers++) m.plug = p; else m.load_on = p; }
        if (p->type == COMP_ANALOG_SWITCH) { if (switches < 3) m.drain[switches++] = p; else m.charge = p; }
    }
    m.ok = m.ok && cells == 3 && m.mcu && m.load && m.shunt && m.plug && m.charge;
    m.sim = simulation_create(m.c);
    if (!m.ok) return m;
    for (int k = 0; k < 3; k++) m.cell[k]->props.battery.initial_depth = 1 - at[k];
    m.plug->props.switch_spst.closed = plugged;
    m.load_on->props.switch_spst.closed = load_ohms > 0;
    if (load_ohms > 0) m.load->props.resistor.resistance = load_ohms;
    simulation_reset(m.sim);
    m.ok = simulation_dc_analysis(m.sim);
    simulation_start(m.sim);
    m.sim->time_step = dt;
    m.sim->retune_done = 2;
    return m;
}

static void bms_close(Bms *m) { simulation_free(m->sim); circuit_free(m->c); }

static double bms_across(const Bms *m, const Component *p) { return node_v(m->c, p->node_ids[0]) - node_v(m->c, p->node_ids[1]); }
/* Amps out of the pack, negative while it is charged */
static double bms_amps(const Bms *m) { return -bms_across(m, m->shunt) / m->shunt->props.resistor.resistance; }
static bool bms_step(Bms *m, double until) { return m->ok && m->sim->time < until && (m->ok = simulation_step(m->sim)); }
static bool bms_drains(const Bms *m, int k) { return fabs(bms_across(m, m->drain[k])) < 1; }
static int bms_digit(const Bms *m) {
    const double *pin = m->mcu->props.mcu.pin_level;
    return (int)(8 * pin[0] + 4 * pin[1] + 2 * pin[2] + pin[3]);
}

static int bms_say(bool ok, double dt, const char *what) {
    printf("%s bms  steps of %.2f ms: %s\n", ok ? " OK " : "[FAIL]", 1e3 * dt, what);
    return !ok;
}

static int bms_test(void) {
    static const double steps[] = { .2e-3, .5e-3, 1e-3 };
    double room = g_environment.temperature;
    char say[200];
    int fails = 0, total = 0;
    printf("bms-test: three cells watched by a program\n\n");
    for (int j = 0; j < 3; j++) {
        double dt = steps[j], bend = 0;
        g_environment.temperature = 25;

        /* As it opens: the lowest cell is left alone and the others come down to it. The digit is the charge that
           went through the shunt. What the drained cells give up does not pass it: 12 and 6 % of a cell at most,
           which is 6 % of the pack that the digit can be ahead. */
        Bms m = bms_open(dt, .62, .50, .56, true, 0);
        int wrong = 0, looked = 0, lowest = 0;
        for (double at = .5; m.ok && at <= 40; at += .5) {
            while (bms_step(&m, at)) lowest += bms_drains(&m, 1) && m.cell[1]->props.battery.charge_state < m.cell[2]->props.battery.charge_state - .01;
            double mean = 0;
            for (int k = 0; k < 3; k++) mean += 100 * m.cell[k]->props.battery.charge_state / 3;
            int digit = bms_digit(&m);
            looked++;
            wrong += digit < (int)((mean - 1) / 10) || digit > (int)((mean + 6) / 10);
            bend = mean;
        }
        double low = 1, high = 0;
        for (int k = 0; k < 3; k++) {
            low = fmin(low, m.cell[k]->props.battery.charge_state);
            high = fmax(high, m.cell[k]->props.battery.charge_state);
        }
        snprintf(say, sizeof say, "charged from 56 %% to %.0f %% in 40 s, the digit wrong %d times in %d, cells %.1f %% apart from 12", bend, wrong, looked, 100 * (high - low));
        total++;
        fails += bms_say(m.ok && !wrong && !lowest && bend > 66 && high - low < .055, dt, say);
        bms_close(&m);

        /* One cell full and two not: it stops the charger for the full one, and drains that one only */
        m = bms_open(dt, .99, .80, .80, true, 0);
        double most = 0;
        bool drained = false, others = false;
        while (bms_step(&m, .06)) { }
        while (bms_step(&m, 1)) {
            most = fmax(most, -bms_amps(&m));
            drained |= bms_drains(&m, 0);
            others |= bms_drains(&m, 1) || bms_drains(&m, 2);
        }
        snprintf(say, sizeof say, "one cell full: at most %.3f A more into the pack, and that cell alone is drained", most);
        total++;
        fails += bms_say(m.ok && most < .01 && drained && !others, dt, say);
        bms_close(&m);

        /* An empty cell takes the load off at 3.2 V, for good. The load is let on above 3.5 V, which is 17 %. */
        m = bms_open(dt, .22, .40, .40, false, 10);
        double off = 0, volts = 0, back = 0, first = 0;
        while (bms_step(&m, 40)) {
            double amps = bms_amps(&m);
            if (m.sim->time > .1 && first == 0) first = amps;
            if (amps > .5) { volts = bms_across(&m, m.cell[0]); if (off > 0) back = 1; }
            else if (m.sim->time > .1 && off == 0) off = m.sim->time;
            if (off > 0 && m.sim->time > off + 5) break;
        }
        snprintf(say, sizeof say, "the load of %.2f A is off after %.1f s, with the lowest cell at %.3f V and %.1f %%", first, off, volts,
                 100 * m.cell[0]->props.battery.charge_state);
        total++;
        fails += bms_say(m.ok && first > .9 && first < 1.2 && off > 0 && !back && fabs(volts - 3.2) < .02 && m.cell[0]->props.battery.charge_state > .01, dt, say);
        bms_close(&m);

        /* Too much current: off within a round of readings, and another try every two seconds */
        m = bms_open(dt, .60, .60, .60, false, 3);
        int bursts = 0;
        double since = 0, longest = 0, started = 0, apart = 0, peak = 0;
        bool was = false;
        while (bms_step(&m, 7)) {
            bool now = bms_amps(&m) > 3;
            peak = fmax(peak, bms_amps(&m));
            if (now && !was) { if (bursts++) apart = m.sim->time - started; started = since = m.sim->time; }
            if (now) longest = fmax(longest, m.sim->time - since);
            was = now;
        }
        snprintf(say, sizeof say, "%.2f A is cut after %.0f ms at most, and tried again after %.2f s, %d times in 7 s", peak, 1e3 * longest, apart, bursts);
        total++;
        fails += bms_say(m.ok && peak > 3 && peak < 4 && longest < .1 && apart > 2 && apart < 2.15 && bursts == 4, dt, say);
        bms_close(&m);

        /* Warm cells take no charge. 4.3k is 10k exp(3950 (1/T - 1/298.15)) at 45.3 C. */
        double limit = 1 / (1 / 298.15 + log(.43) / 3950) - 273.15, stops = 0;
        for (double t = 40; t <= 50 && !stops; t += .5) {
            g_environment.temperature = (float)t;
            m = bms_open(dt, .60, .60, .60, true, 0);
            while (bms_step(&m, .2)) { }
            if (!m.ok || bms_amps(&m) > -.1) stops = t;
            bms_close(&m);
        }
        snprintf(say, sizeof say, "no charge from %.1f C on, by the thermistor's equation from %.2f C on", stops, limit);
        total++;
        fails += bms_say(stops >= limit && stops < limit + .6, dt, say);
    }
    g_environment.temperature = room;
    printf("\nbms-test: %d cases, %d wrong\n", total, fails);
    return fails ? 1 : 0;
}
