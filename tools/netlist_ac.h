/* AC phasors and noise of a netlist, for the runner. The analysis is in src/small_signal.c. Keep the time-domain
   --netlist-bode for large-signal experiments. */
static int netlist_ac(const char *path, int count, char **freq, const char *noise_net) {
    Circuit *c = circuit_create();
    char err[256] = "";
    int placed = c ? netlist_build_file(c, path, err, sizeof err) : 0;
    char why[160] = "";
    if (placed > 0) small_signal_drop_starts(c);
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
    char silent[100];
    if (noise_net && err[0] && strstr(err, " KF")) fprintf(stderr, "%s\n", err);
    if (noise_net && small_signal_silent(s, silent, sizeof silent)) fprintf(stderr, "Without the noise of %s, whose model has none.\n", silent);
    for (int f = 0; f < count; f++) {
        char *end;
        double hz = strtod(freq[f], &end);
        if (*end || !(hz > 0) || !isfinite(hz)) goto done;
        if (noise_net) {
            double density = small_signal_noise(s, hz, noise_node, NULL, why, sizeof why);
            if (!isfinite(density)) goto done;
            printf("NOISE %.17g %s %.12g\n", hz, noise_net, density);
            continue;
        }
        Vector *v = small_signal_solve(s, hz, NULL, why, sizeof why);
        if (!v) goto done;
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
    if (why[0]) fprintf(stderr, "%s\n", why);
    if (s) simulation_free(s);
    if (c) circuit_free(c);
    return rc;
}
