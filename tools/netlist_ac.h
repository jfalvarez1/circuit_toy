/* Small-signal measurements for the netlist runner. Linearize at the DC
   solution, including BJT storage on the internal side of RB. Use explicit
   phasors for non-affine impedances. Switches and delay lines need other
   models. Keep the time-domain --netlist-bode for large-signal experiments. */
static bool ac_supported(const Component *p) {
    switch (p->type) {
        case COMP_INDUCTOR: return !p->props.inductor.zero_start;
        case COMP_GROUND: case COMP_LABEL: case COMP_RESISTOR: case COMP_PULSE_SOURCE: case COMP_PULSE_CURRENT: case COMP_PWL_SOURCE:
        case COMP_DC_VOLTAGE: case COMP_DC_CURRENT: case COMP_AC_VOLTAGE:
        case COMP_AC_CURRENT: case COMP_NPN_BJT: case COMP_PNP_BJT: case COMP_NPN_DARLINGTON: case COMP_PNP_DARLINGTON:
        case COMP_NMOS: case COMP_PMOS: case COMP_MOS_BSIM3: case COMP_NJFET: case COMP_PJFET: case COMP_VCVS: case COMP_VCCS: case COMP_CCVS: case COMP_CCCS:
        case COMP_EXPR_SOURCE: case COMP_EXPR_CURRENT:
        case COMP_TRANSFORMER: case COMP_TRANSFORMER_CT: case COMP_CRYSTAL: case COMP_VARACTOR: case COMP_DIODE:
        case COMP_ZENER: case COMP_SCHOTTKY: case COMP_LED: case COMP_PHOTODIODE: case COMP_TUNNEL_DIODE:
        case COMP_POTENTIOMETER: case COMP_THERMISTOR: case COMP_PHOTORESISTOR: case COMP_FUSE:
        case COMP_OPTOCOUPLER: case COMP_BATTERY: case COMP_LM317: case COMP_7805: case COMP_TL431:
            return true;
        case COMP_CAPACITOR: return true;
        case COMP_OPAMP: case COMP_OPAMP_REAL: case COMP_OTA: case COMP_UJT: return true;
        case COMP_VA: return !va_integrates(p);
        default: return false;
    }
}

/* Linearize dQ/dV at DC. ESR and ESL make the admittance nonlinear
   in frequency. Its real part includes both dielectric leakage and ESR. */
static bool capacitor_admittance(const Component *p, double omega, double *re, double *im) {
    double cap = component_incremental_capacitance(p, p->cap_vc);
    double r = fmax(0, p->props.capacitor.esr);
    double esl = fmax(0, p->props.capacitor.esl);
    double s = omega * cap;
    if (!(s > 0)) return false;
    double loss_r = 0, loss_x = 0;
    for (int j = 0; j < 3; ++j) {
        double loss = p->props.capacitor.loss_r[j], hz = p->props.capacitor.loss_hz[j];
        if (!(loss > 0 && hz > 0)) continue;
        double t = omega / (2*M_PI*hz);
        loss_r += loss / (1 + t*t);
        loss_x -= loss / (t + 1/t);
    }
    if (s < 1.0) {
        double rs = s * (r + loss_r);
        double xs = s * (omega * esl + loss_x) - 1.0;
        double z = hypot(rs, xs);
        if (!(z > 0)) return false;
        *re = (s / z) * (rs / z);
        *im = -(s / z) * (xs / z);
    } else {
        double x = omega * esl - 1.0 / s + loss_x;
        double z = hypot(r + loss_r, x);
        if (!(z > 0)) return false;
        *re = ((r + loss_r) / z) / z;
        *im = -(x / z) / z;
    }
    if (p->props.capacitor.leakage > 0) *re += 1/p->props.capacitor.leakage;
    return true;
}

static void winding_impedance(const Component *p, double current, double omega, double *r, double *x) {
    double rp = p->props.inductor.ideal ? 0 : p->props.inductor.r_parallel;
    *r = p->props.inductor.ideal ? 0 : fmax(0, p->props.inductor.dcr);
    *x = omega * component_incremental_inductance(p, current);
    if (rp > 0) {
        double z = hypot(rp, *x);
        *r += rp * (*x/z) * (*x/z);
        *x *= (rp/z) * (rp/z);
    }
}

static Vector *ac_point(Simulation *sim, double hz, int noise_node) {
    Circuit *c = sim->circuit;
    int n = sim->solution_size, nn = c->num_matrix_nodes;
    Matrix *g = matrix_create(n, n), *dynamic = matrix_create(n, n);
    Matrix *block = matrix_create(2*n, 2*n);
    Vector *scratch = vector_create(n), *drive = vector_create(2*n), *ans = NULL;
    if (!g || !dynamic || !block || !scratch || !drive) goto done;
    double omega = 2 * M_PI * hz;
    bool driven = false;
    for (int i = 0; i < sim->num_parts; i++) {
        Component *p = sim->parts[i].part;
        if (!ac_supported(p)) {
            fprintf(stderr, "Unsupported AC model: %s\n", p->label);
            goto done;
        }
        if (p->type == COMP_LABEL) continue;
        if (p->type == COMP_CAPACITOR && !p->props.capacitor.ideal) {
            int port[] = {c->node_map[p->node_ids[0]]-1, c->node_map[p->node_ids[1]]-1};
            double re, im;
            double cap = component_incremental_capacitance(p, p->cap_vc);
            if (!(omega * cap > 0)) {
                fprintf(stderr, "Capacitor admittance underflow at %s\n", p->label);
                goto done;
            }
            if (!capacitor_admittance(p, omega, &re, &im)) {
                fprintf(stderr, "Singular lossless series resonance at %s\n", p->label);
                goto done;
            }
            for (int k = 0; k < 2; k++) {
                int node = port[k], other = port[1-k];
                if (node < 0) continue;
                matrix_add(g, node, node, re);
                matrix_add(dynamic, node, node, re + im);
                if (other >= 0) {
                    matrix_add(g, node, other, -re);
                    matrix_add(dynamic, node, other, -re - im);
                }
            }
            continue;
        }
        bool cell = p->type == COMP_BATTERY && !p->props.battery.ideal;
        if (p->type == COMP_CRYSTAL || p->type == COMP_INDUCTOR || cell) {
            /* The series arm has both omega and 1/omega terms. Stamp
               its exact phasor impedance instead of differencing time
               steps. The ordinary AC block below reads B = dynamic - G. */
            int port[] = {c->node_map[p->node_ids[0]]-1, c->node_map[p->node_ids[1]]-1};
            int branch = nn + p->voltage_var_idx;
            double r, x, cp = 0;
            if (p->type == COMP_INDUCTOR) {
                winding_impedance(p, vector_get(sim->solution, branch), omega, &r, &x);
            } else if (cell) {
                component_battery_impedance(p, omega, &r, &x);
            } else {
                r = p->props.crystal.ideal ? 0 : p->props.crystal.rs;
                x = omega*p->props.crystal.ls - 1/(omega*p->props.crystal.cs);
                cp = p->props.crystal.cp;
            }
            matrix_add(g, branch, branch, -r);
            matrix_add(dynamic, branch, branch, -r-x);
            for (int k = 0; k < 2; k++) {
                int node = port[k], other = port[1-k];
                if (node < 0) continue;
                double sign = k == 0 ? 1 : -1;
                matrix_add(g, node, branch, sign);
                matrix_add(g, branch, node, sign);
                matrix_add(dynamic, node, branch, sign);
                matrix_add(dynamic, branch, node, sign);
                matrix_add(dynamic, node, node, omega * cp);
                if (other >= 0) matrix_add(dynamic, node, other, -omega * cp);
            }
            continue;
        }
        /* G is the DC Jacobian. In the second stamp set the coefficient
           1/(theta*dt) to omega. The reactive block is the difference. */
        Component *orig = p;
        double rule = orig->storage.theta;
        Component small;
        if ((p->type == COMP_CAPACITOR &&
             (p->props.capacitor.voltage != 0 || p->props.capacitor.force_zero)) ||
            (p->type == COMP_CAPACITOR_ELEC && p->props.capacitor_elec.voltage != 0)) {
            /* An initial condition sets the transient start, not a 1 mohm DC
               short across the capacitor during small-signal AC analysis. */
            small = *p;
            if (p->type == COMP_CAPACITOR) {
                small.props.capacitor.voltage = 0;
                small.props.capacitor.force_zero = false;
            } else {
                small.props.capacitor_elec.voltage = 0;
            }
            p = &small;
        }
        p->storage.theta = 1;
        component_stamp(p, g, scratch, c->node_map, nn, 0, sim->solution, 1e30);
        /* The small-signal pole is linear. A full-scale slew limit does
           not belong in its Jacobian. Stamp a copy to leave state intact. */
        if (component_is_opamp(p->type) && !p->props.opamp.ideal) {
            small = *p;
            small.props.opamp.slew_rate = 0;
            small.history.hold = 0;
            small.props.opamp.trapezoidal = false;  /* extract tau via 1/dt = omega */
            small.slew_latch = small.slew_tried = 0;
            /* At its limit no input moves the output, so the row just stamped has nothing from either. It has no
               pole then: hold it there, with its pins and its output resistance live. */
            int row = nn + p->voltage_var_idx;
            bool moves = false;
            for (int k = 0; k < 2; k++) {
                int node = c->node_map[p->node_ids[k]];
                moves |= node > 0 && matrix_get(g, row, node-1) != 0;
            }
            if (p->props.opamp.f_p2 > 0) {
                int p2 = row + (p->props.opamp.i_source > 0 || p->props.opamp.i_sink > 0 ? 2 : 1);
                moves |= matrix_get(g, row, p2) != 0;
            }
            if (!moves) {
                int out = c->node_map[p->node_ids[2]];
                double at = out > 0 ? vector_get(sim->solution, out-1) : 0;
                small.history.hold = 1e30;
                small.history.release_dir = at > .5 * (p->props.opamp.vmax + p->props.opamp.vmin) ? -1 : 1;
            }
            p = &small;
        }
        g_stamp_prev_step = sim->solution;
        component_stamp(p, dynamic, scratch, c->node_map, nn, 0, sim->solution, 1/omega);
        g_stamp_prev_step = NULL;
        orig->storage.theta = rule;
        if (noise_node >= 0) continue;
        if (p->type == COMP_PULSE_SOURCE && p->props.pulse_source.ac_magnitude > 0) {
            vector_add(drive, nn + p->voltage_var_idx, p->props.pulse_source.ac_magnitude);
            driven = true;
        } else if (p->type == COMP_AC_VOLTAGE) {
            double mag = p->props.ac_voltage.has_ac_magnitude
                       ? p->props.ac_voltage.ac_magnitude : p->props.ac_voltage.amplitude;
            vector_add(drive, nn + p->voltage_var_idx, mag);
            driven = true;
        } else if (p->type == COMP_AC_CURRENT) {
            int a = c->node_map[p->node_ids[0]], b = c->node_map[p->node_ids[1]];
            double mag = p->props.ac_current.has_ac_magnitude
                       ? p->props.ac_current.ac_magnitude : p->props.ac_current.amplitude;
            if (a > 0) vector_add(drive, a-1, -mag);
            if (b > 0) vector_add(drive, b-1, mag);
            driven = true;
        }
    }
    if (noise_node >= 0) vector_add(drive, noise_node, 1);
    else if (!driven) goto done;
    /* (G+jB)(x+jy) = u+jv in real arithmetic. */
    for (int i = 0; i < n; i++) {
        /* A row of tiny numbers, as at a node between two small capacitors far below 1 Hz, is not an empty row, which
           is what the solver would take it for. It is brought up to 1, and what drives it with it. */
        double most = 0;
        for (int j = 0; j < n; j++) {
            int row = noise_node >= 0 ? j : i, col = noise_node >= 0 ? i : j;
            most = fmax(most, fmax(fabs(matrix_get(g, row, col)), fabs(matrix_get(dynamic, row, col) - matrix_get(g, row, col))));
        }
        int sh = most > 0 && most < 1e-3 ? -ilogb(most) : 0;
        if (sh > 0) {
            vector_set(drive, i, ldexp(vector_get(drive, i), sh));
            vector_set(drive, n+i, ldexp(vector_get(drive, n+i), sh));
        }
        for (int j = 0; j < n; j++) {
            /* For output noise use the transposed complex system. One
               solve gives the transfer from every resistor's noise current. */
            int row = noise_node >= 0 ? j : i, col = noise_node >= 0 ? i : j;
            double gv = matrix_get(g, row, col), dv = matrix_get(dynamic, row, col);
            double a = sh > 0 ? ldexp(gv, sh) : gv;
            double b = (sh > 0 ? ldexp(dv, sh) : dv) - a;
            matrix_set(block, i, j, a);
            matrix_set(block, n+i, n+j, a);
            matrix_set(block, i, n+j, -b);
            matrix_set(block, n+i, j, b);
        }
    }
    ans = linear_solve(block, drive);
done:
    matrix_free(g); matrix_free(dynamic); matrix_free(block);
    vector_free(scratch); vector_free(drive);
    return ans;
}

/* Johnson noise only. Active parts determine the transfer, without
   additional device noise. Uncorrelated current variances add. */
static double passive_noise(Simulation *sim, Vector *v, double hz) {
    Circuit *c = sim->circuit;
    int n = sim->solution_size;
    double variance = 0;
    for (int i = 0; i < sim->num_parts; i++) {
        Component *p = sim->parts[i].part;
        if (p->type == COMP_INDUCTOR && !p->props.inductor.ideal) {
            /* Winding voltage noise enters the series branch equation. */
            int j = c->num_matrix_nodes + p->voltage_var_idx;
            double re = vector_get(v,j), im = vector_get(v,n+j);
            double resistance, reactance;
            winding_impedance(p, vector_get(sim->solution,j), 2*M_PI*hz, &resistance, &reactance);
            variance += (re*re + im*im) * resistance;
            continue;
        }
        if (component_real_transformer(p)) {
            /* The rows are those of stamp_transformer. The noise of a winding stands in series with it, so whatever a row takes
               from the voltage behind the winding it takes from the noise. That of the core is a current beside either half. */
            const bool tap = p->type == COMP_TRANSFORMER_CT;
            const int k = c->num_matrix_nodes + p->voltage_var_idx, leaks = k + 2 + tap, turns = leaks + 1;
            const double turn = p->props.transformer.turns_ratio / (tap ? 2 : 1);
            const double leak = p->props.transformer.l_leak / p->props.transformer.l_primary;
            const double loss = p->props.transformer.r_core > 0 ? .5 / p->props.transformer.r_core : 0;
            for (int part = 0; part < 2; part++) {
                const int at = part * n;
                const double core = vector_get(v, at + turns), near_leak = leak * vector_get(v, at + leaks) + core;
                const double first = vector_get(v, at + k) - loss * near_leak;
                const double lower = tap ? vector_get(v, at + k + 2) : 0;
                const double second = vector_get(v, at + k + 1) - lower - loss / turn * core;
                variance += first * first * component_winding_ohms(p, 0);
                variance += (second * second + lower * lower) * component_winding_ohms(p, 1);
                variance += (near_leak * near_leak + core * core) * loss;
            }
            continue;
        }
        double conductance;
        if (p->type == COMP_CAPACITOR && !p->props.capacitor.ideal) {
            double susceptance;
            if (!capacitor_admittance(p, 2*M_PI*hz, &conductance, &susceptance)) return NAN;
        } else if (p->type == COMP_RESISTOR) {
            conductance = 1 / component_resistance(p);
        } else continue;
        int a = c->node_map[p->node_ids[0]] - 1, b = c->node_map[p->node_ids[1]] - 1;
        double re = (a >= 0 ? vector_get(v,a) : 0) - (b >= 0 ? vector_get(v,b) : 0);
        double im = (a >= 0 ? vector_get(v,n+a) : 0) - (b >= 0 ? vector_get(v,n+b) : 0);
        variance += (re*re + im*im) * conductance;
    }
    return sqrt(4 * 1.380649e-23 * (g_environment.temperature + 273.15) * variance);
}

static int netlist_ac(const char *path, int count, char **freq, const char *noise_net) {
    Circuit *c = circuit_create();
    char err[256] = "";
    int placed = c ? netlist_build_file(c, path, err, sizeof err) : 0;
    Simulation *s = placed > 0 ? simulation_create(c) : NULL;
    int rc = 1;
    if (!s || strstr(err, "skipped") || strstr(err, "flattened") ||
        !simulation_dc_analysis(s) || !s->dc_converged || s->dc_residual > 1e-6 ||
        s->dc_floating_count) {
        fprintf(stderr, "AC requires a complete import and a valid bias: %s\n", err);
        goto done;
    }
    int noise_node = -1;
    if (noise_net) {
        for (int i = 0; i < c->num_nodes; i++)
            if (!_stricmp(c->nodes[i].name, noise_net))
                noise_node = c->node_map[c->nodes[i].id] - 1;
        if (noise_node < 0) goto done;
    }
    for (int f = 0; f < count; f++) {
        char *end;
        double hz = strtod(freq[f], &end);
        if (*end || !(hz > 0) || !isfinite(hz)) goto done;
        Vector *v = ac_point(s, hz, noise_node);
        if (!v) goto done;
        if (noise_net) {
            double density = passive_noise(s, v, hz);
            vector_free(v);
            if (!isfinite(density)) goto done;
            printf("NOISE %.17g %s %.12g\n", hz, noise_net, density);
            continue;
        }
        int n = s->solution_size;
        for (int i = 0; i < c->num_nodes; i++) {
            Node *node = &c->nodes[i];
            int j = c->node_map[node->id] - 1;
            if (j < 0 || !node->name[0]) continue;
            bool duplicate = false;
            for (int k = 0; k < i; k++) {
                Node *other = &c->nodes[k];
                if (!_stricmp(other->name, node->name)) { duplicate = true; break; }
            }
            if (duplicate) continue;
            printf("AC %.17g %s %.12g %.12g\n", hz, node->name, vector_get(v,j), vector_get(v,n+j));
        }
        for (int i = 0; i < c->num_components; i++) {
            Component *p = c->components[i];
            if (p->type != COMP_AC_VOLTAGE && p->type != COMP_DC_VOLTAGE) continue;
            int j = c->num_matrix_nodes + p->voltage_var_idx;
            printf("AC %.17g i(%s) %.12g %.12g\n", hz, p->label, vector_get(v,j), vector_get(v,n+j));
        }
        vector_free(v);
    }
    rc = 0;
done:
    if (s) simulation_free(s);
    if (c) circuit_free(c);
    return rc;
}
