/**
 * Circuit Playground - our own BSIM4, written from the published manual (BSIM4v4.7 MOSFET Model User's Manual) and
 * checked against numbers. The names of the quantities are the manual's, and the numbers in brackets its equations,
 * so the two can be read side by side. Every number carries its slopes by the three terminal voltages (num.h).
 */
#include "bsim4_part.h"
#include "num.h"

#include <ctype.h>
#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EPS_0 8.85418e-12
#define EPS_SI 1.03594e-10
#define ELECTRON 1.60219e-19        /* the value cards are fitted with, but for the gate's depletion, which has today's */
#define ELECTRON_SI 1.602176634e-19
#define BOLTZMANN 8.617087e-5       /* V/K */
#define FARTHEST 34.0               /* exponents are held between minus this and this */
#define DEEPEST 100.0               /* and those of the gate: far below threshold next to nothing flows, but not 0 / 0 */
#define GMIN 1e-12                  /* across each junction, in S */
#define UNSET DBL_MAX

/* ---- the card ----
   B(name, value): may differ from bin to bin, so LNAME, WNAME and PNAME say how it goes with 1/L, 1/W and 1/(L W).
   V(name, value): one value for every size. */
#define BSIM4_VALUES(B, V) \
    V(TYPE, 1) V(VERSION, 4.8) V(BINUNIT, 1) V(MOBMOD, 0) V(RDSMOD, 0) V(TEMPMOD, 0) V(MTRLMOD, 0) V(TNOM, 27) \
    V(W, 5e-6) V(L, 5e-6) V(NF, 1) V(DTEMP, 0) V(DELVTO, 0) V(MULU0, 1) \
    V(EPSROX, 3.9) V(TOXE, UNSET) V(TOXP, UNSET) V(TOXM, UNSET) V(DTOX, 0) B(XJ, 1.5e-7) V(GAMMA1, UNSET) V(GAMMA2, UNSET) \
    B(NDEP, UNSET) B(NSUB, 6e16) B(NGATE, 0) B(NSD, 1e20) V(VBX, UNSET) B(XT, 1.55e-7) \
    B(VTH0, UNSET) B(VFB, UNSET) B(PHIN, 0) V(ADOS, 1) V(BDOS, 1) B(K1, UNSET) B(K2, UNSET) B(K3, 80) B(K3B, 0) \
    B(W0, 2.5e-6) B(LPE0, 1.74e-7) B(LPEB, 0) B(VBM, -3) B(DVT0, 2.2) B(DVT1, .53) B(DVT2, -.032) \
    B(DVTP0, 0) B(DVTP1, 0) B(DVTP2, 0) B(DVTP3, 0) B(DVTP4, 0) B(DVTP5, 0) \
    B(DVT0W, 0) B(DVT1W, 5.3e6) B(DVT2W, -.032) B(U0, UNSET) B(UA, UNSET) B(UB, 1e-19) B(UC, UNSET) B(UD, 0) \
    B(UCS, UNSET) B(UP, 0) B(LP, 1e-8) B(EU, UNSET) B(VSAT, 8e4) B(A0, 1) B(AGS, 0) B(B0, 0) B(B1, 0) B(KETA, -.047) \
    B(A1, 0) B(A2, 1) V(WINT, 0) V(LINT, 0) B(DWG, 0) B(DWB, 0) B(VOFF, -.08) V(VOFFL, 0) B(MINV, 0) B(NFACTOR, 1) \
    B(ETA0, .08) B(ETAB, -.07) B(DSUB, UNSET) B(CIT, 0) B(CDSC, 2.4e-4) B(CDSCB, 0) B(CDSCD, 0) B(PCLM, 1.3) \
    B(PDIBLC1, .39) B(PDIBLC2, .0086) B(PDIBLCB, 0) B(DROUT, .56) B(PSCBE1, 4.24e8) B(PSCBE2, 1e-5) B(PVAG, 0) \
    B(DELTA, .01) B(FPROUT, 0) B(PDITS, 0) V(PDITSL, 0) B(PDITSD, 0) B(LAMBDA, 0) B(VTL, UNSET) V(LC, 5e-9) B(XN, 3) \
    B(RDSW, 200) V(RDSWMIN, 0) B(PRWG, 1) B(PRWB, 0) B(WR, 1) \
    B(KT1, -.11) B(KT1L, 0) B(KT2, .022) B(UTE, -1.5) B(UCSTE, -4.775e-3) B(UA1, UNSET) B(UB1, UNSET) B(UC1, UNSET) \
    B(UD1, 0) B(AT, 3.3e4) B(PRT, 0) B(TVOFF, 0) B(TNFACTOR, 0) B(TETA0, 0) \
    V(DIOMOD, 1) V(GEOMOD, 0) V(PERMOD, 1) V(MIN, 0) V(DMCG, 0) V(DMCI, UNSET) V(DMDG, 0) V(DMCGT, 0) V(JTWEFF, 0) \
    V(TCJ, 0) V(TCJSW, 0) V(TCJSWG, 0) V(TPB, 0) V(TPBSW, 0) V(TPBSWG, 0) \
    V(IGCMOD, 0) V(IGBMOD, 0) V(TOXREF, 3e-9) V(TVFBSDOFF, 0) B(VFBSDOFF, 0) B(NTOX, 1) B(POXEDGE, 1) B(PIGCD, UNSET) B(NIGC, 1) \
    B(AIGBACC, 1.36e-2) B(BIGBACC, 1.71e-3) B(CIGBACC, .075) B(NIGBACC, 1) \
    B(AIGBINV, 1.11e-2) B(BIGBINV, 9.49e-4) B(CIGBINV, .006) B(EIGBINV, 1.1) B(NIGBINV, 3) \
    B(AIGC, UNSET) B(BIGC, UNSET) B(CIGC, UNSET) B(AIGSD, UNSET) B(BIGSD, UNSET) B(CIGSD, UNSET) \
    B(ALPHA0, 0) B(ALPHA1, 0) B(BETA0, 0) V(GIDLMOD, 0) \
    B(AGIDL, 0) B(BGIDL, 2.3e9) B(CGIDL, .5) B(EGIDL, .8) B(RGIDL, 1) B(KGIDL, 0) B(FGIDL, 0) \
    B(AGISL, UNSET) B(BGISL, UNSET) B(CGISL, UNSET) B(EGISL, UNSET) B(RGISL, UNSET) B(KGISL, UNSET) B(FGISL, UNSET) \
    B(AIGS, UNSET) B(BIGS, UNSET) B(CIGS, UNSET) B(DLCIG, UNSET) B(AIGD, UNSET) B(BIGD, UNSET) B(CIGD, UNSET) B(DLCIGD, UNSET) \
    V(CAPMOD, 2) V(CVCHARGEMOD, 0) V(XPART, 0) V(CGSO, UNSET) V(CGDO, UNSET) V(CGBO, UNSET) B(CGSL, 0) B(CGDL, 0) \
    B(CKAPPAS, .6) B(CKAPPAD, UNSET) B(CF, UNSET) B(CLC, 1e-7) B(CLE, .6) B(VFBCV, -1) B(ACDE, 1) B(MOIN, 15) \
    B(NOFF, 1) B(VOFFCV, 0) V(VOFFCVL, 0) B(TVOFFCV, 0) B(MINVCV, 0) \
    B(RDW, 100) V(RDWMIN, 0) B(RSW, 100) V(RSWMIN, 0) V(RSH, 0) V(RGEOMOD, 0) \
    V(RGATEMOD, 0) V(RSHG, .1) V(XGW, 0) V(XGL, 0) V(NGCON, 1) B(XRCRG1, 12) B(XRCRG2, 1) V(TRNQSMOD, 0) V(ACNQSMOD, 0) \
    V(RBODYMOD, 0) V(GBMIN, 1e-12) V(RBPB, 50) V(RBPD, 50) V(RBPS, 50) V(RBDB, 50) V(RBSB, 50) \
    V(RBPS0, UNSET) V(RBPSL, 0) V(RBPSW, 0) V(RBPSNF, 0) V(RBPD0, UNSET) V(RBPDL, 0) V(RBPDW, 0) V(RBPDNF, 0) \
    V(RBPBX0, 100) V(RBPBXL, 0) V(RBPBXW, 0) V(RBPBXNF, 0) V(RBPBY0, 100) V(RBPBYL, 0) V(RBPBYW, 0) V(RBPBYNF, 0) \
    V(RBSBX0, UNSET) V(RBSBY0, UNSET) V(RBDBX0, UNSET) V(RBDBY0, UNSET) V(RBSDBXL, 0) V(RBSDBXW, 0) V(RBSDBXNF, 0) \
    V(RBSDBYL, 0) V(RBSDBYW, 0) V(RBSDBYNF, 0) \
    V(SA, 0) V(SB, 0) V(SD, 0) V(SAREF, 1e-6) V(SBREF, 1e-6) V(WLOD, 0) V(KVSAT, 0) V(TKU0, 0) \
    V(KU0, 0) V(LKU0, 0) V(WKU0, 0) V(PKU0, 0) V(LLODKU0, 0) V(WLODKU0, 0) \
    V(KVTH0, 0) V(LKVTH0, 0) V(WKVTH0, 0) V(PKVTH0, 0) V(LLODVTH, 0) V(WLODVTH, 0) V(STK2, 0) V(LODK2, 1) V(STETA0, 0) V(LODETA0, 1) \
    V(WPEMOD, 0) V(SC, 0) V(SCA, UNSET) V(SCB, UNSET) V(SCC, UNSET) V(SCREF, 1e-6) V(WEB, 0) V(WEC, 0) \
    B(KVTH0WE, 0) B(K2WE, 0) B(KU0WE, 0) \
    V(XL, 0) V(XW, 0) V(DWJ, UNSET) V(DWC, UNSET) V(DLC, UNSET) \
    V(LL, 0) V(LW, 0) V(LWL, 0) V(LLN, 1) V(LWN, 1) V(WL, 0) V(WW, 0) V(WWL, 0) V(WLN, 1) V(WWN, 1) \
    V(LLC, UNSET) V(LWC, UNSET) V(LWLC, UNSET) V(WLC, UNSET) V(WWC, UNSET) V(WWLC, UNSET)

typedef struct {
#define B(name, value) double name, L##name, W##name, P##name;
#define V(name, value) double name;
    BSIM4_VALUES(B, V)
#undef B
#undef V
} Card;

/* The same, in the order of Card */
static const struct { const char *name; double value; bool bins; } values[] = {
#define B(name, value) {#name, value, true},
#define V(name, value) {#name, value, false},
    BSIM4_VALUES(B, V)
#undef B
#undef V
};
enum { VALUES = sizeof values / sizeof *values };

/* A junction has three parts: its bottom, its edge along the isolation and its edge under the gate. The values of the
   two junctions go by two names each. The source's come first. */
enum { BOTTOM, EDGE, GATE, PARTS };

typedef struct {
    double js[PARTS], cj[PARTS], mj[PARTS], pb[PARTS], jt[PARTS], njt[PARTS], xt[PARTS], vt[PARTS], tnj[PARTS];
    double nj, xti, bv, xjbv, forward, reverse, area, around, squares;
} Side;

/* The same, in the order of Side. `like` is the source's value that stands in for one left out, or -1. */
static const struct { const char *name[2]; double value; int like; } side_values[] = {
    {{"JSS", "JSD"}, 1e-4, -1}, {{"JSWS", "JSWD"}, 0, -1}, {{"JSWGS", "JSWGD"}, 0, -1},
    {{"CJS", "CJD"}, 5e-4, -1}, {{"CJSWS", "CJSWD"}, 5e-10, -1}, {{"CJSWGS", "CJSWGD"}, 0, 4},
    {{"MJS", "MJD"}, .5, -1}, {{"MJSWS", "MJSWD"}, .33, -1}, {{"MJSWGS", "MJSWGD"}, 0, 7},
    {{"PBS", "PBD"}, 1, -1}, {{"PBSWS", "PBSWD"}, 1, -1}, {{"PBSWGS", "PBSWGD"}, 0, 10},
    {{"JTSS", "JTSD"}, 0, -1}, {{"JTSSWS", "JTSSWD"}, 0, -1}, {{"JTSSWGS", "JTSSWGD"}, 0, -1},
    {{"NJTS", "NJTSD"}, 20, -1}, {{"NJTSSW", "NJTSSWD"}, 20, -1}, {{"NJTSSWG", "NJTSSWGD"}, 20, -1},
    {{"XTSS", "XTSD"}, .02, -1}, {{"XTSSWS", "XTSSWD"}, .02, -1}, {{"XTSSWGS", "XTSSWGD"}, .02, -1},
    {{"VTSS", "VTSD"}, 10, -1}, {{"VTSSWS", "VTSSWD"}, 10, -1}, {{"VTSSWGS", "VTSSWGD"}, 10, -1},
    {{"TNJTS", "TNJTSD"}, 0, -1}, {{"TNJTSSW", "TNJTSSWD"}, 0, -1}, {{"TNJTSSWG", "TNJTSSWGD"}, 0, -1},
    {{"NJS", "NJD"}, 1, -1}, {{"XTIS", "XTID"}, 3, -1}, {{"BVS", "BVD"}, 10, -1}, {{"XJBVS", "XJBVD"}, 1, -1},
    {{"IJTHSFWD", "IJTHDFWD"}, .1, -1}, {{"IJTHSREV", "IJTHDREV"}, .1, -1},
    {{"AS", "AD"}, UNSET, -1}, {{"PS", "PD"}, UNSET, -1}, {{"NRS", "NRD"}, UNSET, -1}};
enum { SIDE_VALUES = sizeof side_values / sizeof *side_values };
_Static_assert(sizeof(Side) == SIDE_VALUES * sizeof(double), "a name for every value of a junction");

static bool same_word(const char *a, const char *b) {
    for (; *a && toupper((unsigned char)*a) == toupper((unsigned char)*b); a++, b++) ;
    return toupper((unsigned char)*a) == toupper((unsigned char)*b);
}

/* Where a name is kept. One that is a parameter's own goes before one that is L, W or P and another's. */
static double *find(Card *card, Side side[2], const char *name) {
    for (int i = 0; i < SIDE_VALUES; i++) for (int k = 0; k < 2; k++) if (same_word(side_values[i].name[k], name)) return (double *)&side[k] + i;
    static const char *const other[][2] = {{"VTHO", "VTH0"}, {"DELVT0", "DELVTO"}};
    for (size_t i = 0; i < sizeof other / sizeof *other; i++) if (same_word(other[i][0], name)) name = other[i][1];
    double *at = (double *)card;
    for (int i = 0; i < VALUES; at += values[i++].bins ? 4 : 1) if (same_word(values[i].name, name)) return at;
    int part = toupper((unsigned char)*name) == 'L' ? 1 : toupper((unsigned char)*name) == 'W' ? 2 : toupper((unsigned char)*name) == 'P' ? 3 : 0;
    at = (double *)card;
    if (part) for (int i = 0; i < VALUES; at += values[i++].bins ? 4 : 1)
        if (values[i].bins && same_word(values[i].name, name + 1)) return at + part;
    return NULL;
}

/* Names a card may give that say nothing about currents and charges: noise, the sizes a card is for and the volts it
   stands, and what only MTRLMOD=1 asks for */
static bool unused(const char *name) {
    static const char *const names[] = {"LEVEL", "PARAMCHK", "OFF", "IC", "AF", "EF", "EM", "KF", "NOIA", "NOIB", "NOIC", "NTNOI", "RNOIA",
        "RNOIB", "RNOIC", "TNOIA", "TNOIB", "TNOIC", "FNOIMOD", "TNOIMOD", "LINTNOI", "LMIN", "LMAX", "WMIN", "WMAX", "WNFLAG", "VGS_MAX",
        "VGD_MAX", "VGB_MAX", "VDS_MAX", "VBS_MAX", "VBD_MAX", "VGSR_MAX", "VGDR_MAX", "VGBR_MAX", "VBSR_MAX", "VBDR_MAX", "BG0SUB", "EASUB", "EOT", "EPSRSUB",
        "EPSRGATE", "PHIG", "NI0SUB", "TBGASUB", "TBGBSUB", "LEFFEOT", "WEFFEOT", "TEMPEOT", "VDDEOT", "MTRLCOMPATMOD"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (same_word(names[i], name)) return true;
    return false;
}

static void defaults(Card *card, Side side[2]) {
    double *at = (double *)side;
    for (int i = 0; i < 2 * SIDE_VALUES; i++) at[i] = UNSET;
    at = (double *)card;
    for (int i = 0; i < VALUES; i++) {
        *at++ = values[i].value;
        if (values[i].bins) for (int k = 0; k < 3; k++) *at++ = 0;
    }
}

/* The values for one size: what each is for a large transistor, and what its bin adds */
static void bin(Card *card, double per_l, double per_w) {
    double *at = (double *)card;
    for (int i = 0; i < VALUES; at += values[i++].bins ? 4 : 1)
        if (values[i].bins && *at != UNSET) *at += at[1] * per_l + at[2] * per_w + at[3] * per_l * per_w;
}

static double or_else(double value, double otherwise) { return value == UNSET ? otherwise : value; }

static double narrowing(double w, double l, double base, double byl, double nl, double byw, double nw, double both) {
    double tl = pow(l, nl), tw = pow(w, nw);
    return base + byl / tl + byw / tw + both / (tl * tw);
}

/* ---- the junctions: a current and a charge by the one voltage across them ---- */

static double band_gap(double kelvin) { return 1.16 - 7.02e-4 * kelvin * kelvin / (kelvin + 1108); }

/* What was left out: the source's own value or the one it goes by, and for the drain what the source has */
static void fill(Side side[2]) {
    double *s = (double *)&side[0], *d = (double *)&side[1];
    for (int i = 0; i < SIDE_VALUES; i++) {
        int like = side_values[i].like;
        if (side_values[i].value == UNSET) continue;            /* the layout, which is each end's own */
        if (s[i] == UNSET) s[i] = like >= 0 ? s[like] : side_values[i].value;
        if (d[i] == UNSET) d[i] = s[i];
    }
}

/* Area and edge of the two junctions, where the transistor does not say: from how its fingers lie (table 12.1). A
   diffusion between two gates serves both. One at the end is alone (isolated), half of one shared with a neighbour, or
   shared without a contact of its own (merged).
   `sheet` is the resistance from the contacts to the gates for 1 ohm per square, 0 for none (table 12.2). Current that
   crosses from a contact as wide as the finger meets length / width. From a contact at one point it spreads along the
   finger, as in a gate (12.1): width / (3 length). A merged end has its neighbour's contact, whatever is said of its
   own; an end said to have no contact without being merged is left out. */
static void lay_out(Side side[2], const Card *c, double wcj, double sheet[2]) {
    enum { ALONE, SHARED, MERGED, ONE_OF_EACH };
    enum { WIDE, POINT, NONE };
    static const int contacts[9][2] = {{NONE, NONE}, {WIDE, WIDE}, {WIDE, POINT}, {POINT, WIDE}, {POINT, POINT},
        {WIDE, NONE}, {POINT, NONE}, {NONE, WIDE}, {NONE, POINT}};
    static const int ends[11][2] = {{ALONE, ALONE}, {ALONE, SHARED}, {SHARED, ALONE}, {SHARED, SHARED}, {ALONE, MERGED},
        {SHARED, MERGED}, {MERGED, ALONE}, {MERGED, SHARED}, {MERGED, MERGED}, {ONE_OF_EACH, SHARED}, {SHARED, ONE_OF_EACH}};
    double dmci = or_else(c->DMCI, c->DMCG), shared = c->DMCG - c->DMCGT, merged = c->DMDG - c->DMCGT, alone = shared + dmci;
    int nf = (int)c->NF, kind = c->GEOMOD >= 0 && c->GEOMOD <= 10 ? (int)c->GEOMOD : 0;
    int contact = c->RGEOMOD >= 1 && c->RGEOMOD <= 8 ? (int)c->RGEOMOD : 0;
    for (int k = 0; k < 2; k++) {
        /* an even number of fingers has both ends on one side: the last two layouts say which, else MIN does */
        int outer = kind >= 9 ? kind - 9 : c->MIN != 0;
        int at_ends = nf % 2 ? 1 : k == outer ? 2 : 0, inside = (nf + 1 - at_ends) / 2;
        double around = inside * 4 * shared, area = inside * 2 * shared * wcj, across = c->DMCG / wcj, siemens = 0;
        if (inside && across > 0) siemens = 2 * inside / across;
        for (int e = 0; e < at_ends; e++) {
            int how = ends[kind][k];
            if (how == ONE_OF_EACH) how = e ? SHARED : ALONE;
            double reach = how == ALONE ? alone : how == SHARED ? shared : merged;
            around += 2 * reach + (how == ALONE ? wcj : 0);
            area += reach * wcj;
            int by = kind >= 9 ? WIDE : contacts[contact][k];
            double ohm = how == MERGED ? c->DMDG / wcj : by == WIDE ? across : by == NONE ? 0
                       : wcj / (3 * (how == ALONE ? c->DMCG + dmci : 2 * c->DMCG));
            if (ohm > 0 && isfinite(ohm)) siemens += 1 / ohm;
        }
        sheet[k] = contact && siemens > 0 ? 1 / siemens : 0;
        Side *s = &side[k];
        s->around = s->around == UNSET ? around : c->PERMOD == 0 ? s->around : s->around - wcj * c->NF;
        s->area = fmax(or_else(s->area, area), 0);
        s->around = fmax(s->around, 0);
    }
}

typedef struct { double i, g, q, c; } Branch;

typedef struct {
    double is, nvt, bv, xjbv;           /* xjbv: how much of its current breakdown has, 0 for none */
    double high, i_high, g_high;        /* from the voltage `high` up the current goes on straight, and so on below `low` */
    double low, i_low, g_low;
    double trap[PARTS], per_trap[PARTS], vt[PARTS];
    double cj[PARTS], pb[PARTS], mj[PARTS];
} Junction;

static double saturation(const Junction *j, double v, double *slope) {
    double e = exp(v / j->nvt), b = 0, still = 0;
    if (j->xjbv > 0) b = j->xjbv * exp(-(j->bv + v) / j->nvt), still = j->xjbv * exp(-j->bv / j->nvt);
    *slope = j->is * (e + b) / j->nvt;
    return j->is * (e - 1 + still - b);
}

/* The voltage at which a junction with breakdown carries i: is (e - 1 + still - still / e) = i, for e = exp(v / nvt) and
   still = xjbv exp(-bv / nvt), which is 0 to a computer from about 19 V up */
static double carries(const Junction *j, double i) {
    double still = j->xjbv * exp(-j->bv / j->nvt), half = (i / j->is + 1 - still) / 2, r = sqrt(half * half + still);
    return half > 0 ? j->nvt * log(half + r) : j->nvt * log(j->xjbv / (r - half)) - j->bv;
}

static void prepare_junction(Junction *j, const Side *s, const Card *c, double wcj, double kelvin) {
    double tnom = c->TNOM + 273.15, vt0 = BOLTZMANN * tnom, vt = BOLTZMANN * kelvin, warm = kelvin / tnom - 1, dt = kelvin - tnom;
    double size[PARTS] = {s->area, s->around, wcj * c->NF};
    const double tcj[PARTS] = {c->TCJ, c->TCJSW, c->TCJSWG}, tpb[PARTS] = {c->TPB, c->TPBSW, c->TPBSWG};
    double hot = exp((band_gap(tnom) / vt0 - band_gap(kelvin) / vt + s->xti * log(kelvin / tnom)) / s->nj);
    *j = (Junction){.nvt = s->nj * vt};
    for (int k = 0; k < PARTS; k++) {
        if (s->area > 0 || s->around > 0) j->is += size[k] * s->js[k] * hot;
        j->trap[k] = size[k] * s->jt[k] * exp(band_gap(tnom) / vt * s->xt[k] * warm);
        if (k == GATE) j->trap[k] *= sqrt(c->JTWEFF / wcj) + 1;
        j->per_trap[k] = 1 / (s->njt[k] * (1 + s->tnj[k] * warm) * vt0);
        j->vt[k] = s->vt[k];
        j->cj[k] = size[k] * s->cj[k] * fmax(1 + tcj[k] * dt, 0);
        j->pb[k] = fmax(s->pb[k] - tpb[k] * dt, .01);
        j->mj[k] = fmin(s->mj[k], .99);
    }
    int kind = (int)c->DIOMOD;
    j->bv = s->bv > 0 ? s->bv : 10;
    j->xjbv = kind == 1 ? 0 : fmax(s->xjbv, 0);
    j->high = 80 * j->nvt;
    j->low = -HUGE_VAL;
    if (j->is > 0) {
        if (kind != 0) j->high = fmin(j->high, carries(j, s->forward > 0 ? s->forward : .1));
        if (j->xjbv > 0) j->low = kind == 2 ? carries(j, -(s->reverse > 0 ? s->reverse : .1)) : -j->bv - 80 * j->nvt;
    }
    j->i_high = saturation(j, j->high, &j->g_high);
    if (isfinite(j->low)) j->i_low = saturation(j, j->low, &j->g_low);
}

static Branch junction(const Junction *j, double v) {
    Branch b = {0};
    if (j->is > 0) {
        if (v > j->high) b.i = j->i_high + (v - j->high) * (b.g = j->g_high);
        else if (v < j->low) b.i = j->i_low + (v - j->low) * (b.g = j->g_low);
        else b.i = saturation(j, v, &b.g);
    }
    b.i += GMIN * v;
    b.g += GMIN;
    double same = 0, ln = 0;
    for (int k = 0; k < PARTS; k++) {
        if (j->trap[k] > 0) {                                   /* carriers helped across by traps (11.11) */
            double room = fmax(j->vt[k] - v, 1e-3 * j->vt[k]), x = -v * j->per_trap[k] * j->vt[k] / room;
            double e = exp(fmin(x, FARTHEST)), grows = room > 1e-3 * j->vt[k] ? j->vt[k] / room : 1;
            b.i -= j->trap[k] * (e - 1);
            if (x < FARTHEST) b.g += j->trap[k] * e * j->per_trap[k] * j->vt[k] / room * grows;
        }
        double pb = j->pb[k], m = j->mj[k], cj = j->cj[k];
        if (cj <= 0) continue;
        if (v < 0) {                                            /* (11.14) and its integral */
            double r = 1 - v / pb;
            if (pb != same) ln = log(r), same = pb;             /* the three parts often share their potential */
            double at = exp(-m * ln);
            b.c += cj * at;
            b.q += cj * pb * (1 - r * at) / (1 - m);
        } else {
            b.c += cj * (1 + m * v / pb);
            b.q += cj * v * (1 + .5 * m * v / pb);
        }
    }
    return b;
}

/* ---- what depends on the card, the size and the temperature, and not on the voltages ---- */

typedef struct {
    Card c;
    Side side[2];                       /* source, drain */
    Junction junction[2];
    double sign, weff, wcj, leff, vtm, warm, coxe, coxp;
    double phi, sqrt_phi, xdep0, litl, vbi, cdep0, factor1, vbsc, long_body;
    double k1, k1ox, k2ox, vth0, vfb, above_flat, theta0, theta_rout, mstar, voff, thin, vth_still, uneven;
    double ua, ub, uc, ud, u0, ucs, vsat, rds0, rdsmin, nfactor, eta0, at_threshold, thermal, enter;
    double flat0, thin_oxide, thin_edge, vtg, flat_edge, flat_lead;        /* for what tunnels through the gate */
    double wcv, lcv, abulk_cv, debye, acde, mstar_cv, voff_cv;  /* for the charges */
    double fixed[2], cgbo;                                      /* overlap and fringe at source and drain, and to the body */
    double lead[2], lead0[2], leadmin[2], electrode, per_area;  /* ohm: diffusions, what the gate moves in them, the gate itself */
    double body[5];                                             /* S: between the nodes in the body, as in `through_body` */
} Fixed;

/* The nodes: the pins, the ends of the channel behind their leads, the gate behind its electrode and in the middle of
   it, and the body under the channel, the drain and the source */
enum { AT_D, AT_G, AT_S, AT_B, AT_DI, AT_SI, AT_GI, AT_GM, AT_BI, AT_DBI, AT_SBI, PLACES };
static const char *const places[PLACES] = {"d", "g", "s", "b", "di", "si", "gi", "gm", "bi", "dbi", "sbi"};
static const int through_body[5][2] = {{AT_BI, AT_B}, {AT_BI, AT_DBI}, {AT_BI, AT_SBI}, {AT_DBI, AT_B}, {AT_SBI, AT_B}};

struct Bsim4 {
    Fixed f;
    int nodes, at[PLACES], is[BSIM4_MOST];                      /* which node a place is, and the other way round */
    unsigned flows[BSIM4_MOST], holds[BSIM4_MOST];
    char note[400];
};

/* 1 / (2 cosh(x) - 2): how much the ends of a channel reach into it (2.25). In terms of exp(-x), so it cannot run over.
   At x = 0, where a card's DVT1, DSUB or DROUT is, it is very much and not endless. */
static Num ends(Num x) {
    Num e = expo(times(x, -1));
    return over(e, plus(square(less(1, e)), 3.4e-15));
}

static double ends_of(double x) { return ends(num(x)).v; }

/* Where a transistor lies in its chip bears on it: the trench around its diffusions presses on the channel (14.3) to
   (14.9), and a well's edge nearby scattered dopants into it (15.1). What both do to its values, for `l` by `w` drawn. */
typedef struct { double vth0, k2, eta0, u0, vsat; } Place;

static double pressed(const Card *c, double l, double w, double per_l, double by_l, double per_w, double by_w, double both) {
    double tl = pow(l + c->XL, by_l), tw = pow(w + c->XW + c->WLOD, by_w);
    return 1 + per_l / tl + per_w / tw + both / (tl * tw);
}

static Place placed(const Card *c, double l, double w, double warm) {
    Place p = {.u0 = 1, .vsat = 1};
    if (c->SA > 0 && c->SB > 0 && (c->NF == 1 || c->SD > 0)) {
        double near = 0, usual = 1 / (c->SAREF + .5 * l) + 1 / (c->SBREF + .5 * l);
        for (int k = 0; k < (int)c->NF; k++) near += 1 / (c->SA + .5 * l + k * (c->SD + l)) + 1 / (c->SB + .5 * l + k * (c->SD + l));
        near /= c->NF;
        double mobility = c->KU0 / (pressed(c, l, w, c->LKU0, c->LLODKU0, c->WKU0, c->WLODKU0, c->PKU0) * (1 + c->TKU0 * warm));
        double threshold = pressed(c, l, w, c->LKVTH0, c->LLODVTH, c->WKVTH0, c->WLODVTH, c->PKVTH0);
        p.u0 = (1 + mobility * near) / (1 + mobility * usual);
        p.vsat = (1 + c->KVSAT * mobility * near) / (1 + c->KVSAT * mobility * usual);
        p.vth0 = c->KVTH0 / threshold * (near - usual);
        p.k2 = c->STK2 / pow(threshold, c->LODK2) * (near - usual);
        p.eta0 = c->STETA0 / pow(threshold, c->LODETA0) * (near - usual);
    }
    if (c->WPEMOD == 1) {
        /* The dopants fall off with the distance x from the edge as (r / x)^2, x / r exp(-10 x / r) and
           x / r exp(-20 x / r). SCA, SCB and SCC are their means over the width, from SC to SC + w. */
        double r = c->SCREF, from = c->SC, to = c->SC + w, a = or_else(c->SCA, 0), b = or_else(c->SCB, 0), e = or_else(c->SCC, 0);
        if (c->SCA == UNSET && c->SCB == UNSET && c->SCC == UNSET && from > 0) {
            a = r * r / (from * to);
            b = ((from / 10 + r / 100) * exp(-10 * from / r) - (to / 10 + r / 100) * exp(-10 * to / r)) / w;
            e = ((from / 20 + r / 400) * exp(-20 * from / r) - (to / 20 + r / 400) * exp(-20 * to / r)) / w;
        }
        double all = a + c->WEB * b + c->WEC * e;
        p.vth0 += c->KVTH0WE * all;
        p.k2 += c->K2WE * all;
        p.u0 *= 1 + c->KU0WE * all;
    }
    return p;
}

static const char *prepare(Fixed *f, double kelvin) {
    Card *c = &f->c;
    kelvin += c->DTEMP;                                         /* so much hotter than the circuit */
    double tnom = c->TNOM + 273.15, vt0 = BOLTZMANN * tnom, ratio = kelvin / tnom, dt = kelvin - tnom;
    f->sign = c->TYPE < 0 ? -1 : 1;
    f->warm = ratio - 1;
    f->vtm = BOLTZMANN * kelvin;
    if (!(c->NF >= 1 && c->NF <= 1e5)) return "a transistor has from 1 to 100000 fingers";
    if (c->TRNQSMOD != 0) return "TRNQSMOD=1, a channel whose charge lags behind, is not built here";
    if (c->MTRLMOD != 0) return "MTRLMOD=1, a channel or a gate of other materials, is not built here";

    /* Size: (1.9) to (1.17) */
    double w = c->W / c->NF + c->XW, l = c->L + c->XL;
    if (!(w > 0) || !(l > 0)) return "a BSIM4 transistor needs a width and a length above 0";
    f->leff = l - 2 * narrowing(w, l, c->LINT, c->LL, c->LLN, c->LW, c->LWN, c->LWL);
    f->weff = w - 2 * narrowing(w, l, c->WINT, c->WL, c->WLN, c->WW, c->WWN, c->WWL);
    double wcj = w - 2 * narrowing(w, l, or_else(c->DWJ, or_else(c->DWC, c->WINT)), or_else(c->WLC, c->WL), c->WLN,
                                   or_else(c->WWC, c->WW), c->WWN, or_else(c->WWLC, c->WWL));
    f->wcj = wcj;
    if (!(f->leff > 0) || !(f->weff > 0) || !(wcj > 0)) return "nothing is left of the channel once the card's offsets are taken off";
    if (c->TOXE == UNSET) c->TOXE = c->TOXP == UNSET ? 3e-9 : c->TOXP + c->DTOX;
    else if (c->TOXP == UNSET) c->TOXP = c->TOXE - c->DTOX;
    if (c->TOXP == UNSET) c->TOXP = c->TOXE;
    if (c->TOXM == UNSET) c->TOXM = c->TOXE;
    if (!(c->TOXE > 0) || !(c->TOXP > 0)) return "TOXE and TOXP are thicknesses of the oxide and have to be above 0";
    f->coxe = c->EPSROX * EPS_0 / c->TOXE;
    f->coxp = c->EPSROX * EPS_0 / c->TOXP;

    /* What a value is when the card leaves it out, where that hangs on another. A bin adds to these too. */
    bool body_mobility = c->MOBMOD == 1;
    if (c->NDEP == UNSET && c->GAMMA1 == UNSET) c->NDEP = 1.7e17;
    if (c->DSUB == UNSET) c->DSUB = c->DROUT;
    if (c->U0 == UNSET) c->U0 = f->sign < 0 ? .025 : .067;
    if (c->UA == UNSET) c->UA = c->MOBMOD == 2 ? 1e-15 : 1e-9;
    if (c->UC == UNSET) c->UC = body_mobility ? -.0465 : -.0465e-9;
    if (c->EU == UNSET) c->EU = f->sign < 0 ? 1 : 1.67;
    if (c->UCS == UNSET) c->UCS = f->sign < 0 ? 1 : 1.67;
    if (c->UA1 == UNSET) c->UA1 = 1e-9;
    if (c->UB1 == UNSET) c->UB1 = -1e-18;
    if (c->UC1 == UNSET) c->UC1 = body_mobility ? -.056 : -.056e-9;
    double *const like[][2] = {{&c->AIGS, &c->AIGSD}, {&c->BIGS, &c->BIGSD}, {&c->CIGS, &c->CIGSD}, {&c->AIGD, &c->AIGSD},
        {&c->BIGD, &c->BIGSD}, {&c->CIGD, &c->CIGSD}, {&c->AGISL, &c->AGIDL}, {&c->BGISL, &c->BGIDL}, {&c->CGISL, &c->CGIDL},
        {&c->EGISL, &c->EGIDL}, {&c->RGISL, &c->RGIDL}, {&c->KGISL, &c->KGIDL}, {&c->FGISL, &c->FGIDL}};
    for (size_t k = 0; k < sizeof like / sizeof *like; k++)       /* AIGSD and its kin, once given, stand above both ends' own */
        if (*like[k][0] == UNSET || (k < 6 && *like[k][1] != UNSET)) memcpy(like[k][0], like[k][1], 4 * sizeof(double));
    double *const a[] = {&c->AIGC, &c->AIGS, &c->AIGD}, *const b[] = {&c->BIGC, &c->BIGS, &c->BIGD}, *const e[] = {&c->CIGC, &c->CIGS, &c->CIGD};
    for (int k = 0; k < 3; k++) {
        if (*a[k] == UNSET) *a[k] = f->sign < 0 ? 9.8e-3 : 1.36e-2;
        if (*b[k] == UNSET) *b[k] = f->sign < 0 ? 7.59e-4 : 1.71e-3;
        if (*e[k] == UNSET) *e[k] = f->sign < 0 ? .03 : .075;
    }
    double dlc = or_else(c->DLC, c->LINT), dwc = or_else(c->DWC, c->WINT);
    f->lcv = l - 2 * narrowing(w, l, dlc, or_else(c->LLC, c->LL), c->LLN, or_else(c->LWC, c->LW), c->LWN, or_else(c->LWLC, c->LWL));
    f->wcv = w - 2 * narrowing(w, l, dwc, or_else(c->WLC, c->WL), c->WLN, or_else(c->WWC, c->WW), c->WWN, or_else(c->WWLC, c->WWL));
    if (!(f->lcv > 0) || !(f->wcv > 0)) return "nothing is left of the gate once the card's offsets for the charges are taken off";
    if (c->CF == UNSET) c->CF = 2 * c->EPSROX * EPS_0 / 3.141592654 * log(1 + 4e-7 / c->TOXE);     /* (7.86) */
    if (c->CKAPPAD == UNSET) memcpy(&c->CKAPPAD, &c->CKAPPAS, 4 * sizeof(double));
    if (c->DLCIG == UNSET) c->DLCIG = c->LINT;
    if (c->DLCIGD == UNSET) c->DLCIGD = c->DLCIG;
    fill(f->side);
    double sheet[2];
    lay_out(f->side, c, wcj, sheet);
    for (int k = 0; k < 2; k++) prepare_junction(&f->junction[k], &f->side[k], c, wcj, kelvin);

    double unit = c->BINUNIT == 1 ? 1e-6 : 1;
    bin(c, unit / f->leff, unit / f->weff);

    /* The gate's own resistance (9.10), and the body's (9.11) to (9.18) */
    f->electrode = c->RSHG * (c->XGW + wcj / (3 * c->NGCON)) / (c->NGCON * (l - c->XGL) * c->NF);
    if (!(f->electrode > 0)) f->electrode = 1e-3;
    double ohm[5] = {c->RBPB, c->RBPD, c->RBPS, c->RBDB, c->RBSB};
    if (c->RBODYMOD == 2) {
        double um = f->leff * 1e6, wide = f->weff * 1e6;
#define SCALED(r, name) ((r) * pow(um, c->name##L) * pow(wide, c->name##W) * pow(c->NF, c->name##NF))
#define BESIDE(x, y) ((x) * (y) / ((x) + (y)))
        bool sides = c->RBPS0 != UNSET && c->RBPD0 != UNSET;
        bool ends = sides && (c->RBSBX0 != UNSET || c->RBSBY0 != UNSET) && (c->RBDBX0 != UNSET || c->RBDBY0 != UNSET);
        ohm[0] = BESIDE(SCALED(c->RBPBX0, RBPBX), SCALED(c->RBPBY0, RBPBY));
        ohm[1] = sides ? SCALED(c->RBPD0, RBPD) : 0;
        ohm[2] = sides ? SCALED(c->RBPS0, RBPS) : 0;
        ohm[3] = ends ? BESIDE(SCALED(or_else(c->RBDBX0, 100), RBSDBX), SCALED(or_else(c->RBDBY0, 100), RBSDBY)) : HUGE_VAL;
        ohm[4] = ends ? BESIDE(SCALED(or_else(c->RBSBX0, 100), RBSDBX), SCALED(or_else(c->RBSBY0, 100), RBSDBY)) : HUGE_VAL;
#undef SCALED
#undef BESIDE
    }
    for (int k = 0; k < 5; k++) f->body[k] = 1 / fmax(ohm[k], 1e-3) + c->GBMIN;

    /* What the gate has beside the channel (note 6) */
    bool reaches = c->DLC != UNSET && c->DLC > 0;
    double none = .6 * c->XJ * f->coxe;
    f->fixed[0] = (or_else(c->CGSO, reaches ? fmax(c->DLC * f->coxe - c->CGSL, 0) : none) + c->CF) * f->wcv * c->NF;
    f->fixed[1] = (or_else(c->CGDO, reaches ? fmax(c->DLC * f->coxe - c->CGDL, 0) : none) + c->CF) * f->wcv * c->NF;
    f->cgbo = or_else(c->CGBO, 2 * dwc * f->coxe) * f->lcv * c->NF;
    f->abulk_cv = 1 + pow(c->CLC / f->lcv, c->CLE);
    f->mstar_cv = .5 + atan(c->MINVCV) / 3.141592654;
    c->VOFFCV *= 1 + c->TVOFFCV * dt;
    f->voff_cv = c->VOFFCV + c->VOFFCVL / f->leff;

    /* Doping: (2.11), (2.24), (2.35), (13.72), and notes 1 to 3 of the parameter list */
    double ni = 1.45e10 * pow(tnom / 300.15, 1.5) * exp(21.5565981 - band_gap(tnom) / (2 * vt0));
    double ndep = or_else(c->NDEP, c->GAMMA1 == UNSET ? 1.7e17 : 3.01248e22 * pow(c->GAMMA1 * f->coxe, 2));
    if (ndep > 1e20) ndep *= 1e-6;
    if (c->NGATE > 1e23) c->NGATE *= 1e-6;
    if (c->NSD > 1e23) c->NSD *= 1e-6;
    f->phi = vt0 * log(ndep / ni) + c->PHIN + .4;
    if (!(f->phi > 0)) return "the channel's surface potential comes out below 0";
    f->sqrt_phi = sqrt(f->phi);
    f->xdep0 = sqrt(2 * EPS_SI / (ELECTRON * ndep * 1e6)) * f->sqrt_phi;
    f->litl = sqrt(3 * 3.9 / c->EPSROX * c->XJ * c->TOXE);
    f->vbi = vt0 * log(c->NSD * ndep / (ni * ni));
    f->cdep0 = sqrt(ELECTRON * EPS_SI * ndep * 1e6 / 2 / f->phi);
    f->factor1 = sqrt(EPS_SI / (c->EPSROX * EPS_0) * c->TOXE);
    f->debye = sqrt(EPS_SI * vt0 / (ELECTRON * ndep * 1e6)) / 3;
    f->acde = c->ACDE * pow(ndep / 2e16, -.25) / (1e8 * c->TOXP);

    /* Body effect: (2.13) to (2.17), (2.41) to (2.44) */
    double vbm = -fabs(c->VBM), k1 = c->K1, k2 = c->K2;
    if (k1 == UNSET && k2 == UNSET) {
        double vbx = -fabs(or_else(c->VBX, f->phi - 7.7348e-4 * ndep * c->XT * c->XT));
        double g1 = or_else(c->GAMMA1, 5.753e-12 * sqrt(ndep) / f->coxe);
        double g2 = or_else(c->GAMMA2, 5.753e-12 * sqrt(c->NSUB) / f->coxe);
        k2 = (g1 - g2) * (sqrt(f->phi - vbx) - f->sqrt_phi) / (2 * (sqrt(f->phi * (f->phi - vbm)) - f->phi) + vbm);
        k1 = g2 - 2 * k2 * sqrt(f->phi - vbm);
    }
    const Place place = placed(c, c->L, c->W / c->NF, f->warm);
    k1 = or_else(k1, .53);
    k2 = or_else(k2, -.0186) + place.k2;
    f->vbsc = k2 < 0 ? fmax(-30, fmin(-3, .9 * (f->phi - pow(.5 * k1 / k2, 2)))) : -30;
    f->vbsc = fmin(f->vbsc, vbm);
    f->k1 = k1;
    f->k1ox = k1 * c->TOXE / c->TOXM;
    f->k2ox = k2 * c->TOXE / c->TOXM;
    f->long_body = sqrt(1 + c->LPEB / f->leff);

    double sign = f->sign;
    f->vfb = c->VFB != UNSET ? c->VFB : c->VTH0 == UNSET ? -1 : sign * c->VTH0 - f->phi - k1 * f->sqrt_phi;
    f->vth0 = c->VTH0 == UNSET ? f->vfb + f->phi + k1 * f->sqrt_phi : sign * c->VTH0;
    f->vfb += sign * c->DELVTO;                                 /* DELVTO takes the flat band along; dopants do not */
    f->vth0 += sign * (c->DELVTO + place.vth0);
    f->above_flat = f->vth0 - f->vfb - f->phi;

    double lt0 = f->factor1 * sqrt(f->xdep0);
    f->theta0 = ends_of(c->DSUB * f->leff / lt0);
    f->theta_rout = c->PDIBLC1 * ends_of(c->DROUT * f->leff / lt0) + c->PDIBLC2;
    f->mstar = .5 + atan(c->MINV) / 3.141592654;
    f->voff = (c->VOFF + c->VOFFL / f->leff) * (1 + c->TVOFF * dt);

    /* Temperature: (13.6) to (13.33) */
    int warm_as = (int)c->TEMPMOD;
    double ua = c->UA, uc = c->UC, ua1 = c->UA1, ub1 = c->UB1, uc1 = c->UC1, u0 = c->U0 > 1 ? c->U0 * 1e-4 : c->U0;
    f->u0 = u0 * c->MULU0 * (1 - c->UP * exp(-f->leff / c->LP)) * pow(ratio, c->UTE);
    f->ucs = c->UCS * pow(ratio, c->UCSTE);
    f->nfactor = c->NFACTOR + c->TNFACTOR * f->warm;
    f->eta0 = c->ETA0 + place.eta0 + c->TETA0 * f->warm;
    double rdsw = fmax(c->RDSW, 0), grows = warm_as == 0 ? 0 : c->PRT * dt, adds = warm_as == 0 ? c->PRT * f->warm : 0;
    if (warm_as == 0) {
        f->ua = ua + ua1 * f->warm;
        f->ub = c->UB + ub1 * f->warm;
        f->uc = uc + uc1 * f->warm;
        f->ud = c->UD + c->UD1 * f->warm;
        f->vsat = c->VSAT - c->AT * f->warm;
    } else {
        if (warm_as == 3) {
            f->ua = ua * pow(ratio, ua1);
            f->ub = c->UB * pow(ratio, ub1);
            f->uc = uc * pow(ratio, uc1);
            f->ud = c->UD * pow(ratio, c->UD1);
        } else {
            f->ua = ua * (1 + ua1 * dt);
            f->ub = c->UB * (1 + ub1 * dt);
            f->uc = uc * (1 + uc1 * dt);
            f->ud = c->UD * (1 + c->UD1 * dt);
        }
        f->vsat = c->VSAT * (1 - c->AT * dt);
    }
    f->u0 *= place.u0;
    f->vsat *= place.vsat;
    double per_width = pow(wcj * 1e6, c->WR), base[2] = {c->RSW, c->RDW}, least[2] = {c->RSWMIN, c->RDWMIN};
    f->rds0 = fmax(rdsw * (1 + grows) + adds, 0) / per_width;
    f->rdsmin = fmax(c->RDSWMIN * (1 + grows) + adds, 0) / per_width;
    for (int k = 0; k < 2; k++) {                               /* the leads: the diffusion, and what the gate thins (5.15), (5.16) */
        double squares = f->side[k].squares;
        f->lead[k] = c->RSH * (squares != UNSET ? squares : sheet[k]);
        if (!(f->lead[k] > 0)) f->lead[k] = c->RDSMOD == 1 ? 1e-3 : 0;
        f->lead0[k] = fmax(base[k] * (1 + grows) + adds, 0) / (per_width * c->NF);
        f->leadmin[k] = fmax(least[k] * (1 + grows) + adds, 0) / (per_width * c->NF);
    }

    /* Tunnelling: the flat band as seen from the body (4.3), and the oxide's thickness (4.6), (4.15) */
    f->flat0 = f->vth0 + f->k1ox * (sqrt(1 + c->LPE0 / f->leff) - 1) * f->sqrt_phi
             + c->K3 * c->TOXE * f->phi / (f->weff + c->W0) - c->DVT0 * ends_of(c->DVT1 * f->leff / lt0) * (f->vbi - f->phi)
             + (c->TEMPMOD < 2 ? c->KT1 + c->KT1L / f->leff : -c->KT1) * f->warm - f->phi - f->k1 * f->sqrt_phi;
    if (c->DVT0W != 0) f->flat0 -= c->DVT0W * ends_of(c->DVT1W * f->weff * f->leff / lt0) * (f->vbi - f->phi);
    f->thin_oxide = pow(c->TOXREF / c->TOXE, c->NTOX) / (c->TOXE * c->TOXE);
    f->thin_edge = pow(c->TOXREF / (c->TOXE * c->POXEDGE), c->NTOX) / pow(c->TOXE * c->POXEDGE, 2);
    f->vtg = c->TEMPMOD < 2 ? f->vtm : vt0;
    f->flat_lead = c->NGATE > 0 ? vt0 * log(c->NGATE / c->NSD) : 0;                 /* for a lead without VFBSDOFF */
    f->flat_edge = c->NGATE > 0 ? f->flat_lead + c->VFBSDOFF * (1 + c->TVFBSDOFF * dt) : 0;

    /* The gate's voltage above threshold when it is at threshold, with nothing on drain and body (5.13) */
    double theta = ends_of(c->DVT1 * f->leff / lt0);
    double swing = (f->nfactor * EPS_SI / f->xdep0 + c->CDSC * theta + c->CIT) / f->coxe;
    double n = swing >= -.5 ? 1 + swing : (1 + 3 * swing) / (3 + 8 * swing);
    f->at_threshold = n * f->vtm * log(2) / (f->mstar + f->coxe * n / f->cdep0 * exp(fmax(f->voff / (n * f->vtm), -FARTHEST)));

    /* How fast carriers can enter from the source (5.53), (5.54) */
    if (c->VTL != UNSET && c->VTL > 0) {
        double back = f->leff / (fmax(c->XN, 3) * f->leff + c->LC);
        f->thermal = c->VTL * (1 - back) / (1 + back);
        f->enter = pow(f->thermal, -3);
    }

    /* What of the threshold does not move with the voltages */
    f->thin = c->TOXE * f->phi / (f->weff + c->W0);
    f->vth_still = f->vth0 + f->k1ox * (sqrt(1 + c->LPE0 / f->leff) - 1) * f->sqrt_phi + c->K3 * f->thin + (c->KT1 + c->KT1L / f->leff) * f->warm;
    f->uneven = c->DVTP4 != 0 ? c->DVTP5 + c->DVTP2 / pow(f->leff, c->DVTP3) : 0;
    if (!(c->PCLM > 0)) return "PCLM has to be above 0";
    if (!(f->u0 > 0)) return "the mobility comes out below 0 at this temperature";
    if (!(f->vsat > 0)) return "the saturation velocity comes out below 0 at this temperature";
    return NULL;
}

/* ---- the channel, for V_DS of zero and up ---- */

/* What flows from the drain's end to the source's and to the body, and from the gate to source, drain and body, by the
   voltages against the source's end */
typedef struct {
    Num id, hot, igs, igd, igb;
    double vth, vdsat;
    Num vgse, vbseff, sqrt_phis, vgst, vgsteff, n, abulk0;      /* what its charges are made of */
    Num seen_by_gate;                                           /* S: 1 / R_ii (9.6) */
} Channel;

/* What is left of the gate's voltage once the gate itself has depleted a little (1.7), by no more than about the band gap */
static Num gate_left(const Fixed *f, Num vgs) {
    const Card *c = &f->c;
    double flat = f->vfb + f->phi;
    if (!(c->NGATE > 1e18 && c->NGATE < 1e25 && vgs.v > flat)) return vgs;
    double t1 = 1e6 * ELECTRON_SI * EPS_SI * c->NGATE / (f->coxe * f->coxe);
    Num drop = times(plus(root(plus(times(plus(vgs, -flat), 2 / t1), 1)), -1), t1);
    Num t7 = less(1.07, times(square(drop), .5 / t1));
    return sub(vgs, less(1.12, times(add(t7, root(plus(square(t7), .224))), .5)));
}

static Num expo_held(Num x) { return x.v > DEEPEST ? num(exp(DEEPEST)) : expo(x); }

/* About x above 0 and about nothing below, going from one to the other over `width` */
static Num soft_step(Num x, double width) {
    double r = x.v / width;
    if (r > FARTHEST) return x;
    if (r < -DEEPEST) return num(width * exp(-DEEPEST));
    double e = exp(r);
    return via(x, width * log1p(e), e / (1 + e));
}

/* The oxide's voltage from the charge of the depleted silicon below it, `x` being what oxide and silicon share: from
   k sqrt(silicon's) = oxide's. The body charge of (7.38) is the same. Below 0 it goes on with the slope it has there, 1. */
static Num depleted(Num x, double k) {
    return k > 0 && x.v > 0 ? times(plus(root(plus(x, .25 * k * k)), -.5 * k), k) : k > 0 ? x : num(0);
}

/* Carriers through a thin oxide (4.5): `v` across all, `supply` for how many there are, `across` over the oxide itself */
static Num tunnel(double scale, double thick, double a, double b, double c, Num v, Num supply, Num across) {
    Num x = times(mul(less(a, times(across, b)), plus(times(across, c), 1)), -thick);
    x = x.v > FARTHEST ? num(FARTHEST) : x.v < -100 ? num(-100) : x;
    return times(mul(mul(v, supply), expo(x)), scale);
}

static Channel channel(const Fixed *f, Num vgs, Num vds, Num vbs, bool conducts) {
    const Card *c = &f->c;
    Channel out = {0};
    double leff = f->leff, coxe = f->coxe, vtm = f->vtm, phi = f->phi, sqrt_phi = f->sqrt_phi;

    /* The body's voltage, kept above vbsc (2.43) and below 0.95 phi (2.45) */
    Num x = plus(vbs, -f->vbsc - .001);
    Num vbseff = plus(times(add(x, root(plus(square(x), -.004 * f->vbsc))), .5), f->vbsc);
    double top = .95 * phi;
    x = plus(less(top, vbseff), -.001);
    vbseff = less(top, times(add(x, root(plus(square(x), .004 * top))), .5));
    Num phis = less(phi, vbseff), sqrt_phis = root(phis);
    Num xdep = times(sqrt_phis, f->xdep0 / sqrt_phi), root_xdep = root(xdep);

    /* Swing (3.21), (3.22) and threshold (2.40), (13.1) */
    x = times(vbseff, c->DVT2);
    Num lt1 = times(mul(root_xdep, bent(x, -.5, plus(x, 1), 1, 3, 3, 8)), f->factor1);
    Num theta = ends(into(c->DVT1 * leff, lt1));
    x = mul(plus(add(times(vbseff, c->CDSCB), times(vds, c->CDSCD)), c->CDSC), theta);
    x = times(plus(add(into(f->nfactor * EPS_SI, xdep), x), c->CIT), 1 / coxe);
    Num n = bent(x, -.5, plus(x, 1), 1, 3, 3, 8);

    double step = f->vbi - phi, thin = f->thin;
    Num vth = plus(times(plus(times(sqrt_phis, f->k1ox), -f->k1 * sqrt_phi), f->long_body), f->vth_still);
    vth = add(vth, times(vbseff, c->K3B * thin + c->KT2 * f->warm - f->k2ox));
    vth = sub(vth, times(theta, c->DVT0 * step));
    if (c->DVT0W != 0) {
        x = times(vbseff, c->DVT2W);
        Num ltw = times(mul(root_xdep, bent(x, -.5, plus(x, 1), 1, 3, 3, 8)), f->factor1);
        vth = sub(vth, times(ends(into(c->DVT1W * f->weff * leff, ltw)), c->DVT0W * step));
    }
    x = plus(times(vbseff, c->ETAB), f->eta0);
    vth = sub(vth, mul(times(bent(x, 1e-4, x, 2e-4, -1, 3, -2e4), f->theta0), vds));
    if (c->DVTP0 > 0) {
        Num reach = times(plus(expo_held(times(vds, -c->DVTP1)), 1), c->DVTP0);
        vth = add(vth, times(mul(n, logn(plus(times(reach, 1 / leff), 1))), c->TEMPMOD < 2 ? vtm : BOLTZMANN * (c->TNOM + 273.15)));
    }
    if (f->uneven != 0) {
        double t = tanh(c->DVTP4 * vds.v);
        vth = sub(vth, via(vds, f->uneven * t, f->uneven * c->DVTP4 * (1 - t * t)));
    }
    out.vth = vth.v;

    const Num pins = vgs;
    vgs = gate_left(f, vgs);

    /* The gate's voltage above threshold, smooth from weak to strong inversion (3.7) */
    Num vgst = sub(vgs, vth), swing = times(n, vtm), upper = over(times(vgst, f->mstar), swing);
    Num lower = over(plus(times(vgst, f->mstar - 1), f->voff), swing);
    Num vgsteff = upper.v > FARTHEST ? times(vgst, f->mstar)
                : mul(swing, soft_step(upper, 1));
    vgsteff = over(vgsteff, plus(times(mul(n, lower.v < -FARTHEST ? num(0) : expo_held(lower)), coxe / f->cdep0), f->mstar));
    out.vgse = vgs, out.vbseff = vbseff, out.sqrt_phis = sqrt_phis, out.vgst = vgst, out.vgsteff = vgsteff, out.n = n;

    /* Bulk charge (5.1), (5.2), width (1.10), (1.12) and series resistance (5.14) */
    Num t1 = plus(into(.5 * f->k1ox * f->long_body, sqrt_phis), f->k2ox - c->K3B * thin);
    Num t5 = into(leff, plus(times(root(times(xdep, c->XJ)), 2), leff));
    Num abulk = plus(mul(t1, plus(times(t5, c->A0), c->B0 / (f->weff + c->B1))), 1);
    x = times(vbseff, c->KETA);
    Num by_body = bent(x, -.9, into(1, plus(x, 1)), 17, 20, .8, 1);
    out.abulk0 = mul(bent(abulk, .1, abulk, .2, -1, 3, -20), by_body);
    if (!conducts) return out;
    abulk = sub(abulk, mul(times(mul(t1, mul(t5, square(t5))), c->AGS * c->A0), vgsteff));
    abulk = mul(bent(abulk, .1, abulk, .2, -1, 3, -20), by_body);
    Num rise = plus(sqrt_phis, -sqrt_phi);
    Num weff = less(f->weff, times(add(times(vgsteff, c->DWG), times(rise, c->DWB)), 2));
    weff = bent(weff, 2e-8, weff, 8e-16, -2e-8, 6e-8, -2);
    Num rds = num(0);
    if (c->RDSMOD != 1) {
        x = add(into(1, plus(times(vgsteff, c->PRWG), 1)), times(rise, c->PRWB));
        rds = plus(times(add(x, root(plus(square(x), .01))), .5 * f->rds0), f->rdsmin);
    }

    /* Mobility (5.6) to (5.8) */
    double hold = (f->sign > 0 ? 2 : 2.5) * fmax(f->above_flat, 0);
    if (c->MOBMOD == 2) x = mul(power(times(plus(vgsteff, hold), 1 / c->TOXE), c->EU), plus(times(vbseff, f->uc), f->ua));
    else if (c->MOBMOD == 3) {
        x = mul(power(times(plus(vgsteff, hold), 1e-8 / (6 * c->TOXE)), c->EU), plus(times(vbseff, f->uc), f->ua));
        x = add(x, into(f->ud, power(times(plus(times(vgsteff, 1 / f->at_threshold), 1), .5), f->ucs)));
    }
    else {
        Num field = times(add(vgsteff, times(vth, 2)), 1 / c->TOXE);
        if (c->MOBMOD == 1) x = mul(mul(field, plus(times(field, f->ub), f->ua)), plus(times(vbseff, f->uc), 1));
        else x = mul(field, plus(add(times(vbseff, f->uc), times(field, f->ub)), f->ua));
    }
    if (f->ud != 0 && c->MOBMOD != 3) {
        Num away = over(times(vth, c->TOXE), add(vgsteff, times(root(plus(square(vth), 1e-4)), 2)));
        x = add(x, times(square(away), f->ud));
    }
    Num ueff = into(f->u0, bent(x, -.8, plus(x, 1), .6, 1, 7, 10));
    Num esatl = into(2 * f->vsat * leff, ueff);

    /* Where the current saturates (5.24) to (5.30) */
    Num lambda = num(c->A2);
    if (c->A1 > 0) {
        double room = 1 - c->A2;
        x = less(room - .0001, times(vgsteff, c->A1));
        lambda = less(c->A2 + room, times(add(x, root(plus(square(x), .0004 * room))), .5));
    } else if (c->A1 < 0) {
        x = plus(times(vgsteff, c->A1), c->A2 - .0001);
        Num r = root(plus(square(x), .0004 * c->A2));
        lambda = x.v > 0 ? times(add(x, r), .5) : into(.0002 * c->A2, sub(r, x));       /* the same, without a difference */
    }
    Num drive = plus(vgsteff, 2 * vtm), carry = times(mul(weff, rds), f->vsat * coxe), vdsat;
    Num less_carry = plus(into(2, lambda), -1);
    if (rds.v == 0 && lambda.v == 1) vdsat = over(mul(esatl, drive), add(mul(abulk, esatl), drive));
    else {
        Num t9 = mul(abulk, carry), a = times(mul(abulk, add(plus(t9, -1), into(1, lambda))), 2);
        Num b = add(add(mul(drive, less_carry), mul(abulk, esatl)), times(mul(drive, t9), 3));
        Num d = mul(drive, add(esatl, times(mul(drive, carry), 2)));
        /* the smaller root, written so that it stands when a is 0 */
        vdsat = over(times(d, 2), add(b, root(sub(square(b), times(mul(a, d), 2)))));
    }
    out.vdsat = vdsat.v;
    Num vdseff = at_most(vds, vdsat, c->DELTA);
    if (vds.v == 0) { vdseff.v = 0; vdseff.by[0] = vdseff.by[2] = 0; }
    if (vdseff.v > vds.v) vdseff.v = vds.v;
    Num past = sub(vds, vdseff);

    /* Carriers overshoot where the field rises steeply: velocity saturates later (5.51), for all that follows */
    if (c->LAMBDA > 0) {
        x = square(plus(times(over(past, esatl), leff / f->litl), 1));
        x = times(over(over(plus(x, -1), plus(x, 1)), ueff), c->LAMBDA / leff);
        esatl = mul(esatl, plus(x, 1));
    }

    /* The current before what lengthens it: (3.5), (3.6), (5.20), (5.21) */
    Num sheet = into(1.9e-9 * c->ADOS, plus(power(times(plus(vgsteff, fmax(4 * f->above_flat, 0)), 1 / (2e8 * c->TOXP)), .7 * c->BDOS), 1));
    Num coxeff = into(EPS_SI * f->coxp, plus(times(sheet, f->coxp), EPS_SI));
    Num beta = times(mul(mul(ueff, coxeff), weff), 1 / leff);
    Num gain = mul(vgsteff, less(1, times(over(mul(vdseff, abulk), drive), .5)));
    gain = over(mul(beta, gain), plus(over(vdseff, esatl), 1));
    Num series = plus(mul(gain, rds), 1), idl = over(gain, series);

    /* Early voltages: (5.35) to (5.48) */
    Num t9 = mul(carry, vgsteff), sat = mul(abulk, vdsat);
    Num vasat = add(add(esatl, vdsat), mul(times(t9, 2), less(1, over(times(sat, .5), drive))));
    vasat = over(vasat, add(less_carry, mul(carry, abulk)));
    x = over(times(vgsteff, c->PVAG), esatl);
    Num gate_term = bent(x, -.9, plus(x, 1), .8, 1, 17, 20);
    Num pocket = c->FPROUT > 0 ? into(1, plus(into(c->FPROUT * sqrt(leff), drive), 1)) : num(1);
    Num longer = num(1);
    if (past.v > 1e-10) {
        if (c->PCLM > 0) {
            Num cclm = mul(mul(pocket, gate_term), mul(plus(mul(rds, idl), 1), plus(over(vdsat, esatl), 1)));
            cclm = times(cclm, leff / (c->PCLM * f->litl));
            longer = plus(over(logn(plus(over(mul(cclm, past), vasat), 1)), cclm), 1);
        }
        if (f->theta_rout > 0) {
            Num va = times(over(square(drive), add(drive, sat)), 1 / f->theta_rout);
            x = times(vbseff, c->PDIBLCB);
            va = mul(mul(va, bent(x, -.9, into(1, plus(x, 1)), 17, 20, .8, 1)), gate_term);
            longer = mul(longer, plus(over(past, va), 1));
        }
        if (c->PDITS > 0) {
            Num va = times(mul(pocket, plus(times(expo_held(times(vds, c->PDITSD)), 1 + c->PDITSL * leff), 1)), 1 / c->PDITS);
            longer = mul(longer, plus(over(past, va), 1));
        }
        double alpha = c->ALPHA0 / leff + c->ALPHA1;
        if (alpha > 0 && c->BETA0 > 0) {                        /* carriers that the field at the drain sets free (6.1) */
            x = into(c->BETA0, past);
            if (x.v < 700) out.hot = times(mul(mul(past, expo(times(x, -1))), mul(mul(idl, vdseff), longer)), alpha * c->NF);
        }
        if (c->PSCBE2 > 0) {
            x = into(c->PSCBE1 * f->litl, past);
            if (x.v < FARTHEST) longer = mul(longer, plus(times(mul(past, expo(times(x, -1))), c->PSCBE2 / leff), 1));
        }
    }
    out.id = mul(mul(idl, vdseff), longer);
    if (c->RGATEMOD >= 2) out.seen_by_gate = times(add(mul(idl, longer), times(beta, c->XRCRG2 * vtm)), c->XRCRG1 * c->NF);

    /* The most the source can give (5.52) to (5.55), with 3 for the manual's MM */
    if (f->thermal > 0) {
        Num speed = over(out.id, mul(mul(weff, coxeff), vgsteff));
        x = plus(square(mul(square(speed), times(speed, f->enter))), 1);
        out.id = over(out.id, power(x, 1. / 6));
    }
    out.id = times(out.id, c->NF);

    /* Through the gate: to the body (4.5), (4.8), and to the channel (4.10), which source and drain share (4.19), (4.20) */
    if (c->IGBMOD == 0 && c->IGCMOD == 0) return out;
    double area = f->weff * leff * c->NF * f->thin_oxide;
    Num vgb = sub(vgs, vbseff), under = less(f->flat0 - .02, vgb);
    Num gathered = times(add(under, root(plus(square(under), .08 * fabs(f->flat0)))), .5);
    /* (4.2) as it holds below threshold too, where the depleted layer still grows with the gate's voltage */
    Num inverted = add(depleted(plus(sub(add(vgb, gathered), vgsteff), -f->flat0), f->k1ox), vgsteff);
    if (c->IGBMOD != 0) {
        Num supply = soft_step(less(f->flat0, vgb), c->NIGBACC * f->vtg), drive = sub(pins, vbs);
        out.igb = tunnel(4.97232e-7 * area, 7.45669e11 * c->TOXE, c->AIGBACC, c->BIGBACC, c->CIGBACC, drive, supply, gathered);
        supply = soft_step(plus(inverted, -c->EIGBINV), c->NIGBINV * f->vtg);
        out.igb = add(out.igb, tunnel(3.7595711e-7 * area, 9.8222503e11 * c->TOXE, c->AIGBINV, c->BIGBINV, c->CIGBINV, drive, supply, inverted));
    }
    if (c->IGCMOD != 0) {
        double most = f->sign > 0 ? 4.97232e-7 : 3.42537e-7, thick = (f->sign > 0 ? 7.45669e11 : 1.16645e12) * c->TOXE;
        Num supply = soft_step(c->IGCMOD == 1 ? plus(vgs, -f->vth0) : sub(vgs, vth), c->NIGC * f->vtg);
        Num all = tunnel(most * area, thick, c->AIGC, c->BIGC, c->CIGC, pins, supply, inverted);
        Num u = times(vdseff, c->PIGCD);
        if (c->PIGCD == UNSET) {
            /* (4.21) stands while the drain takes less than the gate's own drive. As printed it turns negative beyond
               that, and the exponential below makes amperes of a leak. From there on it goes as 1 / x, with no step. */
            Num drive = plus(vgsteff, 1e-9), x = over(vdseff, times(drive, 2));
            u = mul(mul(into(thick, square(drive)), x.v < .5 ? less(1, x) : into(.25, x)), vdseff);
        }
        Num e = expo(times(u, -1)), under = plus(square(u), 2e-4);
        out.igs = mul(all, over(plus(add(u, e), 1e-4 - 1), under));
        out.igd = mul(all, over(less(1 + 1e-4, mul(plus(u, 1), e)), under));
    }
    return out;
}

/* ---- the charges, for V_DS of zero and up. The source's is what is left: so none is made and none is lost. ---- */

typedef struct { Num gate, drain, body; } Charges;

/* The oxide in series with silicon as deep as the charge lies in it (7.23), (7.24) */
static Num in_series(const Fixed *f, double full, Num depth) {
    return into(full * f->coxp / f->coxe, plus(times(depth, f->coxp / EPS_SI), 1));
}

/* A channel with `on` above its threshold at the source and v along it, no further than where it ends: (7.4) and (7.22)
   done for a mobility that is the same all along. (7.43) to (7.57), (7.63) to (7.70) and (7.79) to (7.85) are all this. */
static Charges along(const Fixed *f, Num cap, Num abulk, Num on, Num v) {
    Num a = mul(abulk, v), middle = plus(sub(on, times(a, .5)), 1e-20), bow = over(mul(a, v), times(middle, 12));
    Num sheet = add(sub(on, times(a, .5)), mul(abulk, bow)), share;
    if (f->c.XPART > .5) share = times(add(sub(on, times(a, 1.5)), over(square(a), times(middle, 4))), .5);
    else if (f->c.XPART < .5) {
        Num t = over(add(sub(times(square(on), 1. / 6), times(mul(a, on), .125)), times(square(a), .025)), square(middle));
        share = add(times(sub(on, a), .5), mul(a, t));
    } else share = times(sheet, .5);
    Num body = mul(mul(cap, less(1, abulk)), sub(times(v, .5), bow));
    return (Charges){.gate = sub(mul(cap, sheet), body), .drain = times(mul(cap, share), -1), .body = body};
}

static Charges charges(const Fixed *f, const Channel *ch, Num vds, Num vbs) {
    const Card *c = &f->c;
    double full = f->coxe * f->wcv * f->lcv * c->NF, vtm = f->vtm;
    Num abulk = times(ch->abulk0, f->abulk_cv), vgb = sub(ch->vgse, ch->vbseff), cap = num(full), held;
    Charges q = {{0}};
    if (c->CAPMOD < 1) {                                        /* in pieces (7.34) to (7.57), by a flat band of its own */
        Num over_flat = plus(sub(ch->vgse, ch->vbseff.v < 0 ? vbs : ch->vbseff), -c->VFBCV);
        Num on = sub(ch->vgse, plus(times(ch->sqrt_phis, f->k1ox), c->VFBCV + f->phi));
        if (on.v > 0) {
            Num end = over(on, abulk);
            q = along(f, cap, abulk, on, vds.v < end.v ? vds : end);
            held = times(ch->sqrt_phis, full * f->k1ox);
        } else held = times(over_flat.v > 0 ? depleted(over_flat, f->k1ox) : over_flat, full);
    } else {
        /* The gate above threshold, as the charges see it (7.11), (7.14) */
        Num swing = times(ch->n, vtm), on;
        if (c->CVCHARGEMOD == 0) {
            Num wide = times(swing, c->NOFF), x = plus(ch->vgst, -f->c.VOFFCV);
            on = mul(wide, soft_step(over(x, wide), 1));
        } else {
            Num upper = over(times(ch->vgst, f->mstar_cv), swing), lower = over(plus(times(ch->vgst, f->mstar_cv - 1), f->voff_cv), swing);
            on = over(mul(swing, soft_step(upper, 1)),
                      plus(times(mul(ch->n, lower.v < -FARTHEST ? num(0) : expo_held(lower)), f->coxe / f->cdep0), f->mstar_cv));
        }
        /* The body's charge without a channel, gathered below the flat band and depleted above: (7.71) to (7.73), (7.78) */
        bool thick = c->CAPMOD >= 2;
        Num under = less(f->flat0 - .02, vgb), gathered = times(add(under, root(plus(square(under), .08 * fabs(f->flat0)))), .5);
        if (thick) {                                            /* how deep it lies (7.25) to (7.27) */
            double link = 1e-3 * c->TOXP;
            Num x = times(plus(vgb, -f->flat0), f->acde);
            Num room = x.v > FARTHEST ? num(-1) : plus(times(expo(x), -f->debye), f->debye - link);
            cap = in_series(f, full, less(f->debye, times(add(room, root(plus(square(room), 4 * link * f->debye))), .5)));
        }
        held = mul(cap, sub(depleted(plus(sub(add(vgb, gathered), on), -f->flat0), f->k1ox), gathered));
        /* The channel's, with the silicon bending a little further above threshold (7.29) */
        if (thick) {
            bool bare = f->k1ox <= 0;
            double room = bare ? .25 * c->MOIN * vtm : c->MOIN * vtm * f->k1ox * f->k1ox, lean = (bare ? .5 : f->k1ox) * f->sqrt_phi;
            Num shift = times(logn(plus(times(mul(plus(on, 2 * lean), on), 1 / room), 1)), vtm);
            Num depth = into(1.9e-9 * c->ADOS, plus(power(times(plus(on, fmax(4 * f->above_flat, 0)), 1 / (2e8 * c->TOXP)), .7 * c->BDOS), 1));
            cap = in_series(f, full, depth);
            Num x = plus(sub(on, shift), -.001);
            on = times(add(x, root(add(square(x), times(on, .004)))), .5);
        }
        Num v = at_most(vds, over(on, abulk), .02);
        if (vds.v == 0) { v.v = 0; v.by[0] = v.by[2] = 0; }
        q = along(f, cap, abulk, on, v);
    }
    q.gate = add(q.gate, held);
    q.body = sub(q.body, held);
    return q;
}

/* The gate's overlap over a diffusion: a fixed part, and one that thins out as the gate goes the other way (7.87) */
static Num overlap(double fixed, double light, double kappa, Num v) {
    Num q = times(v, fixed);
    if (!(light != 0) || !(kappa > 0)) return q;
    Num x = plus(v, .02), past = times(sub(x, root(plus(square(x), .08))), .5);
    Num r = root(less(1, times(past, 4 / kappa)));
    return add(q, times(sub(sub(v, past), times(plus(r, -1), .5 * kappa)), light));
}

/* Through the gate into the diffusion below its edge (4.13), by the voltage between the two */
static Num edge(const Fixed *f, double v, bool drain) {
    const Card *c = &f->c;
    double most = (f->sign > 0 ? 4.97232e-7 : 3.42537e-7) * f->weff * c->NF * f->thin_edge * (drain ? c->DLCIGD : c->DLCIG);
    double thick = (f->sign > 0 ? 7.45669e11 : 1.16645e12) * c->TOXE * c->POXEDGE;
    Num x = {v, {1}}, over_flat = root(plus(square(plus(x, -f->flat_edge)), 1e-4));
    Num i = tunnel(most, thick, drain ? c->AIGD : c->AIGS, drain ? c->BIGD : c->BIGS, drain ? c->CIGD : c->CIGS, x, over_flat, over_flat);
    return i;
}

/* ---- the part ---- */

static bool next_pair(const char **at, char *name, char *text, size_t room) {
    const char *p = *at;
    while (*p == ' ' || *p == ',' || *p == '\t') p++;
    size_t n = 0;
    while (*p && *p != '=' && *p != ' ' && *p != ',' && *p != '\t') { if (n + 1 < room) name[n++] = *p; p++; }
    name[n] = 0;
    while (*p == ' ' || *p == '\t') p++;
    if (!n || *p != '=') return false;
    p++;
    while (*p == ' ' || *p == '\t') p++;
    for (n = 0; *p && *p != ' ' && *p != ',' && *p != '\t'; p++) if (n + 1 < room) text[n++] = *p;
    text[n] = 0;
    *at = p;
    return true;
}

/* A number as decks write it: 1e-6, 1u, 1meg */
static bool read_number(const char *text, double *value) {
    static const struct { const char *tail; double by; } tails[] = {
        {"MEG", 1e6}, {"T", 1e12}, {"G", 1e9}, {"K", 1e3}, {"M", 1e-3}, {"U", 1e-6}, {"N", 1e-9}, {"P", 1e-12}, {"F", 1e-15}};
    char *end;
    *value = strtod(text, &end);
    if (end == text) return false;
    for (size_t i = 0; *end && i < sizeof tails / sizeof *tails; i++) {
        const char *a = tails[i].tail, *b = end;
        while (*a && toupper((unsigned char)*b) == *a) a++, b++;
        if (!*a) { *value *= tails[i].by; break; }
    }
    return isfinite(*value);
}

/* From a junction's end into the body, where the gate bends the bands so far that carriers tunnel through (6.3): `out`
   is the end's voltage, `vg` and `vb` the gate's and the body's, all against the other end */
static Num bent_bands(const Fixed *f, Num vg, Num out, Num vb, bool drain) {
    const Card *c = &f->c;
    double a = drain ? c->AGIDL : c->AGISL, b = drain ? c->BGIDL : c->BGISL, e = drain ? c->EGIDL : c->EGISL;
    if (!(a > 0) || !(b > 0)) return num(0);
    double thick = 3 * c->TOXE, size = a * f->wcj * c->NF;
    vg = gate_left(f, vg);
    if (c->GIDLMOD == 0) {
        double body = drain ? c->CGIDL : c->CGISL;
        Num field = times(plus(sub(out, vg), -e), 1 / thick), across = sub(out, vb);
        if (!(field.v > 0) || !(across.v > 0) || !(body > 0) || b / field.v > 100) return num(0);
        Num cube = mul(across, square(across));
        return times(mul(mul(field, expo(into(-b, field))), over(cube, plus(cube, body))), size);
    }
    double r = drain ? c->RGIDL : c->RGISL, k = drain ? c->KGIDL : c->KGISL, from = drain ? c->FGIDL : c->FGISL;
    Num field = times(plus(sub(out, times(vg, r)), -e), 1 / thick);
    if (!(field.v > 0) || b / field.v > 100) return num(0);
    Num i = times(mul(field, expo(into(-b, field))), size);
    if (k == 0) return i;
    Num x = into(k, plus(sub(vb, out), -from));             /* the body against this end, not the other */
    return x.v > FARTHEST ? times(i, exp(FARTHEST)) : mul(i, expo(x));
}

/* A lead that the gate thins (5.15), (5.16): its resistance by the gate's and the body's voltage against its inner end */
static Num lead(const Fixed *f, Num vg, Num vb, int k) {
    const Card *c = &f->c;
    Num above = plus(vg, -f->flat_lead);
    above = times(add(above, root(plus(square(above), 1e-4))), .5);
    Num x = sub(into(1, plus(times(above, c->PRWG), 1)), times(vb, c->PRWB));
    return plus(times(add(x, root(plus(square(x), .01))), .5 * f->lead0[k]), f->leadmin[k] + f->lead[k]);
}

/* ---- putting it together ---- */

/* Where currents or charges are added up: for every node a sum, and its slope by every node's voltage. With `uses`, also
   which voltages each sum goes by, whatever the slope happens to be. */
typedef struct { int nodes; double *sum, *slope; unsigned *uses; } Total;

/* Adds x, which goes from one node to another. Its own slopes are by the voltages of the nodes `by` against `base`. */
static void put(const Total *t, int from, int to, double sign, const int by[3], int base, Num x) {
    if (from == to) return;
    int n = t->nodes;
    if (t->uses) {
        unsigned nodes = 1u << base | 1u << by[0] | 1u << by[1] | 1u << by[2];
        t->uses[from] |= nodes, t->uses[to] |= nodes;
    }
    t->sum[from] += sign * x.v;
    t->sum[to] -= sign * x.v;
    double *a = t->slope + n * from, *b = t->slope + n * to;
    for (int k = 0; k < 3; k++) {
        a[by[k]] += x.by[k], a[base] -= x.by[k];
        b[by[k]] -= x.by[k], b[base] += x.by[k];
    }
}

/* What goes by nothing but the voltage it has across it */
static void put_across(const Total *t, int from, int to, double sign, double value, double slope) {
    put(t, from, to, sign, (const int[3]){from, from, from}, to, (Num){value, {slope}});
}

/* A junction's current is an exponential, and Newton's method can ask for volts too many. As circuit simulators have
   done since SPICE2, one that conducts moves by the logarithm of what was asked for. */
static double held_back(const Junction *j, double asked, double before, bool *limited) {
    if (!(j->is > 0)) return asked;
    double vt = j->nvt, knee = vt * log(vt / (1.4142135623730951 * j->is));
    if (!(asked > knee) || fabs(asked - before) <= 2 * vt) return asked;
    double grown = 1 + (asked - before) / vt;
    *limited = true;
    return before > 0 ? (grown > 0 ? before + vt * log(grown) : knee) : vt * log(asked / vt);
}

/* Everything at the voltages v: the currents into `flow` and the charges into `store`. Without `flow`, charges alone. */
static void answer(const Bsim4 *b, const double *v, double *last, bool *limited, const Total *flow, const Total *store, Bsim4Seen *seen) {
    const Fixed *f = &b->f;
    const Card *c = &f->c;
    const int *at = b->at, gate = at[AT_GI], middle = at[AT_GM], body = at[AT_BI];
    double sign = f->sign, vds = sign * (v[at[AT_DI]] - v[at[AT_SI]]);
    bool back = vds < 0;                                        /* the source is the end that is lower */
    int d = at[back ? AT_SI : AT_DI], s = at[back ? AT_DI : AT_SI];
    const int by[3] = {gate, d, body};
    Num vd = {fabs(vds), {0, 1, 0}}, vb = {sign * (v[body] - v[s]), {0, 0, 1}};
    Channel ch = channel(f, (Num){sign * (v[gate] - v[s]), {1, 0, 0}}, vd, vb, flow != NULL);
    Charges held = charges(f, &ch, vd, vb);
    put(store, gate, s, sign, by, s, held.gate);
    put(store, d, s, sign, by, s, held.drain);
    put(store, body, s, sign, by, s, held.body);
    put_across(store, middle, body, sign, f->cgbo * sign * (v[middle] - v[body]), f->cgbo);
    for (int k = 0; k < 2; k++) {                               /* source, drain */
        int end = at[k ? AT_DI : AT_SI], other = at[k ? AT_SI : AT_DI], pin = k ? AT_D : AT_S, well = at[k ? AT_DBI : AT_SBI];
        double over_end = sign * (v[middle] - v[end]), asked = sign * (v[well] - v[end]), stands = asked;
        Num q = overlap(f->fixed[k], c->CAPMOD < 1 ? 0 : (k ? c->CGDL : c->CGSL) * f->wcv * c->NF, k ? c->CKAPPAD : c->CKAPPAS, (Num){over_end, {1}});
        put_across(store, middle, end, sign, q.v, q.by[0]);
        if (last) {
            stands = held_back(&f->junction[k], asked, last[k], limited);
            last[k] = stands;
        }
        Branch j = junction(&f->junction[k], stands);
        put_across(store, well, end, sign, j.q + j.c * (asked - stands), j.c);
        if (!flow) continue;
        put_across(flow, well, end, sign, j.i + j.g * (asked - stands), j.g);
        if (c->IGCMOD != 0) {
            Num i = edge(f, sign * (v[gate] - v[end]), k);
            put_across(flow, gate, end, sign, i.v, i.by[0]);
        }
        if ((k ? c->AGIDL : c->AGISL) > 0)
            put(flow, end, body, sign, (const int[3]){gate, end, body}, other, bent_bands(f, (Num){sign * (v[gate] - v[other]), {1, 0, 0}},
                (Num){sign * (v[end] - v[other]), {0, 1, 0}}, (Num){sign * (v[body] - v[other]), {0, 0, 1}}, k));
        if (end == pin) continue;
        if (c->RDSMOD != 1) put_across(flow, pin, end, sign, sign * (v[pin] - v[end]) / f->lead[k], 1 / f->lead[k]);
        else put(flow, pin, end, sign, (const int[3]){gate, pin, body}, end, over((Num){sign * (v[pin] - v[end]), {0, 1, 0}},
                 lead(f, (Num){sign * (v[gate] - v[end]), {1, 0, 0}}, (Num){sign * (v[body] - v[end]), {0, 0, 1}}, k)));
    }
    if (!flow) return;
    put(flow, d, s, sign, by, s, ch.id);
    if (c->ALPHA0 != 0 || c->ALPHA1 != 0) put(flow, d, body, sign, by, s, ch.hot);
    if (c->IGCMOD != 0) {
        put(flow, gate, s, sign, by, s, ch.igs);
        put(flow, gate, d, sign, by, s, ch.igd);
    }
    if (c->IGBMOD != 0) put(flow, gate, body, sign, by, s, ch.igb);
    if (c->RGATEMOD >= 1) {
        int from = c->RGATEMOD == 2 ? AT_G : middle;
        if (c->RGATEMOD != 2) put_across(flow, AT_G, c->RGATEMOD == 3 ? middle : gate, sign,
                                         sign * (v[AT_G] - v[c->RGATEMOD == 3 ? middle : gate]) / f->electrode, 1 / f->electrode);
        if (c->RGATEMOD >= 2) {                                 /* the channel's own share, which goes by how well it conducts */
            Num g = ch.seen_by_gate;
            double across = sign * (v[from] - v[gate]);
            if (c->RGATEMOD == 2) g = over(g, plus(times(g, f->electrode), 1));
            put_across(flow, from, gate, sign, g.v * across, g.v);
            put(flow, from, gate, sign, by, s, (Num){0, {g.by[0] * across, g.by[1] * across, g.by[2] * across}});
        }
    }
    if (body != AT_B) for (int k = 0; k < 5; k++) {
        int from = at[through_body[k][0]], to = at[through_body[k][1]];
        put_across(flow, from, to, sign, f->body[k] * sign * (v[from] - v[to]), f->body[k]);
    }
    if (seen) *seen = (Bsim4Seen){.vth = sign * ch.vth, .vdsat = ch.vdsat, .gm = ch.id.by[0], .gds = ch.id.by[1], .gmbs = ch.id.by[2],
                                  .id = back ? -sign * ch.id.v : sign * ch.id.v};
}

static void remark(Bsim4 *b, const char *what) {
    size_t n = strlen(b->note);
    snprintf(b->note + n, sizeof b->note - n, "%s%s", n ? " " : "", what);
}

/* The modes that are built here. Another number is that of a later version, or a slip: the usual one stands in for it. */
static void known_modes(Bsim4 *b) {
    Card *c = &b->f.c;
    const struct { const char *name; double *mode, most, usual; } modes[] = {
        {"MOBMOD", &c->MOBMOD, 3, 0}, {"RDSMOD", &c->RDSMOD, 1, 0}, {"TEMPMOD", &c->TEMPMOD, 3, 0}, {"CAPMOD", &c->CAPMOD, 2, 2}, {"CVCHARGEMOD", &c->CVCHARGEMOD, 1, 1},
        {"DIOMOD", &c->DIOMOD, 2, 1}, {"PERMOD", &c->PERMOD, 1, 1}, {"GEOMOD", &c->GEOMOD, 10, 0}, {"RGEOMOD", &c->RGEOMOD, 8, 0}, {"IGCMOD", &c->IGCMOD, 2, 0},
        {"IGBMOD", &c->IGBMOD, 1, 0}, {"GIDLMOD", &c->GIDLMOD, 1, 1}, {"WPEMOD", &c->WPEMOD, 1, 0}, {"RGATEMOD", &c->RGATEMOD, 3, 0}, {"RBODYMOD", &c->RBODYMOD, 2, 0}};
    char said[120];
    for (size_t k = 0; k < sizeof modes / sizeof *modes; k++) {
        double is = *modes[k].mode, usual = modes[k].usual;
        if (is >= 0 && is <= modes[k].most && is == floor(is)) continue;
        if (modes[k].mode == &c->MOBMOD && is >= 4 && is <= 6 && is == floor(is)) usual = is - 4;       /* close kin of 0, 1 and 2 */
        *modes[k].mode = usual;
        snprintf(said, sizeof said, "%s=%g is not built here: %g stands in for it.", modes[k].name, is, usual);
        remark(b, said);
    }
}

Bsim4 *bsim4_make(const char *given, double kelvin, char *err, size_t err_size) {
    Bsim4 *b = calloc(1, sizeof *b);
    if (!b) { snprintf(err, err_size, "out of memory"); return NULL; }
    Fixed *f = &b->f;
    Card *c = &f->c;
    defaults(c, f->side);
    char name[64], text[128];
    for (const char *at = given ? given : ""; next_pair(&at, name, text, sizeof name);) {
        double *to = find(c, f->side, name), value;
        const char *wrong = !to && !unused(name) ? "BSIM4 has no parameter called %s" : !read_number(text, &value) ? "%s=%s is not a number" : NULL;
        if (wrong) {
            snprintf(err, err_size, wrong, name, text);
            free(b);
            return NULL;
        }
        if (to) *to = value;
    }
    known_modes(b);
    const char *why = prepare(f, kelvin);
    if (!why && (c->A2 < .01 || c->A2 > 1)) {                   /* after the bins had their say */
        remark(b, c->A2 < .01 ? "A2 is below 0.01, which stands in for it." : "A2 is above 1, which stands in for it, without A1.");
        if (c->A2 > 1) c->A1 = 0;
        c->A2 = c->A2 < .01 ? .01 : 1;
    }
    if (why) { snprintf(err, err_size, "%s", why); free(b); return NULL; }

    /* What the ends do to the middle fades with these. At 0 it does not fade, and there is no telling how much it is */
    const struct { const char *name; double fades, size; } reach[] = {{"DVT1", c->DVT1, c->DVT0}, {"DVT1W", c->DVT1W, c->DVT0W}, {"DROUT", c->DROUT, c->PDIBLC1},
                                                                      {"DSUB", c->DSUB, fabs(c->ETA0) + fabs(c->ETAB)}};
    for (size_t k = 0; k < sizeof reach / sizeof *reach; k++) {
        if (reach[k].fades != 0 || reach[k].size == 0) continue;
        snprintf(text, sizeof text, "%s=0 gives this card a short-channel effect without limit: its currents mean nothing.", reach[k].name);
        remark(b, text);
    }

    const bool there[PLACES] = {true, true, true, true, f->lead[1] > 0, f->lead[0] > 0, c->RGATEMOD >= 1, c->RGATEMOD == 3,
                                c->RBODYMOD != 0, c->RBODYMOD != 0, c->RBODYMOD != 0};
    static const int else_at[PLACES] = {AT_D, AT_G, AT_S, AT_B, AT_D, AT_S, AT_G, AT_GI, AT_B, AT_B, AT_B};
    for (int k = 0; k < PLACES; k++) {
        b->at[k] = there[k] ? b->nodes : b->at[else_at[k]];
        if (there[k]) b->is[b->nodes++] = k;
    }
    if (c->RGATEMOD >= 2 && !(c->XRCRG1 > 0)) {
        remark(b, "XRCRG1 is not above 0, so the channel's share of the gate's resistance is left out.");
        c->RGATEMOD = 1;
        if (b->at[AT_GM] != b->at[AT_GI]) b->at[AT_GM] = b->at[AT_GI];
    }
    if (c->ACNQSMOD != 0) remark(b, "ACNQSMOD is left out.");

    double nothing[BSIM4_MOST] = {0}, sums[BSIM4_MOST] = {0}, slopes[BSIM4_MOST * BSIM4_MOST] = {0};
    answer(b, nothing, NULL, NULL, &(Total){b->nodes, sums, slopes, b->flows}, &(Total){b->nodes, sums, slopes, b->holds}, NULL);
    double all = 0;                                             /* not a number if any of them is not */
    for (int k = 0; k < b->nodes; k++) all += sums[k] * 0;
    for (int k = 0; k < b->nodes * b->nodes; k++) all += slopes[k] * 0;
    if (all != 0) {
        snprintf(err, err_size, "with these values the equations give no number, not even with every pin at 0 V");
        free(b);
        return NULL;
    }
    return b;
}

void bsim4_free(Bsim4 *b) { free(b); }
bool bsim4_knows(const char *name) { Card c; Side s[2]; return find(&c, s, name) || unused(name); }
int bsim4_nodes(const Bsim4 *b) { return b->nodes; }
const char *bsim4_node(const Bsim4 *b, int k) { return k >= 0 && k < b->nodes ? places[b->is[k]] : ""; }
unsigned bsim4_flows(const Bsim4 *b, int row) { return row >= 0 && row < b->nodes ? b->flows[row] : 0; }
unsigned bsim4_holds(const Bsim4 *b, int row) { return row >= 0 && row < b->nodes ? b->holds[row] : 0; }
const char *bsim4_note(const Bsim4 *b) { return b->note; }

bool bsim4_point(const Bsim4 *b, const double *v, double *last, bool *limited, double *i, double *g, double *q, double *c,
                 Bsim4Seen *seen) {
    size_t n = (size_t)b->nodes;
    bool unheard = false;
    memset(i, 0, n * sizeof *i);
    memset(q, 0, n * sizeof *q);
    memset(g, 0, n * n * sizeof *g);
    memset(c, 0, n * n * sizeof *c);
    answer(b, v, last, limited ? limited : &unheard, &(Total){b->nodes, i, g, NULL}, &(Total){b->nodes, q, c, NULL}, seen);
    double all = 0;                                             /* not a number if any of them is not */
    for (size_t k = 0; k < n * n; k++) all += g[k] * 0 + c[k] * 0;
    for (size_t k = 0; k < n; k++) all += i[k] * 0 + q[k] * 0;
    return all == 0;
}

bool bsim4_charge(const Bsim4 *b, const double *v, double *q) {
    double slopes[BSIM4_MOST * BSIM4_MOST] = {0}, all = 0;
    memset(q, 0, (size_t)b->nodes * sizeof *q);
    answer(b, v, NULL, NULL, NULL, &(Total){b->nodes, q, slopes, NULL}, NULL);
    for (int k = 0; k < b->nodes; k++) all += q[k] * 0;
    return all == 0;
}
