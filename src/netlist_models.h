/* Compact functional models for netlist import. Instantiation is by type
   and arity only. $1..$9 are caller nets. @ is private to the instance.
   The primitives stay visible and editable on the schematic. */
typedef struct {
    const char *model;
    int pins;
    const char *body;
} NetModel;

static const NetModel net_models[] = {
    {"PWM_POWER_SWITCH", 4, "X@sw $1 $2 $3 $4 IDEAL_SWITCH\nC@oss $1 $2 100p\n"},
    {"LM311", 4,  /* inverting, non-inverting, collector, emitter */
        "E@cmp @ctl 0 $1 $2 10000\n"
        "X@sink $3 $4 @ctl NPN_SWITCH\n"},
    {"DPDT_SWITCH", 5,
        "X@a $1 $2 $3 $5 SPDT_SWITCH\n"
        "X@b $2 $1 $4 $5 SPDT_SWITCH\n"},
    {"4_1_MULTIPLEXER", 9,
        "X@lo $3 $2 @lo $6 SPDT_SWITCH\n"
        "X@hi $5 $4 @hi $6 SPDT_SWITCH\n"
        "X@sel @hi @lo $1 $7 SPDT_SWITCH\n"},
    /* 90 dB output-referred at noise gain two, break at 10 kHz.
       The lead network rolls off above 100 MHz to keep feedthrough finite. */
    {"PSRR_90DB_10K", 4,
        "V@bias @bias 0 DC 5\nE@rail @r 0 $4 @bias 0.158113883\n"
        "R@series @r @e 9999\nC@lead @r @e 1.5917086n\nR@shunt @e 0 1\n"
        "E@sum @err $1 @e 0 1\nE@amp $3 0 @err $2 100000\n"},
    {"OP_AMP_PSRR_MODELLED", 4,  /* 80 dB input-referred at nominal 5 V */
        "V@bias @bias 0 DC 5\n"
        "E@err @err $1 $4 @bias 100u\n"
        "E@amp $3 0 @err $2 100000\n"},
    {"INA128", 8,  /* RG remains live between pins 5 and 6 */
        "R@bias1 $1 $4 10MEG\nR@bias2 $2 $4 10MEG\n"
        "E@a @a 0 $1 $5 1MEG\nE@b @b 0 $2 $6 1MEG\n"
        "R@f1 @a $5 25k\nR@f2 @b $6 25k\n"
        "E@diff $3 $4 @a @b 1\n"},
    {"INSTRUMENTATION_AMPLIFIER", 4, "E@ina $4 $3 $1 $2 1\n"},
    {"AUDIO_OP_AMP", 5, "E@amp $3 0 $1 $2 100000\n"},
    {"REGULATOR", 4,
        "X@en $1 0 $3 $2 SPDT_SWITCH\n"
        "E@pg $4 0 $3 0 1\n"},
    {"LDO_WITH_CURRENT_LIMIT", 3, /* 1 V across Rset, 10,000x mirror */
        "V@ref @ref 0 DC 1\n"
        "E@servo @drive 0 @ref $3 100000\n"
        "R@sense @drive $3 1k\n"
        "G@pass $1 $2 @drive $3 10\n"
        "D@lim $2 $1 DIODE\n"},
    {"PROTECTION_IC", 5, /* voltage window only */
        "V@lo @lo $2 DC 2.5\nV@hi @hi $2 DC 4.25\n"
        "E@uv @uv 0 @lo $1 10000\nE@ov @ov 0 $1 @hi 10000\n"
        "X@d $1 $2 $3 @uv SPDT_SWITCH\nX@c $1 $2 $4 @ov SPDT_SWITCH\n"},
    {"LINE_DRIVER", 4,
        "E@buf @buf $4 $1 $4 1\nR@out @buf $2 25\n"},
    {"RS_485_DRIVER", 6,
        "E@inv @inv $5 $6 $1 1\nE@buf @buf $5 $1 $5 1\n"
        "X@ena @buf @a $2 0 IDEAL_SWITCH\nX@enb @inv @b $2 0 IDEAL_SWITCH\n"
        "R@a @a $3 30\nR@b @b $4 30\n"},
    {"RS_485_RECEIVER", 6,
        "E@dif @dif 0 $1 $2 1000\n"
        "X@dec $6 $5 @dec @dif SPDT_SWITCH\nX@oe $5 @dec $4 $3 SPDT_SWITCH\n"},
    {"CAN_TRANSCEIVER", 6,
        "E@mid @mid $6 $5 $6 0.5\nE@hi @hi $6 $5 $6 0.7\nE@lo @lo $6 $5 $6 0.3\n"
        "E@en @en 0 $5 $1 1\n"
        "X@h @hi $3 @en 0 IDEAL_SWITCH\nX@l @lo $4 @en 0 IDEAL_SWITCH\n"
        "R@h @mid $3 30k\nR@l @mid $4 30k\n"
        "E@dif @dif 0 $3 $4 3\nX@rx $6 $5 $2 @dif SPDT_SWITCH\n"},
    {"LVDS_DRIVER", 5,
        "V@cm @cm $5 DC 1.2\nE@half @half $5 $4 $5 0.5\n"
        "G@tx $3 $2 $1 @half 0.00212121212\n"
        "R@p @cm $2 100k\nR@n @cm $3 100k\n"},
    {"LVDS_RECEIVER", 5,
        "E@dif @dif 0 $1 $2 100\nX@rx $4 $5 $3 @dif SPDT_SWITCH\n"}
};

typedef struct {
    char *data;
    size_t len, cap;
} NetText;

static bool nl_append(NetText *b, const char *s, size_t size) {
    if (size > 4 * 1024 * 1024 - b->len) return false;
    if (b->len + size + 1 > b->cap) {
        size_t cap = 2 * (b->len + size + 512);
        char *p = realloc(b->data, cap);
        if (!p) return false;
        b->data = p;
        b->cap = cap;
    }
    memcpy(b->data + b->len, s, size);
    b->len += size;
    b->data[b->len] = 0;
    return true;
}

static bool nl_expand_block(NetText *b, const char *body, char **tok, const char *prefix) {
    for (const char *s = body; *s; s++) {
        if (*s == '$') {
            const char *net = tok[*++s - '0'];
            if (!nl_append(b, net, strlen(net))) return false;
        } else if (*s == '@') {
            if (!nl_append(b, prefix, strlen(prefix))) return false;
        } else if (!nl_append(b, s, 1)) return false;
    }
    return true;
}

/* A single lossless coupled pair has an exact T-equivalent. Reject
   ambiguous references, reused windings and unsupported coupling factors. */
typedef struct {
    char ref[MAX_LABEL_LEN], a[NET_NAME_MAX], b[NET_NAME_MAX];
    double value, dcr;
    int uses;
} NetWinding;

static NetWinding *nl_winding(NetWinding *list, int count, const char *ref) {
    NetWinding *match = NULL;
    for (int i = 0; i < count; i++) {
        if (_stricmp(list[i].ref, ref)) continue;
        if (match) return NULL;
        match = &list[i];
    }
    return match;
}

static bool nl_expand_pair(NetText *b, NetWinding *p, NetWinding *s, double k, const char *prefix) {
    char line[512];
    double ratio = sqrt(s->value / p->value);
    /* Leakage and magnetizing inductance depend on |k|. Reverse only the
       ideal secondary for negative mutual inductance, keeping I(L2) in
       the original terminal order even when K precedes the windings. */
    bool reverse = k < 0;
    k = fabs(k);
    char secondary[20], pb_net[NET_NAME_MAX], sb_net[NET_NAME_MAX];
    snprintf(secondary, sizeof secondary, "%ss", prefix);
    snprintf(pb_net, sizeof pb_net, "%s", p->b);
    snprintf(sb_net, sizeof sb_net, "%s", s->b);
    char rlines[256] = "";
    int rlen = 0;
    if (p->dcr > 0) {
        snprintf(pb_net, sizeof pb_net, "%srp", prefix);
        rlen += snprintf(rlines + rlen, sizeof rlines - (size_t)rlen, "R%srp %s %s %.17g\n", prefix, pb_net, p->b, p->dcr);
    }
    if (s->dcr > 0) {
        snprintf(sb_net, sizeof sb_net, "%srs", prefix);
        rlen += snprintf(rlines + rlen, sizeof rlines - (size_t)rlen, "R%srs %s %s %.17g\n", prefix, sb_net, s->b, s->dcr);
    }
    int len = snprintf(line, sizeof line,
        "%s%s %s %sp %.17g\n%s %s %ss %.17g\nL%sm %sp %s %.17g\n"
        "X%sk %sp %s %s %s TRANSFORMER %.17g\n",
        rlines, p->ref, p->a, prefix, p->value*(1-k), s->ref, s->a, prefix, s->value*(1-k),
        prefix, prefix, pb_net, p->value*k, prefix, prefix, pb_net,
        reverse ? sb_net : secondary, reverse ? secondary : sb_net, ratio);
    return isfinite(ratio) && len > 0 && len < (int)sizeof line && nl_append(b, line, (size_t)len);
}

/* These four are a transistor with other parts around it. */
static bool nl_mos_made(const char *name) {
    return !_stricmp(name, "NMOS_10M") || !_stricmp(name, "PMOS_20M") || !_stricmp(name, "POWER_NMOS") || !_stricmp(name, "POWER_PMOS");
}

static bool nl_expand_models(Circuit *c, const char *text, NetText *b, int *expanded) {
    NetWinding *coils = calloc(MAX_COMPONENTS, sizeof *coils);
    if (!coils) return false;
    int count = 0;
    /* Choose a namespace absent from both pasted text and the existing sheet. */
    int space;
    char ns[12];
    for (space = 0; space < 10000; space++) {
        snprintf(ns, sizeof ns, "@%d_", space);
        if (strstr(text, ns)) continue;
        int j = 0;
        while (j < c->num_nodes && strncmp(c->nodes[j].name, ns, strlen(ns))) j++;
        if (j == c->num_nodes) break;
    }
    bool ok = space < 10000;
    /* Collect L definitions, count K references, then instantiate. This permits
       forward references and avoids depending on element order. */
    for (int pass = 0; ok && pass < 3; pass++) {
        for (const char *line = text; ok && *line; ) {
            const char *start = line;
            const char *end = strchr(start, '\n');
            size_t len = end ? (size_t)(end - start) : strlen(start);
            line += len + (end != NULL);
            char buf[512], *tok[NL_MAX_TOK];
            int n = 0;
            if (len < sizeof buf) {
                memcpy(buf, start, len);
                buf[len] = 0;
                n = nl_split(buf, tok);
            }
            int kind = n > 0 ? toupper((unsigned char)tok[0][0]) : 0;
            if (pass == 0) {
                if (kind == 'L' && (n == 4 || (n == 6 && (!_stricmp(tok[4], "DCR") || !_stricmp(tok[4], "RSER")))) &&
                    count < MAX_COMPONENTS &&
                    strlen(tok[0]) < MAX_LABEL_LEN && strlen(tok[1]) < NET_NAME_MAX &&
                    strlen(tok[2]) < NET_NAME_MAX) {
                    NetWinding *w = &coils[count++];
                    snprintf(w->ref, sizeof w->ref, "%s", tok[0]);
                    snprintf(w->a, sizeof w->a, "%s", tok[1]);
                    snprintf(w->b, sizeof w->b, "%s", tok[2]);
                    if (!nl_value(tok[3], &w->value) || !isfinite(w->value)) w->value = 0;
                    w->dcr = 0;
                    if (n == 6 && (!nl_value(tok[5], &w->dcr) || !isfinite(w->dcr) || w->dcr < 0)) w->value = 0;
                }
                continue;
            }
            NetWinding *p = NULL, *s = NULL;
            double k = 0;
            if (kind == 'K' && n == 4 && nl_value(tok[3], &k) && k != 0 && fabs(k) < 1) {
                p = nl_winding(coils, count, tok[1]);
                s = nl_winding(coils, count, tok[2]);
                if (!p || !s || p == s || p->value <= 0 || s->value <= 0) p = s = NULL;
            }
            if (pass == 1) {
                if (p) { p->uses++; s->uses++; }
                continue;
            }
            char prefix[16];
            snprintf(prefix, sizeof prefix, "%s%x_", ns, *expanded);
            if (p && (p->uses != 1 || s->uses != 1)) { ok = false; break; }
            if (p) {
                ok = nl_expand_pair(b, p, s, k, prefix);
                (*expanded)++;
                continue;
            }
            if (kind == 'L') {
                NetWinding *w = nl_winding(coils, count, tok[0]);
                if (w && w->uses) continue;
            }
            /* M1 d g s s NMOS_10M: these have their body on the source. */
            if (kind == 'M' && n == 6 && nl_mos_made(tok[5]) &&
                (!_stricmp(tok[3], tok[4]) || (nl_is_ground(tok[3]) && nl_is_ground(tok[4])))) tok[4] = tok[5], n = 5;
            /* Keep the user's MOSFET name ($0) in the drawing and warnings.
               Only the added body diode and capacitance need private names. */
            if (kind == 'M' && n == 5 && !_stricmp(tok[4], "NMOS_10M")) {
                /* About 10 milliohm at 12 V gate drive. */
                ok = nl_expand_block(b,
                    "$0 $1 $2 $3 NMOS W=80m L=1u LAMBDA=0.04 VTO=0.7 KP=110u\n"
                    "D@body $3 $1 DIODE\nC@oss $1 $3 100p\n", tok, prefix);
                (*expanded)++;
                continue;
            }
            if (kind == 'M' && n == 5 && !_stricmp(tok[4], "PMOS_20M")) {
                ok = nl_expand_block(b,
                    "$0 $1 $2 $3 PMOS W=106m L=1u LAMBDA=0.04 VTO=0.7 KP=110u\n"
                    "D@body $1 $3 DIODE\n", tok, prefix);
                (*expanded)++;
                continue;
            }
            /* These two presets use W/L as a proxy for low on-resistance.
               The P-channel width of 1 metre is not a measured gate area.
               Keep the body paths and explicit output capacitance, and
               let the user supply gate charge or enable the oxide model. */
            if (kind == 'M' && n == 5 && !_stricmp(tok[4], "POWER_NMOS")) {
                ok = nl_expand_block(b,
                    "$0 $1 $2 $3 NMOS W=10m L=1u LAMBDA=0.04 VTO=0.7 KP=110u GATECAPS=EXTERNAL\n"
                    "D@body $3 $1 DIODE\nC@oss $1 $3 100p\n", tok, prefix);
                (*expanded)++;
                continue;
            }
            if (kind == 'M' && n == 5 && !_stricmp(tok[4], "POWER_PMOS")) {
                ok = nl_expand_block(b,
                    "$0 $1 $2 $3 PMOS W=1 L=1u LAMBDA=0.04 VTO=0.7 KP=110u GATECAPS=EXTERNAL\n"
                    "D@body $1 $3 DIODE\n", tok, prefix);
                (*expanded)++;
                continue;
            }
            const NetModel *model = NULL;
            /* A block of the user's with the same name comes first. */
            const SubCircuitDef *own = kind == 'X' && n > 2 ? block_called(tok[n-1]) : NULL;
            if (kind == 'X' && !(own && own->num_pins == n - 2)) {
                for (size_t i = 0; i < sizeof net_models / sizeof net_models[0]; i++) {
                    const NetModel *m = &net_models[i];
                    if (n == m->pins + 2 && !_stricmp(m->model, tok[n-1])) { model = m; break; }
                }
            }
            if (model) {
                // Never alias caller pins through truncation.
                for (int j = 1; j <= model->pins; j++)
                    if (strlen(tok[j]) >= NET_NAME_MAX) ok = false;
                if (ok) ok = nl_expand_block(b, model->body, tok, prefix);
                (*expanded)++;
            } else {
                ok = nl_append(b, start, len) && nl_append(b, "\n", 1);
            }
            if (*expanded > MAX_COMPONENTS) ok = false;
        }
    }
    free(coils);
    return ok;
}
