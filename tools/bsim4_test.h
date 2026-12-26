/**
 * Circuit Playground - tests of the BSIM4 MOSFET: the model by itself (bsim4_part.h), and as a circuit uses it.
 *
 * The equations are checked against numbers worked out from the published ones. The rest checks what a circuit does
 * with them: that the pins, the signs, the parameters and the temperature get there, that currents and charges add
 * up, that a circuit comes to rest where the model says it should, and that the charge a circuit puts on a gate is
 * the charge the model says is there.
 */
#ifndef BSIM4_TEST_H
#define BSIM4_TEST_H

#include "bsim4_part.h"

typedef struct { double i[BSIM4_MOST], q[BSIM4_MOST], g[BSIM4_MOST * BSIM4_MOST], c[BSIM4_MOST * BSIM4_MOST]; } B4At;

/* A transistor without inner nodes, at these volts on its drain, gate, source and body */
static bool b4_at(Bsim4 *b, double d, double g, double s, double body, B4At *at) {
    double v[BSIM4_MOST] = {d, g, s, body};
    return b && bsim4_nodes(b) == BSIM4_PINS && bsim4_point(b, v, NULL, NULL, at->i, at->g, at->q, at->c, NULL);
}

static bool b4_has(const Bsim4 *b, const char *node) {
    for (int k = 0; b && k < bsim4_nodes(b); k++) if (!strcmp(bsim4_node(b, k), node)) return true;
    return false;
}

/* Transistors that between them use every part of the model: how they are made, degrees C, the volts at each node, and the
   amps and coulombs there. The numbers were worked out from the published equations apart from the code tested here. */
static const struct { const char *given; double celsius, v[BSIM4_MOST], i[BSIM4_MOST], q[BSIM4_MOST]; } B4_KNOWN[] = {
    {"W=2u L=0.1u TOXE=2n VTH0=0.4 K1=0.5 K2=-0.02 ETA0=0.05 DVT0=1.5 NGATE=1e20 RDSW=150", 27,
     {1.1, 0.8, 0, -0.4},
     {1.019690177e-05, 0, -1.019689987e-05, -1.9e-12},
     {3.526069591e-15, 2.88408726e-15, -1.927738261e-15, -4.482418591e-15}},
    {"W=2u L=0.1u TOXE=2n VTH0=0.4 NDEP=3e17 U0=0.04 UA=1e-9 UB=2e-18 UC=1e-11 UD=1e14 MOBMOD=1 PSCBE1=3e8 PVAG=0.5 DELTA=0.02", 125,
     {0.6, 1.1, 0, 0.2},
     {0.0001873562659, 0, -0.0001873562657, -2e-13},
     {-1.227900568e-15, 7.522009007e-15, -4.555284537e-15, -1.738823902e-15}},
    {"TYPE=-1 W=4u L=0.15u TOXE=3n VTH0=-0.45 MOBMOD=2 UA=2e-10 EU=1.2 VOFF=-0.12 NFACTOR=1.4 CIT=1e-4 CDSCD=1e-4 KETA=-0.03", -40,
     {-1, -0.5, 0, 0.3},
     {-1.634571019e-07, 0, 1.634555019e-07, 1.6e-12},
     {-6.748562569e-15, -1.845917862e-15, 1.140016115e-15, 7.454464315e-15}},
    {"W=1u L=60n TOXE=1.6n VTH0=0.35 LAMBDA=2e-9 VTL=2e5 XN=3 MINV=0.1 LPE0=5e-8 LPEB=2e-8 FPROUT=100 PDITS=0.05 PDITSD=0.5 PDITSL=1e6", 27,
     {1, 0.9, 0, 0},
     {0.001040255253, 0, -0.001040255252, -1e-12},
     {9.304813022e-16, 2.295246301e-15, -2.094392574e-15, -1.131335029e-15}},
    {"W=2u L=0.1u TOXE=1.4n VTH0=0.35 IGCMOD=1 IGBMOD=1 PIGCD=1.5 AIGC=0.012 BIGC=0.0028 CIGC=0.002 AIGSD=0.012 BIGSD=0.0028 CIGSD=0.002 DLCIG=5n NGATE=2e20", 27,
     {0.9, 1.1, 0, -0.2},
     {0.001270604068, 2.684917934e-06, -0.001273288921, -6.465032451e-11},
     {4.122703532e-16, 8.36177637e-15, -5.626730182e-15, -3.147316541e-15}},
    {"W=2u L=0.1u TOXE=2n AGIDL=2e-10 BGIDL=5e8 EGIDL=0.2 AGISL=1e-10 ALPHA0=1e-7 ALPHA1=0.1 BETA0=12", 27,
     {1.8, -0.4, 0, -0.2},
     {2.80027289e-08, 0, 1.188307798e-13, -2.800284773e-08},
     {1.059707911e-14, -8.338025434e-15, 1.724244161e-15, -3.98329784e-15}},
    {"W=2u L=0.1u TOXE=2n CAPMOD=0 CGSO=2e-10 CGDO=1e-10 CGBO=1e-10 XPART=1", 27,
     {0.3, 1.2, 0, 0},
     {0.001390212092, 0, -0.001390212092, -3e-13},
     {-3.947409946e-16, 5.469136858e-15, -3.210974162e-15, -1.863421701e-15}},
    {"W=2u L=0.1u TOXE=2n CAPMOD=1 CGSL=1e-10 CGDL=2e-10 CKAPPAS=0.8 CLC=2e-8 CLE=0.7 CVCHARGEMOD=1 VOFFCV=-0.05", 27,
     {0.7, 0.6, 0, -0.5},
     {0.0007158711988, 0, -0.0007158711971, -1.7e-12},
     {2.072062777e-15, 3.755518319e-15, -1.742294039e-15, -4.085287056e-15}},
    {"W=2u L=0.1u TOXE=2n AS=0.4p AD=0.6p PS=2.4u PD=2.6u CJS=1.5e-3 CJD=1e-3 CJSWS=2e-10 CJSWGS=3e-10 MJS=0.4 PBS=0.8 DIOMOD=2 BVS=8 XJBVS=1 JSS=1e-6 JSWS=1e-13 JTSS=1e-7 TCJ=1e-3", 85,
     {-0.65, 0, 0, 0.1},
     {-0.0009344260354, 0, 0.0008605927168, 7.383331857e-05},
     {-3.94408313e-15, 3.642210586e-15, -5.354299961e-16, 8.373025401e-16}},
    {"W=6u L=0.1u NF=3 TOXE=2n GEOMOD=1 RGEOMOD=2 RSH=8 DMCG=0.1u DMCI=0.15u RGATEMOD=1 RSHG=6 NGCON=2 XGW=0.1u CJS=1e-3 CJSWS=1e-10", 27,
     {1, 0.8, 0, -0.2, 0.96, 0.05, 0.77},
     {0.2015, 0.006923076923, -0.375, -1.410149994e-12, -0.1983745556, 0.3718745556, -0.006923076923},
     {0, 0, 0, -4.053254919e-15, 1.996830256e-15, -8.492252789e-15, 1.054867745e-14}},
    {"W=2u L=0.1u TOXE=2n RDSMOD=1 RDW=120 RDWMIN=20 RSW=90 PRWG=0.5 PRWB=0.1 RSH=5 NRD=1 NRS=2 RGATEMOD=2 XRCRG1=10 XRCRG2=2", 27,
     {1, 1.1, 0, -0.2, 0.96, 0.05, 1.07},
     {0.0005065431204, 0.002398460227, -0.001216873005, -1.41e-12, 0.001569183452, -0.0008588535653, -0.002398460227},
     {0, 0, 0, -3.451819962e-15, 1.025877565e-15, -3.858188681e-15, 6.284131078e-15}},
    {"TYPE=-1 W=4u L=0.1u NF=2 TOXE=2n RGATEMOD=3 RSHG=10 RBODYMOD=2 RBPS0=60 RBPD0=70 RBPSL=0.1 RBPDW=0.2 RBSBX0=90 RBDBX0=80 CGSO=1e-10 CGDO=1e-10 IGCMOD=2 PIGCD=1", 100,
     {-1, -0.9, 0, -0.1, -0.87, -0.88, -0.13, -0.16, -0.19},
     {-0.001453605704, -0.0006, 0.001453605712, 0.00385, 0.0003883420041, 0.0002116579872, 0.00103201851, -0.001723093098, -0.003158925412},
     {-5.67165582e-16, 0, 3.109043416e-15, 0, -4.185569879e-15, -6.584159491e-16, 1.579594146e-15, 1.506339849e-15, -7.83826e-16}},
    {"W=2u L=0.1u TOXE=2n SA=0.2u SB=0.3u KU0=2e-8 KVSAT=0.3 KVTH0=1e-8 STK2=1e-9 LKVTH0=1e-7 LLODVTH=1 WPEMOD=1 SC=0.4u KVTH0WE=5e-3 KU0WE=2e-3 WEB=2 WEC=3", 27,
     {1, 0.8, 0, 0},
     {0.00124679918, 0, -0.001246799179, -1e-12},
     {2.004021588e-15, 3.842159896e-15, -3.314972167e-15, -2.531209317e-15}},
    {"W=3u L=0.12u TOXE=2n TEMPMOD=2 UTE=-1.2 KT1=-0.2 KT1L=2n KT2=0.03 AT=1e-3 UA1=2e-9 PRT=1e-3 RDSW=200 LVTH0=0.01 WU0=1e-4 PK2=0.002 BINUNIT=1 XL=-5n LINT=3n WINT=4n", 105,
     {1.1, 1, 0, 0},
     {0.002325724716, 0, -0.002325724714, -1.1e-12},
     {2.330184088e-15, 8.540717939e-15, -6.564260546e-15, -4.306641481e-15}},
    {"W=2u L=0.1u TOXE=2n TOXM=2.6n LPEB=4e-8 LPE0=5e-8 VTH0=0.3 VFB=0 MOBMOD=3 UA=1e-10 UC=1e-10 UCS=1.5 A1=-0.05 A2=0.9 PDIBLCB=-0.1 B0=1e-7 B1=1e-8 AGS=0.3", -20,
     {0.9, 0.15, 0, -0.3},
     {2.793584732e-07, 0, -2.793569732e-07, -1.5e-12},
     {4.583275096e-15, -1.600497961e-15, 7.245795238e-17, -3.055235088e-15}},
};

static double b4_furthest(const double *is, const double *known, int n, double least) {
    double most = least, off = 0;
    for (int k = 0; k < n; k++) most = fmax(most, 1e-6 * fabs(known[k]));
    for (int k = 0; k < n; k++) off = fmax(off, fabs(is[k] - known[k]) / fmax(fabs(known[k]), most));
    return off;
}

static void bsim4_known_test(void) {
    char err[300] = "";
    B4At at, up, down;
    for (int k = 0; k < (int)(sizeof B4_KNOWN / sizeof *B4_KNOWN); k++) {
        Bsim4 *b = bsim4_make(B4_KNOWN[k].given, B4_KNOWN[k].celsius + 273.15, err, sizeof err);
        const double *v = B4_KNOWN[k].v;
        int n = b ? bsim4_nodes(b) : 0;
        bool good = b && bsim4_point(b, v, NULL, NULL, at.i, at.g, at.q, at.c, NULL);
        double amps = good ? b4_furthest(at.i, B4_KNOWN[k].i, n, 1e-14) : NAN, coulombs = good ? b4_furthest(at.q, B4_KNOWN[k].q, n, 1e-22) : NAN;

        /* Each slope is that of its own current or charge: differences over three steps, whose error goes with the sixth power */
        double g_off = 0, c_off = 0, g_most = 0, c_most = 0, i_left = 0, q_left = 0, i_most = 0;
        static const double weight[] = {.75, -.15, 1. / 60};
        for (int by = 0; good && by < n; by++) {
            double di[BSIM4_MOST] = {0}, dq[BSIM4_MOST] = {0}, to[BSIM4_MOST];
            for (int j = 0; good && j < 3; j++) {
                memcpy(to, v, sizeof to);
                to[by] = v[by] + (j + 1) * 1e-4;
                good = bsim4_point(b, to, NULL, NULL, up.i, up.g, up.q, up.c, NULL);
                to[by] = v[by] - (j + 1) * 1e-4;
                good = good && bsim4_point(b, to, NULL, NULL, down.i, down.g, down.q, down.c, NULL);
                for (int r = 0; r < n; r++) di[r] += weight[j] * (up.i[r] - down.i[r]) / 1e-4, dq[r] += weight[j] * (up.q[r] - down.q[r]) / 1e-4;
            }
            for (int r = 0; r < n; r++) {
                g_off = fmax(g_off, fabs(di[r] - at.g[r * n + by])), g_most = fmax(g_most, fabs(di[r]));
                c_off = fmax(c_off, fabs(dq[r] - at.c[r * n + by])), c_most = fmax(c_most, fabs(dq[r]));
            }
            i_left += at.i[by], q_left += at.q[by], i_most = fmax(i_most, fabs(at.i[by]));
        }
        va_say(good && amps < 1e-6 && coulombs < 1e-6, "%.60s...: currents within %.1e and charges within %.1e of the published equations  %s",
               B4_KNOWN[k].given, amps, coulombs, err);
        va_say(good && g_off < 1e-7 * g_most && c_off < 1e-7 * c_most && fabs(i_left) < 1e-13 * i_most + 1e-24 && fabs(q_left) < 1e-27,
               "   its slopes are off by %.1e and %.1e of the largest; %.1e A and %.1e C left over", g_off / g_most, c_off / c_most, i_left, q_left);
        bsim4_free(b);
    }
}

static void bsim4_model_test(void) {
    char err[300] = "";
    B4At at, up, down;

    /* 0.9995964880 mA is what the equations of BSIM4.8.3 give for a card with nothing on it, 1 um wide and 0.18 um
       long, at 27 C with 1.8 V on drain and gate, with 1e-12 S across each junction of the body. */
    Bsim4 *n = bsim4_make("W=1u L=0.18u", 300.15, err, sizeof err);
    bool good = b4_at(n, 1.8, 1.8, 0, 0, &at);
    va_say(good && fabs(at.i[0] / 9.995964879695e-04 - 1) < 1e-9, "a card with nothing on it conducts %.10g A  %s", good ? at.i[0] : NAN, err);
    double flows = 0, charge = 0;
    for (int k = 0; good && k < BSIM4_PINS; k++) { flows += at.i[k]; charge += at.q[k]; }
    va_say(good && fabs(flows) < 1e-15 && fabs(charge) < 1e-27 && at.i[1] == 0,
           "what goes in comes out: %.2g A and %.2g C left over, %.2g A into the gate", flows, charge, good ? at.i[1] : NAN);

    /* The slopes it gives are those of its own currents and charges. */
    const double h = 1e-4;
    good = b4_at(n, 1.2, .9, 0, 0, &at) && b4_at(n, 1.2, .9 + h, 0, 0, &up) && b4_at(n, 1.2, .9 - h, 0, 0, &down);
    double gm = (up.i[0] - down.i[0]) / (2 * h), cgg = (up.q[1] - down.q[1]) / (2 * h);
    va_say(good && fabs(at.g[1] / gm - 1) < 1e-5 && fabs(at.c[BSIM4_PINS + 1] / cgg - 1) < 1e-5,
           "its slopes: %.8g S for %.8g by steps, %.8g F for %.8g", good ? at.g[1] : NAN, gm, good ? at.c[BSIM4_PINS + 1] : NAN, cgg);

    /* A channel is the same from either end. */
    good = b4_at(n, 1.8, 1.8, 0, 0, &at) && b4_at(n, 0, 1.8, 1.8, 0, &up);
    va_say(good && fabs(up.i[2] / at.i[0] - 1) < 1e-9 && fabs(up.q[2] / at.q[0] - 1) < 1e-9,
           "drain and source change places: %.10g and %.10g A", good ? at.i[0] : NAN, good ? up.i[2] : NAN);

    Bsim4 *same = bsim4_make("w = 1e-6 , l=180n", 300.15, err, sizeof err);
    good = b4_at(n, 1.8, 1.8, 0, 0, &at) && b4_at(same, 1.8, 1.8, 0, 0, &up);
    va_say(good && fabs(up.i[0] / at.i[0] - 1) < 1e-12, "1u is 1e-6 and 180n is 0.18u: %.10g A  %s", good ? up.i[0] : NAN, err);
    bsim4_free(same);

    /* DTEMP is how much hotter one transistor is than the circuit. */
    Bsim4 *warm = bsim4_make("W=1u L=0.18u DTEMP=40", 300.15, err, sizeof err), *all = bsim4_make("W=1u L=0.18u", 340.15, err, sizeof err);
    good = b4_at(warm, 1.8, 1.8, 0, 0, &at) && b4_at(all, 1.8, 1.8, 0, 0, &up) && b4_at(n, 1.8, 1.8, 0, 0, &down);
    va_say(good && at.i[0] == up.i[0] && at.i[0] < .99 * down.i[0], "40 K hotter than its circuit: %.6g A, as at that temperature  %s", good ? at.i[0] : NAN, err);
    bsim4_free(warm);
    bsim4_free(all);

    /* Hot, a channel carries less, and one that is off leaks more. */
    Bsim4 *hot = bsim4_make("W=1u L=0.18u", 400.15, err, sizeof err);
    good = b4_at(n, 1.8, 1.8, 0, 0, &at) && b4_at(hot, 1.8, 1.8, 0, 0, &up);
    bool off = b4_at(n, 1.8, 0, 0, 0, &at) && b4_at(hot, 1.8, 0, 0, 0, &down);
    va_say(good && off && up.i[0] < .9 * 9.995964879695e-04 && up.i[0] > 0 && down.i[0] > 10 * at.i[0] && at.i[0] > 0,
           "at 127 C: %.4g A on, and %.3g A off for %.3g at 27 C  %s", good ? up.i[0] : NAN, off ? down.i[0] : NAN, off ? at.i[0] : NAN, err);
    bsim4_free(hot);
    bsim4_free(n);

    Bsim4 *p = bsim4_make("TYPE=-1 W=1u L=0.18u", 300.15, err, sizeof err);
    good = b4_at(p, -1.8, -1.8, 0, 0, &at);
    flows = 0;
    for (int k = 0; good && k < BSIM4_PINS; k++) flows += at.i[k];
    va_say(good && at.i[0] < -1e-4 && at.i[0] > -1e-3 && fabs(flows) < 1e-15, "a P channel conducts the other way: %.6g A  %s", good ? at.i[0] : NAN, err);
    good = b4_at(p, -1.8, 0, 0, 0, &at);
    va_say(good && at.i[0] < 0 && at.i[0] > -1e-9, "and not with its gate at its source: %.3g A", good ? at.i[0] : NAN);
    bsim4_free(p);

    /* What a card can ask for inside the transistor */
    static const struct { const char *given, *nodes[3]; int count; } INNER[] = {
        {"W=1u L=0.18u RSH=10 NRD=5 NRS=5", {"di", "si", "si"}, 6},
        {"W=1u L=0.18u RGATEMOD=3", {"gi", "gm", "gm"}, 6},
        {"W=1u L=0.18u RBODYMOD=1", {"bi", "dbi", "sbi"}, 7},
    };
    for (int k = 0; k < 3; k++) {
        Bsim4 *b = bsim4_make(INNER[k].given, 300.15, err, sizeof err);
        va_say(b && bsim4_nodes(b) == INNER[k].count && b4_has(b, INNER[k].nodes[0]) && b4_has(b, INNER[k].nodes[1]) && b4_has(b, INNER[k].nodes[2]),
               "%s: %d nodes, with %s, %s and %s  %s", INNER[k].given, b ? bsim4_nodes(b) : 0, INNER[k].nodes[0], INNER[k].nodes[1], INNER[k].nodes[2], b ? "" : err);
        bsim4_free(b);
    }

    /* Each node but the source whose charge moves is one more thing a part carries from step to step, and a part
       that carries more than STORAGE_RATES steps without a second-order rule. A card with every resistance has
       ten nodes: it must stay within that. */
    Bsim4 *full = bsim4_make("W=1u L=0.18u RSH=20 NRD=2 NRS=2 RGATEMOD=3 RBODYMOD=1 RDSMOD=1 CGSO=2e-10 CGDO=2e-10 CJS=1e-3 CJD=1e-3",
                             300.15, err, sizeof err);
    int holding = 0;
    for (int k = 0; full && k < bsim4_nodes(full); k++) holding += k != 2 && bsim4_holds(full, k);
    va_say(full && bsim4_nodes(full) == 11 && holding > 0 && holding <= STORAGE_RATES,
           "a card with every resistance inside: %d nodes, %d of them with a charge to follow  %s", full ? bsim4_nodes(full) : 0, holding, full ? "" : err);

    /* The charges by themselves, in one run of the model, are those of the full answer, at nodes inside too and
       with every node at a voltage of its own. Asked again, they are the same to the bit. */
    double apart = 0, most = 0;
    bool alike = full != NULL;
    for (int bias = 0; alike && bias < 3; bias++) {
        double v[BSIM4_MOST] = {1.8 - .7 * bias, .4 + .6 * bias, .1 * bias, -.2 * bias}, q[BSIM4_MOST], again[BSIM4_MOST];
        for (int k = BSIM4_PINS; k < bsim4_nodes(full); k++) v[k] = .15 * (k - 3) + .2 * bias;
        alike = bsim4_point(full, v, NULL, NULL, at.i, at.g, at.q, at.c, NULL) && bsim4_charge(full, v, q) && bsim4_charge(full, v, again);
        for (int k = 0; alike && k < bsim4_nodes(full); k++) {
            apart = fmax(apart, fabs(q[k] - at.q[k]));
            most = fmax(most, fabs(at.q[k]));
            alike = q[k] == again[k];
        }
    }
    va_say(alike && most > 1e-16 && apart < 1e-9 * most, "its charges alone: within %.1e C of the full answer, of up to %.3e C", apart, most);
    bsim4_free(full);

    static const struct { const char *given, *words; } NO[] = {
        {"W=1u L=0.18u FOO=1", "FOO"}, {"W=abc", "abc"}, {"W=1u L=0.18u TOXE=-1n", "TOXE"}, {"W=1u L=0.18u MTRLMOD=1", "MTRLMOD"}, {"W=1u L=0.18u TRNQSMOD=1", "TRNQSMOD"},
        {"W=1u L=0.18u VTH0=nan", "nan"}, {"W=1u L=0.18u VTH0=1e999", "1e999"}, {"W=1u L=0.18u NF=3e9", "finger"}, {"W=1u L=0.18u XJ=-1e-7", "no number"},
    };
    for (int k = 0; k < (int)(sizeof NO / sizeof *NO); k++) {
        Bsim4 *b = bsim4_make(NO[k].given, 300.15, err, sizeof err);
        va_say(!b && strstr(err, NO[k].words), "%s is turned down: %s", NO[k].given, b ? "it was taken" : err);
        bsim4_free(b);
    }
    va_say(bsim4_knows("vth0") && bsim4_knows("NF") && bsim4_knows("type") && !bsim4_knows("vto"), "it knows its own parameters");
}

/* Newton's method asks for voltages no transistor would stand, and cards say things nobody measured. There is an answer
   to all of it, or a reason why not. */
static void bsim4_extreme_test(void) {
    char err[300] = "";
    B4At at, other;
    static const struct { const char *given; double celsius, d, g, most; } FAR[] = {
        {"", 27, 5, -100, 1e-9}, {"", -40, 1.8, -40, 1e-9}, {"VTL=2e5", 27, 1.8, -15, 1e-9}, {"VTL=2e5 CVCHARGEMOD=1 MINVCV=.3", -40, 100, -100, 1e-9},
        {"TYPE=-1 VTH0=-.3 VFB=.55", -40, -1.8, 60, 1e-9}, {"", 27, 100, 100, 1e3}, {"PDITS=.1 PDITSD=2", 27, 400, 1.8, 1e4}, {"DVTP0=1e-7 DVTP1=-2", 27, 400, 1.8, 1e4},
        {"DVT0=0 DVT1=0", 27, 1.8, 1.8, 1}, {"MOBMOD=2 VTH0=.4 VFB=.5 UA=1e-11", 27, 1.8, .1, 1e-3}, {"MOBMOD=3 VTH0=.4 VFB=.5 UA=1e-11", 27, 1.8, .1, 1e-3},
    };
    for (int k = 0; k < (int)(sizeof FAR / sizeof *FAR); k++) {
        char card[120];
        snprintf(card, sizeof card, "W=1u L=0.18u %s", FAR[k].given);
        Bsim4 *b = bsim4_make(card, FAR[k].celsius + 273.15, err, sizeof err);
        bool good = b4_at(b, FAR[k].d, FAR[k].g, 0, 0, &at) && b4_at(b, 0, FAR[k].g, FAR[k].d, 0, &other);
        va_say(good && fabs(at.i[0]) < FAR[k].most && fabs(other.i[2]) < FAR[k].most, "%s at %g V with its gate at %g V, %g C: %.3g A  %s",
               card, FAR[k].d, FAR[k].g, FAR[k].celsius, good ? at.i[0] : NAN, err);
        bsim4_free(b);
    }

    /* A junction gives way at BVD, whatever that is: .3 V beyond it the same current flows at 5 V and at 60. */
    static const double GIVES[] = {5, 17.5, 19, 25, 60};
    double amps[5] = {0};
    bool good = true;
    for (int k = 0; good && k < 5; k++) {
        char card[120];
        snprintf(card, sizeof card, "W=1u L=0.18u AD=1p PD=2u DIOMOD=2 BVD=%g", GIVES[k]);
        Bsim4 *b = bsim4_make(card, 300.15, err, sizeof err);
        good = b4_at(b, GIVES[k] + .3, 0, 0, 0, &at) && b4_at(b, GIVES[k] + 3, 0, 0, 0, &other) && other.i[3] < -1;
        amps[k] = -at.i[3] - 1e-12 * (GIVES[k] + .3);
        bsim4_free(b);
    }
    va_say(good && amps[0] > 1e-12 && fabs(amps[2] / amps[0] - 1) < 1e-6 && fabs(amps[3] / amps[0] - 1) < 1e-6 && fabs(amps[4] / amps[0] - 1) < 1e-6,
           "a junction .3 V past its breakdown: %.4g, %.4g, %.4g and %.4g A for 5, 19, 25 and 60 V  %s", amps[0], amps[2], amps[3], amps[4], err);

    /* What no transistor can have is taken as the nearest that it can, and named */
    static const struct { const char *given, *like, *words; } NEAR[] = {
        {"MOBMOD=9", "", "MOBMOD"}, {"CAPMOD=7", "", "CAPMOD"}, {"TEMPMOD=-1", "", "TEMPMOD"}, {"A2=0", "A2=.01", "A2"}, {"A1=.1 A2=1.5", "", "A2"},
        {"MOBMOD=4 UA=2e-9", "UA=2e-9", "MOBMOD"},
    };
    for (int k = 0; k < (int)(sizeof NEAR / sizeof *NEAR); k++) {
        char card[2][120];
        snprintf(card[0], sizeof card[0], "W=1u L=0.18u %s", NEAR[k].given);
        snprintf(card[1], sizeof card[1], "W=1u L=0.18u %s", NEAR[k].like);
        Bsim4 *a = bsim4_make(card[0], 330, err, sizeof err), *b = bsim4_make(card[1], 330, err, sizeof err);
        good = b4_at(a, 1.8, 1.8, 0, 0, &at) && b4_at(b, 1.8, 1.8, 0, 0, &other);
        va_say(good && at.i[0] == other.i[0] && at.q[1] == other.q[1] && strstr(bsim4_note(a), NEAR[k].words) && !*bsim4_note(b), "%s: %.6g A, and a note: %s  %s",
               NEAR[k].given, good ? at.i[0] : NAN, a ? bsim4_note(a) : "", err);
        bsim4_free(a);
        bsim4_free(b);
    }

    /* A short-channel effect that does not fade along the channel has no size. The card is taken, and says so */
    static const struct { const char *given, *words; } ENDLESS[] = {
        {"DVT1=0", "DVT1=0 "}, {"DVT0W=.1 DVT1W=0", "DVT1W=0 "}, {"DROUT=0 DSUB=.5", "DROUT=0 "}, {"DSUB=0", "DSUB=0 "},
        {"DVT0=0 DVT1=0", ""}, {"DVT1W=0", ""}, {"PDIBLC1=0 DROUT=0 DSUB=.5", ""}, {"ETA0=0 ETAB=0 DSUB=0", ""},
    };
    for (int k = 0; k < (int)(sizeof ENDLESS / sizeof *ENDLESS); k++) {
        char card[120];
        snprintf(card, sizeof card, "W=1u L=0.18u %s", ENDLESS[k].given);
        Bsim4 *b = bsim4_make(card, 300.15, err, sizeof err);
        const char *note = b ? bsim4_note(b) : err;
        va_say(b && (*ENDLESS[k].words ? strstr(note, ENDLESS[k].words) == note : !*note), "%s: %s", ENDLESS[k].given, *note ? note : "nothing to say");
        bsim4_free(b);
    }
}

/* What the model says flows into the drain of a transistor without inner nodes, at the volts of these nets */
static double b4_drain(const VaBench *b, const char *given, const char *d, const char *g, const char *s, const char *body) {
    char err[300];
    B4At at;
    Bsim4 *m = bsim4_make(given, g_environment.temperature + 273.15, err, sizeof err);
    bool good = b4_at(m, va_volts(b, d), va_volts(b, g), va_volts(b, s), va_volts(b, body), &at);
    bsim4_free(m);
    return good ? at.i[0] : NAN;
}

#define B4_INVERTER(n_more, p_more) \
    "N1 out in 0 0 VA bsim4 W 1u L 0.18u" n_more "\nN2 out in vdd vdd VA bsim4 TYPE -1 W 2u L 0.18u" p_more "\n"

static void bsim4_rest_test(void) {
    VaBench b;
    bool good = va_bench(&b, "V1 in 0 1.8\nR1 in d 1k\nV2 g 0 1.2\nN1 d g 0 0 VA bsim4 W 1u L 0.18u\n");
    double vd = good ? va_volts(&b, "d") : NAN, amps = good ? b4_drain(&b, "W=1u L=0.18u", "d", "g", "0", "0") : NAN;
    va_say(good && vd > .2 && vd < 1.7 && fabs((1.8 - vd) / 1e3 / amps - 1) < 1e-6, "an N channel under 1 k: %.6f V, %.9g A in and %.9g A down  %s", vd, (1.8 - vd) / 1e3, amps, b.err);

    /* Its values are a text the panel edits: a wider channel conducts more, and a name BSIM4 does not have is
       turned down with the transistor left as it was. */
    Component *wide = good ? (Component *)va_called(&b, "N1") : NULL;
    char said[200] = "";
    bool taken = false, refused = false;
    double wider = NAN, kept = NAN;
    if (wide) {
        snprintf(wide->props.va.given, sizeof wide->props.va.given, "W=2u L=0.18u");
        taken = va_ready(wide, said, sizeof said) && va_bench_rest(&b);
        wider = taken ? va_volts(&b, "d") : NAN;
        char was[sizeof wide->props.va.given];
        memcpy(was, wide->props.va.given, sizeof was);
        snprintf(wide->props.va.given, sizeof wide->props.va.given, "W=2u L=0.18u FOO=1");
        refused = !va_ready(wide, said, sizeof said);
        memcpy(wide->props.va.given, was, sizeof was);
        kept = refused && va_ready(wide, b.err, sizeof b.err) && va_bench_rest(&b) ? va_volts(&b, "d") : NAN;
    }
    va_say(taken && wider < vd - .1 && refused && strstr(said, "FOO") && kept == wider,
           "made twice as wide in the panel: %.6f V, from %.6f, and a wrong name is turned down: %s  %s", wider, vd, said, b.err);

    /* What the panel shows below the values: nothing, or what there is to know. It goes when the reason does. */
    if (wide) {
        bool quiet = !*va_note(wide);
        snprintf(wide->props.va.given, sizeof wide->props.va.given, "W=2u L=0.18u MOBMOD=9 DVT1=0");
        taken = va_ready(wide, said, sizeof said);
        snprintf(said, sizeof said, "%s", va_note(wide));
        snprintf(wide->props.va.given, sizeof wide->props.va.given, "W=2u L=0.18u");
        va_say(quiet && taken && strstr(said, "MOBMOD=9") && strstr(said, "DVT1=0") && !strchr(said, '\n') && va_ready(wide, b.err, sizeof b.err) && !*va_note(wide),
               "the note in the panel: %s  %s", said, b.err);
    }
    va_bench_close(&b);

    good = va_bench(&b, "V1 vdd 0 1.8\nR1 d 0 1k\nV2 g 0 0.6\nN1 d g vdd vdd VA bsim4 TYPE -1 W 2u L 0.18u\n");
    vd = good ? va_volts(&b, "d") : NAN;
    amps = good ? b4_drain(&b, "TYPE=-1 W=2u L=0.18u", "d", "g", "vdd", "vdd") : NAN;
    va_say(good && vd > .05 && vd < 1.7 && fabs(vd / 1e3 / -amps - 1) < 1e-6, "a P channel over 1 k: %.6f V, %.9g A out and %.9g A down  %s", vd, vd / 1e3, -amps, b.err);
    va_bench_close(&b);

    /* M 3 is three of them side by side, inside as well as at the pins. */
    static const char *const CARD[] = {"", " RSH 10 NRD 5 NRS 5 RGATEMOD 1 RSHG 5"};
    for (int k = 0; k < 2; k++) {
        char net[600];
        snprintf(net, sizeof net, "V1 in 0 1.8\nR1 in a 300\nR2 in b 300\nV2 g 0 1.2\nN1 a g 0 0 VA bsim4 W 1u L 0.18u M 3%s\n"
                 "N2 b g 0 0 VA bsim4 W 1u L 0.18u%s\nN3 b g 0 0 VA bsim4 W 1u L 0.18u%s\nN4 b g 0 0 VA bsim4 W 1u L 0.18u%s\n", CARD[k], CARD[k], CARD[k], CARD[k]);
        good = va_bench(&b, net);
        double one = good ? va_volts(&b, "a") : NAN, three = good ? va_volts(&b, "b") : NAN;
        va_say(good && one > .2 && one < 1.7 && fabs(one - three) < 1e-7, "M 3 is three side by side%s: %.9f and %.9f V  %s", k ? ", with nodes inside" : "", one, three, b.err);
        va_bench_close(&b);
    }

    /* A sheet resistance puts 50 ohm in each lead, behind a node inside. The same with the resistors outside: */
    good = va_bench(&b, "V1 in 0 1.8\nV2 g 0 1.5\nR1 in a 200\nN1 a g as 0 VA bsim4 W 5u L 0.18u RSH 10 NRD 5 NRS 5\nR2 as 0 1\n"
                        "R3 in b 200\nR4 b bd 50\nN2 bd g bs 0 VA bsim4 W 5u L 0.18u\nR5 bs bm 50\nR6 bm 0 1\n");
    double in = good ? va_volts(&b, "a") : NAN, out = good ? va_volts(&b, "b") : NAN;
    va_say(good && in > .2 && in < 1.7 && fabs(in - out) < 1e-6, "leads of 50 ohm inside it, and outside it: %.9f and %.9f V  %s", in, out, b.err);
    va_bench_close(&b);

    static const struct { double in, low, high; } TURN[] = {{0, 1.79, 1.8001}, {1.8, -1e-4, .01}, {.8, .05, 1.75}};
    for (int k = 0; k < 3; k++) {
        char net[400];
        snprintf(net, sizeof net, "V1 vdd 0 1.8\nV2 in 0 %g\n" B4_INVERTER("", ""), TURN[k].in);
        good = va_bench(&b, net);
        out = good ? va_volts(&b, "out") : NAN;
        va_say(good && out > TURN[k].low && out < TURN[k].high, "an inverter with %g V in: %.6f V out  %s", TURN[k].in, out, b.err);
        va_bench_close(&b);
    }
}

static const char B4_DECK[] =
    "* an inverter\n"
    "V1 vdd 0 1.8\n"
    "V2 in 0 0.8\n"
    "M1 out in 0 0 nch W=1u L=0.18u\n"
    "M2 out in vdd vdd pch W=2u L=0.18u\n"
    ".model nch nmos (level=%d vth0=0.4 toxe=4n)\n"
    ".model pch pmos (level=%d vth0=-0.42 toxe=4n%s)\n"
    ".end\n";

static void bsim4_deck_test(void) {
    VaBench b;
    char net[700];
    snprintf(net, sizeof net, "V1 vdd 0 1.8\nV2 in 0 0.8\n" B4_INVERTER(" VTH0 0.4 TOXE 4n", " VTH0 -0.42 TOXE 4n"));
    bool good = va_bench(&b, net);
    double want = good ? va_volts(&b, "out") : NAN;
    va_say(good && want > .05 && want < 1.75, "an inverter with its values on the lines of its transistors: %.9f V  %s", want, b.err);
    va_bench_close(&b);

    static const struct { int n, p; const char *more, *what; } CARD[] = {
        {14, 14, "", "LEVEL=14"}, {54, 54, "", "LEVEL=54"}, {8, 8, " version=4.8", "LEVEL=8 with TOXE"},
        {54, 54, " type=p", "LEVEL=54 with its channel named as well"}, {54, 54, " rdsw=nosuch", "LEVEL=54 with a value that cannot be read"},
    };
    for (int k = 0; k < (int)(sizeof CARD / sizeof *CARD); k++) {
        snprintf(net, sizeof net, B4_DECK, CARD[k].n, CARD[k].p, CARD[k].more);
        good = va_bench(&b, net);
        double got = good ? va_volts(&b, "out") : NAN;
        const Component *m = good ? va_called(&b, "Nva.M1") : NULL;
        va_say(good && m && m->type == COMP_VA && got == want, "the same from cards of %s: %.9f V  %s", CARD[k].what, got, b.err);
        va_bench_close(&b);
    }

    /* A line out of a layout says more than a part has room for. It counts all the same. */
    static const char LONG[] = "W=1.2345678901234u L=0.18012345678901u AD=1.2345678901234p AS=1.2345678901234p PD=3.2345678901234u PS=3.2345678901234u "
                               "NRD=0.12345678901234 NRS=0.12345678901234 SA=1.2345678901234u SB=1.2345678901234u SD=0.2345678901234u NF=1 "
                               "DELVTO=0.012345678901234 MULU0=1.0123456789012 RGATEMOD=0 RBODYMOD=0 GEOMOD=0 SCA=0.12345678901234 SCB=0.12345678901234 "
                               "RBPB=50.123456789012 RBPD=50.123456789012 RBPS=50.123456789012";
    char err[300] = "";
    B4At at;
    snprintf(net, sizeof net, "V1 in 0 1.8\nR1 in d 1k\nV2 g 0 1.8\nM1 d g 0 0 out %s\n.model out nmos (level=54 vth0=0.4)\n", LONG);
    good = va_bench(&b, net);
    snprintf(net, sizeof net, "VTH0=0.4 %s", LONG);
    Bsim4 *whole = bsim4_make(net, g_environment.temperature + 273.15, err, sizeof err);
    double vd = good ? va_volts(&b, "d") : NAN;
    good = good && b4_at(whole, vd, 1.8, 0, 0, &at);
    va_say(good && vd < 1.7 && fabs((1.8 - vd) / 1e3 / at.i[0] - 1) < 1e-6, "a line with %d characters of values: %.9g A for %.9g  %s%s",
           (int)strlen(LONG), (1.8 - vd) / 1e3, good ? at.i[0] : NAN, b.err, err);
    va_bench_close(&b);
    bsim4_free(whole);

    /* LEVEL=8 is BSIM3 to some programs and BSIM4 to others. A card meant as BSIM4 has TOXE where one of BSIM3
       has TOX. */
    good = va_bench(&b, "V1 d 0 1.8\nV2 g 0 1.8\nM1 d g 0 0 old W=1u L=0.35u\n.model old nmos (level=8 tox=7n vth0=0.5)\n");
    const Component *m = good ? va_called(&b, "M1") : NULL;
    va_say(good && m && m->type == COMP_MOS_BSIM3, "a card of LEVEL=8 with TOX stays BSIM3  %s", b.err);
    va_bench_close(&b);

    good = va_bench(&b, "V1 d 0 1.8\nV2 g 0 1.8\nM1 d g 0 0 lag W=1u L=0.18u\n.model lag nmos (level=14 trnqsmod=1)\n");
    va_say(!good && strstr(b.err, "TRNQSMOD"), "a card that asks for what is not built is turned down: %s", b.err);
    va_bench_close(&b);
    good = va_bench(&b, "V1 d 0 1.8\nV2 g 0 1.8\nN7 d g 0 0 VA bsim4 W 1u L 0.18u VTO 1\n");
    va_say(!good && strstr(b.err, "N7") && strstr(b.err, "VTO"), "a parameter of another model: %s", b.err);
    va_bench_close(&b);
    good = va_bench(&b, "V1 d 0 1.8\nV2 g 0 1.8\nN7 d g 0 VA bsim4 W 1u L 0.18u\n");
    va_say(!good && strstr(b.err, "N7"), "a transistor without its body: %s", b.err);
    va_bench_close(&b);
}

static void bsim4_move_test(void) {
    VaBench b;
    char err[300] = "";
    /* A gate of 10 um2 behind 100 k. The charge that came through the resistor is the charge the model says the gate
       holds. Drain, source and body are at ground, and nothing flows into a gate that stands still. */
    static const char GATE[] = "W=10u L=1u";
    Bsim4 *m = bsim4_make(GATE, g_environment.temperature + 273.15, err, sizeof err);
    bool good = va_bench(&b, "V1 in 0 PULSE(0 1.8 1n 1n 1n 20n 100n)\nR1 in g 100k\nN1 0 g 0 0 VA bsim4 W 10u L 1u\n");
    B4At at;
    double came = 0, worst = 0, most = 0, start = 0, amps = 0, top = 0;
    good = good && b4_at(m, 0, va_volts(&b, "g"), 0, 0, &at);
    if (good) {
        start = at.q[1];
        simulation_set_time_step(b.s, 1e-10);
        b.s->adaptive_enabled = true;
        amps = (va_volts(&b, "in") - va_volts(&b, "g")) / 1e5;
    }
    for (int k = 0; good && k < 600; k++) {
        good = simulation_step(b.s) && b4_at(m, 0, va_volts(&b, "g"), 0, 0, &at);
        double now = (va_volts(&b, "in") - va_volts(&b, "g")) / 1e5;
        came += (amps + now) / 2 * 1e-10;
        amps = now;
        worst = fmax(worst, fabs(came - (at.q[1] - start)));
        most = fmax(most, fabs(at.q[1] - start));
        top = fmax(top, va_volts(&b, "g"));
    }
    va_say(good && top > 1.2 && most > 1e-13 && worst < 1e-4 * most && fabs(va_volts(&b, "g")) < 1e-2,
           "a gate charged and let go: up to %.3f V and %.4g C, at most %.2g C from what came through the resistor  %s%s", top, most, worst, b.err, err);
    va_bench_close(&b);
    bsim4_free(m);

    /* Three inverters in a ring, each with 1 pF to drive. Halving the step must not move the period. */
    static const char RING[] =
        "V1 vdd 0 1.8\nI1 0 a PULSE(0 200u 0 100p 100p 2n 1)\nC1 a 0 1p\nC2 b 0 1p\nC3 c 0 1p\n"
        "N1 a c 0 0 VA bsim4 W 1u L 0.18u\nN2 a c vdd vdd VA bsim4 TYPE -1 W 2u L 0.18u\n"
        "N3 b a 0 0 VA bsim4 W 1u L 0.18u\nN4 b a vdd vdd VA bsim4 TYPE -1 W 2u L 0.18u\n"
        "N5 c b 0 0 VA bsim4 W 1u L 0.18u\nN6 c b vdd vdd VA bsim4 TYPE -1 W 2u L 0.18u\n";
    double period[2] = {0, 0}, high = 0, low = 2, drift = 0;
    for (int pass = 0; pass < 2; pass++) {
        double step = pass ? 5e-11 : 1e-10, before = 0, then = 0, first = 0, last = 0;
        int rises = 0;
        good = va_bench(&b, RING);
        if (good) {
            simulation_set_time_step(b.s, step);
            b.s->adaptive_enabled = true;
            before = va_volts(&b, "a");
        }
        /* The P channel has its source and body on one net, which no other pin of it is on, and none at ground:
           what flows into each of its nets can be told apart. */
        const Component *pmos = good ? va_called(&b, "N2") : NULL;
        while (good && b.s->time < 2e-7) {
            good = simulation_step(b.s);
            double v = va_volts(&b, "a");
            if (b.s->time > 6e-8) {
                high = fmax(high, v);
                low = fmin(low, v);
                if (before < .9 && v >= .9) {
                    last = b.s->time - (b.s->time - then) * (v - .9) / (v - before);
                    if (!rises++) first = last;
                }
                double sum = 0;
                for (int pin = 0; pmos && pin < 4; pin++) sum += pmos->terminal_current[pin];
                drift = fmax(drift, fabs(sum));
            }
            before = v;
            then = b.s->time;
        }
        if (good && rises > 2) period[pass] = (last - first) / (rises - 1);
        va_say(good && rises > 4, "a ring of three inverters at steps of %g ps: %d turns of %.5g ns, between %.3f and %.3f V  %s", step * 1e12, rises, period[pass] * 1e9, low, high, b.err);
        va_bench_close(&b);
    }
    va_say(period[0] > 0 && fabs(period[1] / period[0] - 1) < 2e-3 && high > 1.7 && low < .1,
           "its period with the step halved: %.6g and %.6g ns", period[0] * 1e9, period[1] * 1e9);
    va_say(period[0] > 0 && drift < 1e-12, "what flows into the pins of a transistor adds up to nothing while it switches: %.2g A", drift);

    /* With resistance in every lead a transistor has seven charges to follow, some of them a thousandth of the
       others. Where such a charge goes next is guessed from the last three steps, and each of those is known
       only as closely as Newton left it. Taken for a jump, that sent every third step back to an eighth: 10.8
       steps a sample. With Newton's noise allowed for it was 5.8. The rest were the trapezoid's own swings on the
       stiff nodes inside, which the average over a step does not have, and misses of the small charges that are
       nothing next to the large ones of the same transistor: 2.5 with both seen for what they are, 3.1 and 3.6
       with one of them put back. */
#define B4_LEADS " TOXE 4n RSH 20 RGATEMOD 1 RSHG 30 RBODYMOD 1 RDSMOD 1 CGSO 2e-10 CGDO 2e-10 CJS 1e-3 CJD 1e-3 CJSWS 2e-10 CJSWD 2e-10"
#define B4_N " VA bsim4 W 1u L 0.18u VTH0 0.4 AD 0.5p AS 0.5p PD 3u PS 3u NRD 2 NRS 2" B4_LEADS "\n"
#define B4_P " VA bsim4 TYPE -1 W 2u L 0.18u VTH0 -0.42 AD 1p AS 1p PD 5u PS 5u NRD 1 NRS 1" B4_LEADS "\n"
    good = va_bench(&b, "V1 vdd 0 1.8\nI1 0 a PULSE(0 200u 0 20p 20p 200p 1)\nC1 a 0 50f\nC2 b 0 50f\nC3 c 0 50f\n"
                        "N1 a c 0 0" B4_N "N2 a c vdd vdd" B4_P "N3 b a 0 0" B4_N "N4 b a vdd vdd" B4_P
                        "N5 c b 0 0" B4_N "N6 c b vdd vdd" B4_P);
#undef B4_LEADS
#undef B4_N
#undef B4_P
    int samples = 0, turns = 0;
    double was = 0, began = 0, ended = 0, prior = 0;
    if (good) {
        simulation_set_time_step(b.s, 1e-11);
        b.s->adaptive_enabled = true;
        was = va_volts(&b, "a");
    }
    unsigned long from = good ? b.s->integration_steps : 0;
    for (; good && samples < 800; samples++) {
        good = simulation_step(b.s);
        double v = va_volts(&b, "a");
        if (b.s->time > 2e-9 && was < .9 && v >= .9) {
            ended = b.s->time - (b.s->time - prior) * (v - .9) / (v - was);
            if (!turns++) began = ended;
        }
        was = v;
        prior = b.s->time;
    }
    double each = good && samples ? (double)(b.s->integration_steps - from) / samples : 0;
    double turn = turns > 1 ? (ended - began) / (turns - 1) : 0;
    va_say(good && turns > 4 && turn > 8e-10 && turn < 9.5e-10 && each < 3,
           "a ring with resistance in every lead: %d turns of %.4g ps in %.1f steps a sample  %s", turns, turn * 1e12, each, b.err);
    va_bench_close(&b);
}

static void bsim4_file_test(void) {
    static const char *const NAMES[] = {"bsim4_test.circ", "bsim4_test.json"};
    VaBench b, again;
    char net[700];
    for (int k = 0; k < 2; k++) {
        va_forget();
        snprintf(net, sizeof net, B4_DECK, 14, 54, "");
        bool good = va_bench(&b, net);
        double out = good ? va_volts(&b, "out") : NAN;
        good = good && file_save_circuit(b.c, NAMES[k]);
        va_bench_close(&b);
        /* As a new start of the program finds it */
        va_forget();
        memset(&again, 0, sizeof again);
        again.c = circuit_create();
        good = good && file_load_circuit(again.c, NAMES[k]) && va_bench_rest(&again);
        double back = good ? va_volts(&again, "out") : NAN;
        va_say(good && out > .05 && out < 1.75 && out == back, "saved as %s and loaded: %.9f V, was %.9f  %s", strrchr(NAMES[k], '.'), back, out, again.err);
        va_bench_close(&again);
        remove(NAMES[k]);
    }
}

static int bsim4_test(void) {
    va_checks = va_fails = 0;
    printf("bsim4-test: the BSIM4 MOSFET\n\n");
    va_forget();
    bsim4_known_test();
    bsim4_model_test();
    bsim4_extreme_test();
    bsim4_rest_test();
    bsim4_deck_test();
    bsim4_move_test();
    bsim4_file_test();
    va_forget();
    printf("\nbsim4-test: %d checks, %d failed\n", va_checks, va_fails);
    return va_fails != 0;
}

#endif // BSIM4_TEST_H
