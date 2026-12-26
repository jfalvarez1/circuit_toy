/* ---------------------------------------------------------------------------------------
 * Part of --netlist-test: a line for every kind of part that a netlist can place, and the settings it takes.
 *
 * A file with a .param in it goes through another reader than one without, and a line in a subcircuit gets its nets
 * from the call. The settings after a transistor's model were lost on the first of those ways, with nothing said: the
 * circuit had 100 mA where it should have had 20. So each line has to give the same part, number for number, on all
 * three, and each setting has to change the part.
 * ------------------------------------------------------------------------------------- */

/* @1 to @9 are its nets, in the order the line has them. `set` is written after it, one pair at a time. A line that
   the SPICE reader makes another part of has that part's type at the end, and the two are not compared. */
typedef struct { ComponentType type; const char *line, *set; ComponentType there; } NetPart;
static const NetPart NET_PARTS[] = {
    {COMP_RESISTOR, "R1 @1 @2 4k7", ""},
    {COMP_CAPACITOR, "C1 @1 @2 10n", ""},
    {COMP_INDUCTOR, "L1 @1 @2 10u", ""},
    {COMP_DC_VOLTAGE, "V1 @1 @2 DC 5", ""},
    {COMP_AC_VOLTAGE, "V1 @1 @2 SIN(1 2 3k)", ""},
    {COMP_TRIANGLE_WAVE, "V1 @1 @2 TRI(1 2 3k)", ""},
    {COMP_PULSE_SOURCE, "V1 @1 @2 PULSE(0 5 1u 1n 2n 3u 10u)", ""},
    {COMP_PWL_SOURCE, "V1 @1 @2 PWL(0 1 1m 5)", ""},
    {COMP_DC_CURRENT, "I1 @1 @2 DC 2m", ""},
    {COMP_AC_CURRENT, "I1 @1 @2 SIN(1m 2m 3k)", ""},
    {COMP_PULSE_CURRENT, "I1 @1 @2 PULSE(0 5m 1u 1n 2n 3u 10u)", ""},
    {COMP_VCVS, "E1 @1 @2 @3 @4 12", "", COMP_EXPR_SOURCE},
    {COMP_VCCS, "G1 @1 @2 @3 @4 2m", ""},
    {COMP_DELAY_LINE, "T1 @1 @2 50 5n", ""},
    {COMP_DIODE, "D1 @1 @2 1N4148", ""},
    {COMP_DIODE, "D1 @1 @2 DIODE", "IS=3n N=1.8 CJO=4p VJ=1 M=.4 TT=20n"},
    {COMP_ZENER, "D1 @1 @2 ZENER", "BV=8.2 RZ=3"},
    {COMP_SCHOTTKY, "D1 @1 @2 SCHOTTKY", ""},
    {COMP_VARACTOR, "D1 @1 @2 VARACTOR", "CJO=30p VJ=.6 M=.4"},
    {COMP_NPN_BJT, "Q1 @1 @2 @3 2N3904", "VAF=50 IKF=40m IKR=1m PMAX=2"},
    {COMP_PNP_BJT, "Q1 @1 @2 @3 2N3906", "VAF=50 IKF=40m IKR=1m PMAX=2"},
    {COMP_NPN_BJT, "Q1 @1 @2 @3 NPN", "VAF=50 PMAX=2"},
    {COMP_NPN_BJT, "Q1 @1 @2 @3 EM_NPN", "IKF=5m"},
    {COMP_NPN_DARLINGTON, "Q1 @1 @2 @3 NPN_DARLINGTON", "BF=20k IS=1f NF=1.1 BR=3 NR=1.1 VAF=80 VAR=20 IKF=.5 IKR=.1 "
        "ISE=1f NE=1.7 ISC=1f NC=1.8 CJE=5p VJE=.8 MJE=.4 CJC=5p VJC=.8 MJC=.4 TF=1n XTF=2 VTF=4 ITF=.1 TR=50n EG=1.1 "
        "XTI=2 XTB=1 TNOM=50 PMAX=1"},
    {COMP_PNP_DARLINGTON, "Q1 @1 @2 @3 PNP_DARLINGTON", "BF=20k VAF=80 PMAX=1"},
    {COMP_NPN_DARLINGTON, "Q1 @1 @2 @3 MPSA14", "PMAX=1"},
    {COMP_PNP_DARLINGTON, "Q1 @1 @2 @3 MMBTA64", "PMAX=1"},
    {COMP_NJFET, "J1 @1 @2 @3 NJF", "IDSS=5m VP=-3 LAMBDA=.02"},
    {COMP_PJFET, "J1 @1 @2 @3 PJF", "IDSS=5m VP=3 LAMBDA=.02"},
    {COMP_NMOS, "M1 @1 @2 @3 NMOS", "W=90u L=2u CDS=30p"},
    {COMP_PMOS, "M1 @1 @2 @3 IRF9540N", ""},
    {COMP_MOS_BSIM3, "M1 @1 @2 @3 @4 BSIM3N", "W=20u L=2u M=2 VTH0=.5"},
    {COMP_UJT, "X1 @1 @2 @3 UJT", "ETA=.6 RBB=5k"},
    {COMP_SCR, "X1 @1 @2 @3 SCR", "VGT=.8 IGT=5m IH=6m VF=1.2"},
    {COMP_TRIAC, "X1 @1 @2 @3 TRIAC", "VGT=.8 IGT=5m IH=6m VF=1.2"},
    {COMP_DIAC, "X1 @1 @2 DIAC", "VBO=33 VF=2"},
    {COMP_OPAMP, "X1 @1 @2 @3 OPAMP", ""},
    {COMP_OPAMP, "X1 @1 @2 @3 OPAMP_5V", ""},
    {COMP_OPAMP, "X1 @1 @2 @3 REAL_OPAMP 100k 0.05", "ROUT=100 ISOURCE=10m ISINK=6m TREC=1u"},
    {COMP_OPAMP, "X1 @1 @2 @3 REAL_OPAMP", "GAIN=50k GBW=2MEG SR=3 VOS=1m IBIAS=100n CMRR=80 RIN=1MEG ROUT=100 VCC=12 VEE=-5"},
    {COMP_OPAMP, "X1 @1 @2 @3 LM741", "VOS=-1.5m IBIAS=100n SR=.6 RTH=150"},
    {COMP_OTA, "X1 @1 @2 @3 @4 OTA", "VCC=12 VEE=-5"},
    {COMP_PLL, "X1 @1 @2 @3 @4 PLL", "FMIN=1k FMAX=40k VDD=3.3 FN=200 ZETA=1"},
    {COMP_VCO, "X1 @1 @2 @3 VCO 1k 500", ""},
    {COMP_555_TIMER, "X1 @1 @2 @3 @4 @5 TIMER_555", ""},
    {COMP_CRYSTAL, "X1 @1 @2 CRYSTAL 40 12m 20f 5p", ""},
    {COMP_TRANSFORMER, "X1 @1 @2 @3 @4 TRANSFORMER 10", ""},
    {COMP_ANALOG_SWITCH, "X1 @1 @2 @3 ANALOG_SWITCH", "VON=.6 VOFF=.4 RON=2 ROFF=1T ATZERO=1"},
    {COMP_SPDT_DRIVEN, "X1 @1 @2 @3 @4 SPDT_SWITCH", ""},
    {COMP_7805, "X1 @1 @2 @3 LDO_REGULATOR", ""},
    {COMP_NOT_GATE, "X1 @1 @2 NOT_GATE", "TPD=10n"},
    {COMP_SCHMITT_INV, "X1 @1 @2 SCHMITT_INVERTER", "TPD=10n"},
    {COMP_XOR_GATE, "X1 @1 @2 @3 XOR_GATE", ""},
    {COMP_SR_LATCH, "X1 @1 @2 @3 SR_LATCH", ""},
    {COMP_D_FLIPFLOP, "X1 @1 @2 @3 @4 D_FLIPFLOP", "VDD=3.3"},
    {COMP_JK_FLIPFLOP, "X1 @1 @2 @3 @4 @5 JK_FLIPFLOP", "VDD=3.3"},
    {COMP_T_FLIPFLOP, "X1 @1 @2 @3 T_FLIPFLOP", "VDD=3.3"},
    {COMP_COUNTER, "X1 @1 @2 @3 @4 @5 @6 @7 COUNTER", "VDD=3.3 MOD=6"},
    {COMP_MONOSTABLE, "X1 @1 @2 @3 ONE_SHOT", "VDD=3.3 WIDTH=2m"},
    {COMP_MUX_2TO1, "X1 @1 @2 @3 @4 MUX", "VDD=3.3"},
    {COMP_DEMUX_1TO2, "X1 @1 @2 @3 @4 DEMUX", "VDD=3.3"},
    {COMP_HALF_ADDER, "X1 @1 @2 @3 @4 HALF_ADDER", "VDD=3.3"},
    {COMP_FULL_ADDER, "X1 @1 @2 @3 @4 @5 FULL_ADDER", "VDD=3.3"},
    {COMP_TRISTATE_BUF, "X1 @1 @2 @3 TRISTATE", "VDD=3.3"},
    {COMP_ADC, "X1 @1 @2 @3 @4 ADC", ""},
    {COMP_DAC, "X1 @1 @2 @3 @4 DAC", ""},
    {COMP_SHIFT8, "X1 @1 @2 @3 @4 @5 @6 SHIFT_REGISTER", ""},
    {COMP_LOGIC_CELL, "U1 @1 @2 @3 @4 @5 NAND", "TR=27n TF=19n VOUT=1"},
};

/* The ways a line gets in */
enum { NET_PLAIN, NET_SPICE, NET_CALLED, NET_WAYS };
static const char *const NET_WAY[NET_WAYS] = {"on its own", "in a file with a .param", "in a subcircuit"};

/* The part that `line` and the pairs in `set` place, in a circuit to be freed */
static Component *net_part(const char *line, const char *set, int way, Circuit **into, char *err, size_t size) {
    char deck[1200], row[600];
    size_t n = 0;
    int nets = 0;
    for (const char *s = line; *s && n + 8 < sizeof row; s++) {
        if (*s != '@') { row[n++] = *s; continue; }
        int k = *++s - '0';
        if (k > nets) nets = k;
        n += (size_t)snprintf(row + n, sizeof row - n, way == NET_CALLED ? "%d" : "n%d", k);
    }
    snprintf(row + n, sizeof row - n, " %s", set);
    if (way == NET_CALLED) {
        char inside[40] = "", outside[60] = "";
        for (int k = 1; k <= nets; k++) {
            size_t a = strlen(inside), b = strlen(outside);
            snprintf(inside + a, sizeof inside - a, " %d", k);
            snprintf(outside + b, sizeof outside - b, " n%d", k);
        }
        snprintf(deck, sizeof deck, "* t\n.subckt box%s\n%s\n.ends\nX9%s box\n.end\n", inside, row, outside);
    } else snprintf(deck, sizeof deck, way == NET_SPICE ? "* t\n.param unused=1\n%s\n.end\n" : "%s\n", row);
    Circuit *c = *into = circuit_create();
    err[0] = 0;
    if (!c || netlist_build(c, deck, err, size) < 1 || strstr(err, "skipped") || strstr(err, "not known") || strstr(err, "Left out"))
        return NULL;
    Component *found = NULL;
    for (int k = 0; k < c->num_components; k++) {
        if (c->components[k]->type == COMP_GROUND) continue;
        if (found) { snprintf(err, size, "it is more than one part"); return NULL; }
        found = c->components[k];
    }
    return found;
}

static bool net_same(const Circuit *a, const Component *p, const Circuit *b, const Component *q, char *why, size_t size) {
    if (p->type != q->type) { snprintf(why, size, "it is another part, %s", component_type_key(q->type)); return false; }
    for (int k = 0; k < p->num_terminals; k++) {
        const Node *x = circuit_get_node((Circuit *)a, p->node_ids[k]), *y = circuit_get_node((Circuit *)b, q->node_ids[k]);
        if (!x || !y || _stricmp(x->name, y->name)) {
            snprintf(why, size, "its pin %d is on %s and not on %s", k + 1, y ? y->name : "nothing", x ? x->name : "nothing");
            return false;
        }
    }
    /* A number may lose its last digit on the way through text. What is no number, as a switch, is compared bit for bit
       but for a named part, whose record is written whole, so that what lies between its members is anything, and for a
       delay line, which keeps the address of its samples there. */
    const double *u = (const double *)(const void *)&p->props, *v = (const double *)(const void *)&q->props;
    for (size_t k = 0; k < sizeof p->props / sizeof *u; k++) {
        bool number = fabs(u[k]) > 1e-300 || fabs(v[k]) > 1e-300;
        if (!memcmp(&u[k], &v[k], sizeof *u) || (number ? fabs(u[k] - v[k]) <= 1e-12 * fabs(u[k])
                                                       : p->part[0] || p->type == COMP_DELAY_LINE)) continue;
        snprintf(why, size, "a setting at byte %u is %g and not %g", (unsigned)(k * sizeof *u), v[k], u[k]);
        return false;
    }
    return true;
}

/* What is refused, and what is said about it */
static const struct { const char *line, *says; } NET_REFUSED[] = {
    {"X1 b2 e b1 UJT ETA=2", "X1, ETA goes from 0.05 to 0.95"},
    {"X1 b2 e b1 UJT ETA=lots", "X1, ETA has no value"},
    {"X1 b2 e b1 UJT ETA=.6 ETA=.7", "X1, ETA is there twice"},
    {"X1 b2 e b1 UJT BETA=3", "X1, it has no setting BETA"},
    {"X1 p m o b OTA VCC=5 VEE=5", "X1, VCC has to be above VEE"},
    {"X1 i f o l PLL FMIN=20k FMAX=10k", "X1, FMAX has to be above FMIN"},
    {"X1 i f o l PLL FN", "X1, FN has no value"},
    {"X1 p m o REAL_OPAMP VCC=-20", "X1, VCC has to be above VEE"},
    {"X1 p m o REAL_OPAMP 1MEG 1 GBW=2MEG", "X1, its bandwidth is there twice"},
    {"X1 p m o REAL_OPAMP CMRR=0", "X1, CMRR goes from 1 to 300"},
    {"Q1 c b e NPN_DARLINGTON RB=100", "Q1, it has no setting RB"},
    {"Q1 c b e NPN_DARLINGTON BF=-5", "Q1, BF cannot be negative"},
    {"Q1 c b e PNP_DARLINGTON PMAX=0", "Q1, no transistor has such values"},
    {"Q1 c b e MPSA14 BF", "Q1, BF has no value"},
};

/* A line that places what the palette does */
static const NetPart NET_PLACED[] = {
    {COMP_NPN_DARLINGTON, "Q1 @1 @2 @3 MPSA14", ""},
    {COMP_PNP_DARLINGTON, "Q1 @1 @2 @3 MMBTA64", ""},
    {COMP_UJT, "X1 @1 @2 @3 UJT", ""},
    {COMP_OTA, "X1 @1 @2 @3 @4 OTA", ""},
    {COMP_PLL, "X1 @1 @2 @3 @4 PLL", ""},
    {COMP_OPAMP_REAL, "X1 @1 @2 @3 REAL_OPAMP", "VOS=1m IBIAS=100n CMRR=80 RIN=1MEG"},
};

static int netlist_parts_test(int *total) {
    int fails = 0;
    char err[400], why[200];
    for (size_t i = 0; i < sizeof NET_PLACED / sizeof *NET_PLACED; i++) {
        Circuit *c = NULL;
        const Component *p = net_part(NET_PLACED[i].line, NET_PLACED[i].set, NET_PLAIN, &c, err, sizeof err);
        const double *has = p ? (const double *)(const void *)&p->props : NULL;
        const double *want = (const double *)(const void *)&component_get_info(NET_PLACED[i].type)->default_props;
        size_t k = 0, count = sizeof p->props / sizeof *want;
        while (has && k < count && (!memcmp(&has[k], &want[k], sizeof *want) ||
                                    (fabs(want[k]) > 1e-300 && fabs(has[k] - want[k]) <= 1e-12 * fabs(want[k])))) k++;
        ++*total;
        if (!has || k < count) {
            fails++;
            printf("FAIL netlist part: %s %s is not the %s of the palette, from byte %zu\n", NET_PLACED[i].line, NET_PLACED[i].set,
                   component_get_info(NET_PLACED[i].type)->name, k * sizeof *want);
        }
        circuit_free(c);
    }
    for (size_t i = 0; i < sizeof NET_PARTS / sizeof *NET_PARTS; i++) {
        const NetPart *row = &NET_PARTS[i];
        Circuit *plain = NULL, *bare = NULL;
        const Component *p = net_part(row->line, row->set, NET_PLAIN, &plain, err, sizeof err);
        bool ok = p && p->type == row->type;
        ++*total;
        if (!ok) {
            fails++;
            printf("FAIL netlist part: %s %s: %s\n", row->line, row->set, p ? component_type_key(p->type) : err);
        }
        for (int way = NET_SPICE; ok && way < NET_WAYS; way++) {
            Circuit *other = NULL;
            const Component *q = net_part(row->line, row->set, way, &other, err, sizeof err);
            ++*total;
            if (!q || (q->type != row->there && !net_same(plain, p, other, q, why, sizeof why))) {
                fails++;
                printf("FAIL netlist part %s: %s %s: %s\n", NET_WAY[way], row->line, row->set, q ? why : err);
            }
            circuit_free(other);
        }
        /* each setting on its own */
        const Component *without = ok ? net_part(row->line, "", NET_PLAIN, &bare, err, sizeof err) : NULL;
        for (const char *s = row->set; without && *s;) {
            char one[60];
            size_t n = strcspn(s, " ");
            snprintf(one, sizeof one, "%.*s", (int)n, s);
            Circuit *other = NULL;
            const Component *q = net_part(row->line, one, NET_PLAIN, &other, err, sizeof err);
            ++*total;
            if (!q || !memcmp(&q->props, &without->props, sizeof q->props)) {
                fails++;
                printf("FAIL netlist part: %s: %s %s\n", row->line, one, q ? "changes nothing" : err);
            }
            circuit_free(other);
            s += n;
            s += strspn(s, " ");
        }
        circuit_free(plain);
        circuit_free(bare);
    }
    for (size_t i = 0; i < sizeof NET_REFUSED / sizeof *NET_REFUSED; i++) {
        Circuit *c = circuit_create();
        err[0] = 0;
        int placed = c ? netlist_build(c, NET_REFUSED[i].line, err, sizeof err) : 0;
        ++*total;
        if (placed > 0 || !strstr(err, NET_REFUSED[i].says)) {
            fails++;
            printf("FAIL netlist refusal: %s: \"%s\" does not say \"%s\"\n", NET_REFUSED[i].line, err, NET_REFUSED[i].says);
        }
        circuit_free(c);
    }
    /* A setting that Properties shows as a row of the table can be written, too. */
    for (int t = 0; t < COMP_TYPE_COUNT; t++) {
        const PartSetting *s = NULL;
        for (int k = 0, count = component_settings((ComponentType)t, &s); k < count; k++) {
            bool there = false;
            for (size_t i = 0; i < sizeof NET_PARTS / sizeof *NET_PARTS; i++) {
                char word[40];
                snprintf(word, sizeof word, "%s=", s[k].word);
                there = there || (NET_PARTS[i].type == (ComponentType)t && strstr(NET_PARTS[i].set, word));
            }
            ++*total;
            if (!there) {
                fails++;
                printf("FAIL netlist part: %s has no line here that sets %s\n", component_type_key((ComponentType)t), s[k].word);
            }
        }
    }
    printf("%s netlist parts: %u lines, each three ways and setting by setting\n", fails ? "FAIL" : " OK ",
           (unsigned)(sizeof NET_PARTS / sizeof *NET_PARTS));
    return fails;
}
