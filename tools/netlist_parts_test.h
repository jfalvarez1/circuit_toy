/* ---------------------------------------------------------------------------------------
 * Part of --netlist-test: a line for every kind of part that a netlist can place, and the settings it takes.
 *
 * A file with a .param in it goes through another reader than one without, and a line in a subcircuit gets its nets
 * from the call. The settings after a transistor's model were lost on the first of those ways, with nothing said: the
 * circuit had 100 mA where it should have had 20. Then a parameter W of the file made a MOSFET with W=90u nine times
 * too narrow, and one called PJF turned a P-channel JFET into an N-channel one. So each line has to give the same part,
 * number for number, on every way in, and each setting has to change the part.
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
    {COMP_DELAY_LINE, "T1 @1 @2 50 5n", "IC=2"},
    {COMP_DIODE, "D1 @1 @2 1N4148", ""},
    {COMP_DIODE, "D1 @1 @2 DIODE", "IS=3n N=1.8 CJO=4p VJ=.9 M=.4 TT=20n BV=60 IBV=1u IKF=1 ISR=1p EG=.7 XTI=0 TNOM=50 T_ABS=40"},
    {COMP_DIODE, "D1 @1 @2 DIODE BV=60", "NBV=2 IBVL=1n NBVL=3 TBV1=1m TBV2=1u NR=3"},
    {COMP_ZENER, "D1 @1 @2 ZENER", "BV=8.2 RZ=3"},
    {COMP_SCHOTTKY, "D1 @1 @2 SCHOTTKY", ""},
    {COMP_VARACTOR, "D1 @1 @2 VARACTOR", "CJO=30p VJ=.6 M=.4"},
    {COMP_NPN_BJT, "Q1 @1 @2 @3 2N3904", "VAF=50 IKF=40m IKR=1m PMAX=2"},
    {COMP_PNP_BJT, "Q1 @1 @2 @3 2N3906", "VAF=50 IKF=40m IKR=1m PMAX=2"},
    {COMP_NPN_BJT, "Q1 @1 @2 @3 NPN", "VAF=50 PMAX=2"},
    {COMP_NPN_BJT, "Q1 @1 @2 @3 EM_NPN", "IKF=5m"},
    {COMP_NPN_BJT, "Q1 @1 @2 @3 GP_NPN", "IS=1f BF=200 RB=100 EG=1.2 XTI=2 TNOM=50"},
    {COMP_NPN_DARLINGTON, "Q1 @1 @2 @3 NPN_DARLINGTON", "BF=20k IS=1f NF=1.1 BR=3 NR=1.1 VAF=80 VAR=20 IKF=.5 IKR=.1 "
        "ISE=1f NE=1.7 ISC=1f NC=1.8 CJE=5p VJE=.8 MJE=.4 CJC=5p VJC=.8 MJC=.4 TF=1n XTF=2 VTF=4 ITF=.1 TR=50n EG=1.1 "
        "XTI=2 XTB=1 TNOM=50 PMAX=1"},
    {COMP_PNP_DARLINGTON, "Q1 @1 @2 @3 PNP_DARLINGTON", "BF=20k VAF=80 PMAX=1"},
    {COMP_NPN_DARLINGTON, "Q1 @1 @2 @3 MPSA14", "PMAX=1"},
    {COMP_PNP_DARLINGTON, "Q1 @1 @2 @3 MMBTA64", "PMAX=1"},
    {COMP_NJFET, "J1 @1 @2 @3 NJF", "IDSS=5m VP=-3 LAMBDA=.02"},
    {COMP_PJFET, "J1 @1 @2 @3 PJF", "IDSS=5m VP=3 LAMBDA=.02"},
    {COMP_NMOS, "M1 @1 @2 @3 NMOS", "W=90u L=2u CDS=30p VTO=1.5 KP=50u LAMBDA=.02 TOX=20n"},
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
    {COMP_OPAMP, "X1 @1 @2 @3 REAL_OPAMP CCOMP=200p VOS=1m ISLEW=10u TRECLO=2u ROUT=75 TRECHI=1u", ""},
    {COMP_OPAMP, "X1 @1 @2 @3 LM741", "VOS=-1.5m IBIAS=100n SR=.6 RTH=150"},
    {COMP_OTA, "X1 @1 @2 @3 @4 OTA", "VCC=12 VEE=-5"},
    {COMP_PLL, "X1 @1 @2 @3 @4 PLL", "FMIN=1k FMAX=40k VDD=3.3 FN=200 ZETA=1"},
    {COMP_VCO, "X1 @1 @2 @3 VCO 1k 500", ""},
    {COMP_555_TIMER, "X1 @1 @2 @3 @4 @5 TIMER_555", ""},
    {COMP_CRYSTAL, "X1 @1 @2 CRYSTAL 40 12m 20f 5p", ""},
    {COMP_TRANSFORMER, "X1 @1 @2 @3 @4 TRANSFORMER 10", ""},
    {COMP_TRANSFORMER, "X1 @1 @2 @3 @4 TRANSFORMER 10 LP=1m ISAT=1", "LLK=10u RP=.1 RS=.2 RCORE=5k MU=200"},
    {COMP_TRANSFORMER, "X1 @1 @2 @3 @4 ZD2024-AE", "LP=50u LLK=1u RP=.1 RS=.2 RCORE=5k ISAT=2 MU=200"},
    {COMP_TRANSFORMER_CT, "X1 @1 @2 @3 @4 @5 TRANSFORMER_CT 10", ""},
    {COMP_TRANSFORMER_CT, "X1 @1 @2 @3 @4 @5 TRANSFORMER_CT 10", "LP=1m"},
    {COMP_TRANSFORMER_CT, "X1 @1 @2 @3 @4 @5 TRANSFORMER_CT 10 LP=1m", "ISAT=1"},
    {COMP_TRANSFORMER_CT, "X1 @1 @2 @3 @4 @5 TRANSFORMER_CT 10 LP=1m ISAT=1", "LLK=10u RP=.1 RS=.2 RCORE=5k MU=200"},
    {COMP_XOR_GATE, "X1 @1 @2 @3 XOR_GATE 3.3", ""},
    {COMP_SHIFT_REG, "X1 @1 @2 @3 @4 SHIFT2 3.3", ""},
    {COMP_ANALOG_SWITCH, "X1 @1 @2 @3 ANALOG_SWITCH", "VON=.6 VOFF=.4 RON=2 ROFF=1T ATZERO=1"},
    {COMP_ANALOG_SWITCH, "X1 @1 @2 @3 NPN_SWITCH", ""},
    {COMP_ANALOG_SWITCH, "X1 @1 @2 @3 PUMP_SWITCH", ""},
    {COMP_ANALOG_SWITCH, "X1 @1 @2 @3 LOGIC_POWER_SWITCH", ""},
    {COMP_ANALOG_SWITCH, "X1 @1 @2 0 OPEN_DRAIN_DRIVER", ""},
    {COMP_ANALOG_SWITCH, "X1 @1 @2 @3 0 IDEAL_SWITCH", ""},
    {COMP_ANALOG_SWITCH, "X1 @1 @2 @3 0 PWM_DRIVEN_SWITCH", ""},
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
    {COMP_BCD_DECODER, "X1 @1 @2 @3 @4 @5 @6 @7 @1 @2 @3 @4 BCD_DECODER", "HIGH=1 HEX=1"},
    {COMP_LOGIC_CELL, "U1 @1 @2 @3 @4 @5 NAND", "TR=27n TF=19n VOUT=1"},
};

/* The ways a line gets in. A file with a .param in it goes through the reader of SPICE files. */
typedef struct {
    const char *name;
    bool param, called;         /* in such a file, and in a subcircuit of it */
    bool clash;                 /* its parameters have the names of the parts and the settings in the line */
    bool spaced;                /* a name and its value stand apart with no = */
    bool odd;                   /* the nets have the names of parts */
    bool first;                 /* it is the first line of the file, where SPICE has a title */
} NetWay;
static const NetWay NET_WAY[] = {
    {"on its own"},
    {"on nets with the names of parts", .odd = true},
    {"with no =", .spaced = true},
    {"in a file with a .param", .param = true},
    {"in such a file on nets with the names of parts", .param = true, .odd = true},
    {"in such a file with no =", .param = true, .spaced = true},
    {"in a file whose parameters have the names of its words", .param = true, .clash = true},
    {"in the first line of such a file", .param = true, .first = true},
    {"in a subcircuit", .param = true, .called = true},
    {"in a subcircuit with no =", .param = true, .called = true, .spaced = true},
    {"in a subcircuit, with parameters that have the names of its words", .param = true, .called = true, .clash = true},
};
enum { NET_WAYS = sizeof NET_WAY / sizeof *NET_WAY };
/* Each stands where no part of that name could end its nets. */
static const char *const NET_ODD[] = {"LM741", "NPN", "UJT", "NMOS", "DIODE", "REAL_OPAMP", "SCR"};

/* The part that `line` and the pairs in `set` place, in a circuit to be freed */
static Component *net_part(const char *line, const char *set, const NetWay *way, Circuit **into, char *err, size_t size) {
    char deck[2400], row[700], more[700] = "";
    size_t n = 0;
    int nets = 0;
    for (const char *s = line; *s && n + 16 < sizeof row; s++) {
        if (*s != '@') { row[n++] = *s; continue; }
        int k = *++s - '0';
        if (k > nets) nets = k;
        n += way->odd ? (size_t)snprintf(row + n, sizeof row - n, "%s", NET_ODD[k - 1])
                      : (size_t)snprintf(row + n, sizeof row - n, way->called ? "%d" : "n%d", k);
    }
    snprintf(row + n, sizeof row - n, " %s", set);
    if (way->clash) {
        char all[700];
        snprintf(all, sizeof all, "%s %s", line, set);
        for (char *w = strtok(all + strcspn(all, " "), " =()"); w; w = strtok(NULL, " =()")) {
            char one[60];
            snprintf(one, sizeof one, ".param %s=7\n", w);
            if (isalpha((unsigned char)*w) && !strstr(more, one)) strncat(more, one, sizeof more - strlen(more) - 1);
        }
    }
    if (way->spaced) for (char *s = row; *s; s++) if (*s == '=') *s = ' ';
    if (way->first) row[1] = 'a';
    if (way->called) {
        char inside[40] = "", outside[60] = "";
        for (int k = 1; k <= nets; k++) {
            size_t a = strlen(inside), b = strlen(outside);
            snprintf(inside + a, sizeof inside - a, " %d", k);
            snprintf(outside + b, sizeof outside - b, " n%d", k);
        }
        snprintf(deck, sizeof deck, "* t\n%s.subckt box%s\n%s\n.ends\nX9%s box\n.end\n", more, inside, row, outside);
    } else if (way->first) snprintf(deck, sizeof deck, "%s\nR99 n1 n2 1k\n.param unused=1\n.end\n", row);
    else if (way->param) snprintf(deck, sizeof deck, "* t\n.param unused=1\n%s%s\n.end\n", more, row);
    else snprintf(deck, sizeof deck, "%s\n", row);
    Circuit *c = *into = circuit_create();
    err[0] = 0;
    if (!c || netlist_build(c, deck, err, size) < 1 || strstr(err, "skipped") || strstr(err, "not known") || strstr(err, "Left out"))
        return NULL;
    Component *found = NULL;
    for (int k = 0; k < c->num_components; k++) {
        if (c->components[k]->type == COMP_GROUND || !strcmp(c->components[k]->label, "R99")) continue;
        if (found) { snprintf(err, size, "it is more than one part"); return NULL; }
        found = c->components[k];
    }
    if (!found) snprintf(err, size, "it is no part");
    return found;
}

/* Where two settings differ, in bytes, or -1. A number may lose its last digit on the way through text. What is no
   number, as a switch, is compared bit for bit but for a named part, whose record is written whole, so that what lies
   between its members is anything, and for a delay line, which keeps the address of its samples there. */
static int net_differs(const Component *p, const Component *q, double *was, double *is) {
    for (size_t at = 0; at + sizeof *was <= sizeof p->props; at += sizeof *was) {
        memcpy(was, (const char *)&p->props + at, sizeof *was);
        memcpy(is, (const char *)&q->props + at, sizeof *is);
        bool number = fabs(*was) > 1e-300 || fabs(*is) > 1e-300;
        if (memcmp(was, is, sizeof *was) && (number ? !(fabs(*was - *is) <= 1e-12 * fabs(*was))
                                                    : !p->part[0] && p->type != COMP_DELAY_LINE)) return (int)at;
    }
    return -1;
}

static bool net_same(const Circuit *a, const Component *p, const Circuit *b, const Component *q, bool odd, char *why, size_t size) {
    if (p->type != q->type) { snprintf(why, size, "it is another part, %s", component_type_key(q->type)); return false; }
    for (int k = 0; k < p->num_terminals; k++) {
        const Node *x = circuit_get_node((Circuit *)a, p->node_ids[k]), *y = circuit_get_node((Circuit *)b, q->node_ids[k]);
        const char *want = !x ? "nothing" : odd && x->name[0] == 'n' ? NET_ODD[x->name[1] - '1'] : x->name;
        if (!x || !y || _stricmp(want, y->name)) {
            snprintf(why, size, "its pin %d is on %s and not on %s", k + 1, y ? y->name : "nothing", want);
            return false;
        }
    }
    double was, is;
    int at = net_differs(p, q, &was, &is);
    if (at >= 0) snprintf(why, size, "a setting at byte %d is %g and not %g", at, is, was);
    return at < 0;
}

/* What is refused, and what is said about it */
static const struct { const char *line, *says, *there; } NET_REFUSED[] = {     /* there: in a SPICE file, if not the same */
    {"X1 b2 e b1 UJT ETA=2", "X1, ETA goes from 0.05 to 0.95"},
    {"X1 b2 e b1 UJT ETA=lots", "X1, ETA has no value"},
    {"X1 b2 e b1 UJT ETA=.6 ETA=.7", "X1, ETA is there twice"},
    {"X1 b2 e b1 UJT BETA=3", "X1, it has no setting BETA"},
    {"X1 p m o b OTA VCC=5 VEE=5", "X1, VCC has to be above VEE"},
    {"X1 i f o l PLL FMIN=20k FMAX=10k", "X1, FMAX has to be above FMIN"},
    {"X1 i f o l PLL FN", "X1, FN has no value"},
    {"X1 p m o REAL_OPAMP VCC=-20", "X1, VCC has to be above VEE"},
    {"X1 p m o REAL_OPAMP 1MEG 1 GBW=2MEG", "X1, GBW is there twice"},
    {"X1 p m o REAL_OPAMP 100k SR=2", "X1, a slew rate has to follow its bandwidth"},
    {"X1 p m o REAL_OPAMP CMRR=0", "X1, CMRR goes from 1 to 300"},
    {"X1 p m o REAL_OPAMP VOS=nan", "X1, VOS has no value"},
    {"X1 p m o REAL_OPAMP VOS=1m RIN", "X1, RIN has no value"},
    {"X1 p m o REAL_OPAMP ROUT=1 ROUT=2", "X1, ROUT is there twice"},
    {"X1 p m o REAL_OPAMP ISLEW=10u", "X1, ISLEW and CCOMP go together"},
    {"X1 p m o REAL_OPAMP TRECHI=1u", "X1, TRECHI and TRECLO go together"},
    {"X1 p m o REAL_OPAMP RTH=150", "X1, it has no setting RTH"},
    {"X1 p m o LM741 GAIN=50k", "X1, it has no setting GAIN"},
    {"X1 p m o LM741 VOS=50m", "X1, VOS goes from -0.02 to 0.02"},
    {"X1 p m o TL072 VS=5", "X1, it has no setting VS"},
    {"X1 p m o OPAMP VOS=1m", "X1, nothing can follow OPAMP"},
    {"X1 c o m VCO 1k", "X1, VCO needs 2 numbers after it"},
    {"X1 a 0 b 0 TRANSFORMER", "X1, TRANSFORMER needs 1 number after it"},
    {"X1 a 0 b 0 TRANSFORMER 10 LLK=1u", "X1, it needs LP, the inductance of its primary"},
    {"X1 a 0 b c d TRANSFORMER_CT 10 LP=1m MU=50", "X1, MU does nothing without ISAT"},
    {"X1 a 0 b 0 TRANSFORMER 10 LP=1m ISAT=1 MU=1", "X1, MU goes from 2 to"},
    {"X1 a 0 b 0 TRANSFORMER 10 LP=1m K=.99", "X1, it has no setting K"},
    {"X1 a 0 b 0 ZD2024-AE 10", "X1, it has no setting 10"},
    {"V1 a 0 PULSE(0 1 0 1n 1n 1u -2)", "V1, its period cannot be negative"},
    {"I1 a 0 PULSE(0 1 0 1n 1n 1u -2)", "I1, its period cannot be negative"},
    {"X1 a g k SCR IH=0", "X1, IH has to be above 0"},
    {"X1 a b c ANALOG_SWITCH VON=1 VOFF=2", "X1, VOFF cannot be above VON"},
    {"X1 d c q n D_FLIPFLOP TPD=1n", "X1, it has no setting TPD"},
    {"Q1 c b e NPN_DARLINGTON RB=100", "Q1, it has no setting RB"},
    {"Q1 c b e NPN_DARLINGTON BF=-5", "Q1, BF cannot be negative"},
    {"X1 a b c d s0 s1 s2 s3 s4 s5 s6 BCD_DECODER HEX=2", "HIGH and HEX have to be 0 or 1"},
    {"Q1 c b e NPN_DARLINGTON TNOM=-273", "Q1, TNOM goes from -100 to 500"},
    {"Q1 c b e PNP_DARLINGTON PMAX=0", "Q1, no transistor has such values"},
    {"Q1 c b e MPSA14 BF", "Q1, BF has no value"},
    {"Q1 c b e 2N3904 RB=100", "Q1, it has no setting RB"},
    {"Q1 c b e EM_NPN IKF=1 IKF=2", "Q1, IKF is there twice"},
    {"D1 a k DIODE TNOM=-273", "D1, TNOM goes from -100 to 500"},
    {"D1 a k DIODE IS=1n IS=2n", "D1, IS is there twice"},
    {"D1 a k ZENER VZ=5", "D1, it has no setting VZ"},
    {"M1 d g s NMOS FOO=2", "M1, it has no setting FOO"},
    {"M1 d g s PMOS W", "M1, W has no value"},
    {"M1 d g s b NMOS_10M", "M1, the body of NMOS_10M is its source", "the separate body of M1"},
    {"J1 d g s NJF IDSS=1m IDSS=2m", "J1, IDSS is there twice"},
    {"J1 d g s NJF VGS=1", "J1, it has no setting VGS"},
};

/* What stands in the first line of a SPICE file is a title, even with the name of a part where a part has it. */
static const char *const NET_TITLES[] = {
    "Quick look at the NPN", "Diode clipper with 1N4148", "Xenon lamp with an SCR", "Meter for a small NMOS", "Junction FET used as NJF",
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
        const Component *p = net_part(NET_PLACED[i].line, NET_PLACED[i].set, NET_WAY, &c, err, sizeof err);
        Component *placed = component_create(NET_PLACED[i].type, 0, 0);
        double was, is;
        int at = p && placed ? net_differs(placed, p, &was, &is) : 0;
        ++*total;
        if (at >= 0) {
            fails++;
            printf("FAIL netlist part: %s %s is not the %s of the palette, from byte %d\n", NET_PLACED[i].line, NET_PLACED[i].set,
                   component_get_info(NET_PLACED[i].type)->name, at);
        }
        component_free(placed);
        circuit_free(c);
    }
    for (size_t i = 0; i < sizeof NET_PARTS / sizeof *NET_PARTS; i++) {
        const NetPart *row = &NET_PARTS[i];
        Circuit *plain = NULL, *bare = NULL;
        const Component *p = net_part(row->line, row->set, NET_WAY, &plain, err, sizeof err);
        bool ok = p && p->type == row->type;
        ++*total;
        if (!ok) {
            fails++;
            printf("FAIL netlist part: %s %s: %s\n", row->line, row->set, p ? component_type_key(p->type) : err);
        }
        for (int way = 1; ok && way < NET_WAYS; way++) {
            Circuit *other = NULL;
            const Component *q = net_part(row->line, row->set, &NET_WAY[way], &other, err, sizeof err);
            ++*total;
            if (!q || (q->type != row->there && !net_same(plain, p, other, q, NET_WAY[way].odd, why, sizeof why))) {
                fails++;
                printf("FAIL netlist part %s: %s %s: %s\n", NET_WAY[way].name, row->line, row->set, q ? why : err);
            }
            circuit_free(other);
        }
        /* each setting on its own */
        const Component *without = ok ? net_part(row->line, "", NET_WAY, &bare, err, sizeof err) : NULL;
        for (const char *s = row->set; without && *s;) {
            char one[60];
            size_t n = strcspn(s, " ");
            snprintf(one, sizeof one, "%.*s", (int)n, s);
            Circuit *other = NULL;
            const Component *q = net_part(row->line, one, NET_WAY, &other, err, sizeof err);
            double was, is;
            ++*total;
            if (!q || net_differs(without, q, &was, &is) < 0) {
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
    for (size_t i = 0; i < 2 * (sizeof NET_REFUSED / sizeof *NET_REFUSED); i++) {
        const char *line = NET_REFUSED[i / 2].line;
        const char *says = i & 1 && NET_REFUSED[i / 2].there ? NET_REFUSED[i / 2].there : NET_REFUSED[i / 2].says;
        char deck[200];
        snprintf(deck, sizeof deck, i & 1 ? "* t\n.param unused=1\n%s\n.end\n" : "%s\n", line);
        Circuit *c = circuit_create();
        err[0] = 0;
        int placed = c ? netlist_build(c, deck, err, sizeof err) : 0;
        ++*total;
        if ((placed > 0 && !strstr(says, "separate body")) || !strstr(err, says)) {
            fails++;
            printf("FAIL netlist refusal%s: %s: \"%s\" does not say \"%s\"\n", i & 1 ? " in a file with a .param" : "", line, err, says);
        }
        circuit_free(c);
    }
    for (size_t i = 0; i < sizeof NET_TITLES / sizeof *NET_TITLES; i++) {
        char deck[200];
        snprintf(deck, sizeof deck, "%s\n.param r=1k\nV1 a 0 1\nR1 a 0 {r}\n.end\n", NET_TITLES[i]);
        Circuit *c = circuit_create();
        int parts = 0;
        if (c) netlist_build(c, deck, err, sizeof err);
        for (int k = 0; c && k < c->num_components; k++) parts += c->components[k]->type != COMP_GROUND;
        ++*total;
        if (parts != 2) {
            fails++;
            printf("FAIL netlist title: \"%s\" is taken for a part\n", NET_TITLES[i]);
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
    printf("%s netlist parts: %u lines, each %d ways and setting by setting\n", fails ? "FAIL" : " OK ",
           (unsigned)(sizeof NET_PARTS / sizeof *NET_PARTS), NET_WAYS);
    return fails;
}
