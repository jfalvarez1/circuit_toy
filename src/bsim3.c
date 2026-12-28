/**
 * Circuit Playground - BSIM3 version 3.2. The names of the quantities are the manual's, so the two can be
 * read side by side. Every number carries its slopes by the three terminal voltages, so current, charge and
 * what Newton needs come out of one set of equations.
 */
#include "bsim3.h"
#include "crew.h"

#include "types.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#define EPS_OX 3.453133e-11
#define EPS_SI 1.03594e-10
#define ELECTRON 1.60219e-19
#define BOLTZMANN 8.617087e-5       /* V/K */
#define FARTHEST 34.0               /* exponents are held between minus this and this */
#define LEAST 1.713908431e-15       /* exp(-FARTHEST) */
#define MOST 5.834617425e14

/* ---- numbers with slopes ---- */

typedef struct { double v, by[3]; } Num;

static Num num(double v) { return (Num){v, {0}}; }

/* A function of a, whose value and slope there are known */
static Num via(Num a, double v, double slope) {
    return (Num){v, {slope * a.by[0], slope * a.by[1], slope * a.by[2]}};
}

static Num mix(Num a, double ka, Num b, double kb, double v) {
    Num r = {v, {0}};
    for (int i = 0; i < 3; i++) r.by[i] = ka * a.by[i] + kb * b.by[i];
    return r;
}

static Num add(Num a, Num b) { return mix(a, 1, b, 1, a.v + b.v); }
static Num sub(Num a, Num b) { return mix(a, 1, b, -1, a.v - b.v); }
static Num mul(Num a, Num b) { return mix(a, b.v, b, a.v, a.v * b.v); }
static Num over(Num a, Num b) { return mix(a, 1 / b.v, b, -a.v / (b.v * b.v), a.v / b.v); }
static Num plus(Num a, double k) { a.v += k; return a; }
static Num times(Num a, double k) { return via(a, a.v * k, k); }
static Num less(double k, Num a) { return via(a, k - a.v, -1); }
static Num root(Num a) { double r = sqrt(a.v); return via(a, r, r > 0 ? .5 / r : 0); }
static Num expo(Num a) { double r = exp(a.v); return via(a, r, r); }
static Num logn(Num a) { return via(a, log(a.v), 1 / a.v); }
static Num square(Num a) { return via(a, a.v * a.v, 2 * a.v); }

/* `plain` down to x = from, and below it (a + b x) / (c + d x), which stays clear of zero */
static Num bent(Num x, double from, Num plain, double a, double b, double c, double d) {
    return x.v >= from ? plain : over(plus(times(x, b), a), plus(times(x, d), c));
}

/* v up to `most`, and `most` from there on, rounded over about the root of `soft` */
static Num at_most(Num v, Num most, double soft) {
    Num gap = plus(sub(most, v), -soft);
    return sub(most, times(add(gap, root(add(square(gap), times(most, 4 * soft)))), .5));
}

/* e^x (1 + 2 e^x), how much the ends of a channel reach into its middle */
static Num reach(Num x) {
    Num e = x.v > -FARTHEST ? expo(x) : num(LEAST);
    return mul(e, plus(times(e, 2), 1));
}

static double reach_of(double x) { return reach(num(x)).v; }

/* ---- the card ---- */

static const struct { const char *name; size_t at; double value; } values[] = {
#define X(name, value) {#name, offsetof(Bsim3Card, name), value},
    BSIM3_VALUES(X)
#undef X
};

const char *bsim3_name(int k) {
    return k >= 0 && k < (int)(sizeof values / sizeof *values) ? values[k].name : NULL;
}

void bsim3_defaults(Bsim3Card *card) {
    for (size_t i = 0; i < sizeof values / sizeof *values; i++)
        *(double *)((char *)card + values[i].at) = values[i].value;
}

double *bsim3_value(Bsim3Card *card, const char *name) {
    static const char *const older[][2] = {
        {"PDIBL1", "PDIBLC1"}, {"PDIBL2", "PDIBLC2"}, {"PDIBLB", "PDIBLCB"}, {"NPEAK", "NCH"}, {"VTHO", "VTH0"},
        {"UO", "U0"}, {"VTO", "VTH0"}};
    for (size_t i = 0; i < sizeof older / sizeof *older; i++) if (!_stricmp(older[i][0], name)) name = older[i][1];
    for (size_t i = 0; i < sizeof values / sizeof *values; i++)
        if (!_stricmp(values[i].name, name)) return (double *)((char *)card + values[i].at);
    return NULL;
}

static double or_else(double value, double otherwise) { return value == BSIM3_UNSET ? otherwise : value; }

static double narrowing(double w, double l, double base, double byl, double nl, double byw, double nw, double both) {
    double tl = pow(l, nl), tw = pow(w, nw);
    return base + byl / tl + byw / tw + both / (tl * tw);
}

void bsim3_size(const Bsim3Card *c, double w, double l, double *weff, double *leff) {
    *weff = w - 2 * narrowing(w, l, c->WINT, c->WL, c->WLN, c->WW, c->WWN, c->WWL);
    *leff = l - 2 * narrowing(w, l, c->LINT, c->LL, c->LLN, c->LW, c->LWN, c->LWL);
}

/* What depends on the card, the size and the temperature, and not on the voltages */
typedef struct {
    double weff, leff, wcv, lcv, cox, vtm, warm;
    double phi, sqrt_phi, xdep0, litl, vbi, cdep0, ldeb, acde, factor1, vbsc;
    double k1, k1ox, k2ox, vth0, vfb, vfbzb, theta0, theta_rout;
    double ua, ub, uc, u0, vsat, rds0, ngate, abulk_cv;
    double cgso, cgdo, cgbo;
} Fixed;

static double band_gap(double kelvin) { return 1.16 - 7.02e-4 * kelvin * kelvin / (kelvin + 1108); }

static bool prepare(const Bsim3Card *c, bool pmos, double w, double l, double kelvin, Fixed *f) {
    double sign = pmos ? -1 : 1, tnom = c->TNOM + 273.15, vt0 = BOLTZMANN * tnom, ratio = kelvin / tnom;
    f->warm = ratio - 1;
    f->vtm = BOLTZMANN * kelvin;
    f->cox = EPS_OX / c->TOX;
    double ni = 1.45e10 * pow(tnom / 300.15, 1.5) * exp(21.5565981 - band_gap(tnom) / (2 * vt0));

    double shorter = narrowing(w, l, c->LINT, c->LL, c->LLN, c->LW, c->LWN, c->LWL);
    double narrower = narrowing(w, l, c->WINT, c->WL, c->WLN, c->WW, c->WWN, c->WWL);
    double dlc = or_else(c->DLC, c->LINT), dwc = or_else(c->DWC, c->WINT);
    f->leff = l - 2 * shorter;
    f->weff = w - 2 * narrower;
    f->lcv = l - 2 * (dlc + shorter - c->LINT);
    f->wcv = w - 2 * (dwc + narrower - c->WINT);
    if (!(f->leff > 0) || !(f->weff > 0) || !(f->lcv > 0) || !(f->wcv > 0)) return false;

    double nch = or_else(c->NCH, c->GAMMA1 == BSIM3_UNSET ? 1.7e17 : 3.021e22 * pow(c->GAMMA1 * f->cox, 2));
    if (nch > 1e20) nch *= 1e-6;
    f->ngate = c->NGATE > 1e23 ? c->NGATE * 1e-6 : c->NGATE;
    f->phi = 2 * vt0 * log(nch / ni);
    f->sqrt_phi = sqrt(f->phi);
    f->xdep0 = sqrt(2 * EPS_SI / (ELECTRON * nch * 1e6)) * f->sqrt_phi;
    f->litl = sqrt(3 * c->XJ * c->TOX);
    f->vbi = vt0 * log(1e20 * nch / (ni * ni));
    f->cdep0 = sqrt(ELECTRON * EPS_SI * nch * 1e6 / 2 / f->phi);
    f->ldeb = sqrt(EPS_SI * vt0 / (ELECTRON * nch * 1e6)) / 3;
    f->acde = c->ACDE * pow(nch / 2e16, -.25);
    f->factor1 = sqrt(EPS_SI / EPS_OX * c->TOX);

    double vbm = -fabs(c->VBM), k1 = c->K1, k2 = c->K2;
    if (k1 == BSIM3_UNSET && k2 == BSIM3_UNSET) {
        double vbx = -fabs(or_else(c->VBX, f->phi - 7.7348e-4 * nch * c->XT * c->XT));
        double g1 = or_else(c->GAMMA1, 5.753e-12 * sqrt(nch) / f->cox);
        double g2 = or_else(c->GAMMA2, 5.753e-12 * sqrt(c->NSUB) / f->cox);
        k2 = (g1 - g2) * (sqrt(f->phi - vbx) - f->sqrt_phi) / (2 * (sqrt(f->phi * (f->phi - vbm)) - f->phi) + vbm);
        k1 = g2 - 2 * k2 * sqrt(f->phi - vbm);
    }
    k1 = or_else(k1, .53);
    k2 = or_else(k2, -.0186);
    f->vbsc = k2 < 0 ? fmax(-30, fmin(-3, .9 * (f->phi - pow(.5 * k1 / k2, 2)))) : -30;
    f->vbsc = fmin(f->vbsc, vbm);
    f->k1 = k1;
    f->k1ox = k1 * c->TOX / or_else(c->TOXM, c->TOX);
    f->k2ox = k2 * c->TOX / or_else(c->TOXM, c->TOX);
    f->vfb = c->VFB;
    if (f->vfb == BSIM3_UNSET) f->vfb = c->VTH0 == BSIM3_UNSET ? -1 : sign * c->VTH0 - f->phi - k1 * f->sqrt_phi;
    f->vth0 = c->VTH0 == BSIM3_UNSET ? f->vfb + f->phi + k1 * f->sqrt_phi : sign * c->VTH0;

    double lt = sqrt(EPS_SI / EPS_OX * c->TOX * f->xdep0);
    f->theta0 = reach_of(-.5 * or_else(c->DSUB, c->DROUT) * f->leff / lt);
    f->theta_rout = c->PDIBLC1 * reach_of(-.5 * c->DROUT * f->leff / lt) + c->PDIBLC2;
    double wide = f->factor1 * sqrt(f->xdep0), step = f->vbi - f->phi;
    double narrow = c->DVT0W * reach_of(-.5 * c->DVT1W * f->weff * f->leff / wide) * step;
    double brief = c->DVT0 * reach_of(-.5 * c->DVT1 * f->leff / wide) * step;
    double zero_bias = f->vth0 - narrow - brief + c->K3 * c->TOX * f->phi / (f->weff + c->W0) +
        f->k1ox * (sqrt(1 + c->NLX / f->leff) - 1) * f->sqrt_phi + (c->KT1 + c->KT1L / f->leff) * f->warm;
    f->vfbzb = zero_bias - f->phi - k1 * f->sqrt_phi;

    bool body_mobility = c->MOBMOD == 3;
    double u0 = or_else(c->U0, pmos ? .025 : .067);
    f->u0 = (u0 > 1 ? u0 * 1e-4 : u0) * pow(ratio, c->UTE);
    f->ua = c->UA + c->UA1 * f->warm;
    f->ub = c->UB + c->UB1 * f->warm;
    f->uc = or_else(c->UC, body_mobility ? -.0465 : -.0465e-9) + or_else(c->UC1, body_mobility ? -.056 : -.056e-9) * f->warm;
    f->vsat = c->VSAT - c->AT * f->warm;
    f->rds0 = (c->RDSW + c->PRT * f->warm) / pow(f->weff * 1e6, c->WR);
    f->abulk_cv = 1 + pow(c->CLC / f->lcv, c->CLE);

    bool known = c->DLC != BSIM3_UNSET && c->DLC > 0;
    double overlap = known ? c->DLC * f->cox : .6 * c->XJ * f->cox;
    double fringe = or_else(c->CF, 2 * EPS_OX / 3.141592654 * log(1 + .4e-6 / c->TOX));
    f->cgso = (or_else(c->CGSO, overlap - (known ? c->CGSL : 0)) + fringe) * f->wcv;
    f->cgdo = (or_else(c->CGDO, overlap - (known ? c->CGDL : 0)) + fringe) * f->wcv;
    f->cgbo = or_else(c->CGBO, 2 * dwc * f->cox) * f->lcv;
    return f->phi > 0 && f->vsat > 0;
}

/* ---- the channel, for V_DS of zero and up ---- */

typedef struct {
    Num id, ib, qg, qb, qs;
    double vth, vdsat, vov;
} Channel;

/* How the charge under the gate splits, and what the source is given of it. T0 is A_bulk V_DS,eff. */
static Num source_share(double part, double cap, Num over_drive, Num t0, Num t12, Num sheet, Num body) {
    if (part > .5) return times(sub(add(times(over_drive, .5), times(t0, .25)), over(times(square(t0), .5), t12)), -cap);
    if (!(part < .5)) return times(add(sheet, body), -.5);
    Num t1 = times(t12, 1 / 12.), cube = mul(t0, square(t0));
    Num t3 = sub(mul(over_drive, add(times(square(t0), 2 / 3.), mul(over_drive, sub(over_drive, times(t0, 4 / 3.))))),
                 times(cube, 2 / 15.));
    return times(over(t3, square(t1)), -.5 * cap);
}

static Channel channel(const Bsim3Card *c, const Fixed *f, Num vgs, Num vds, Num vbs) {
    Channel out = {0};
    double leff = f->leff, cox = f->cox, vtm = f->vtm, phi = f->phi, sqrt_phi = f->sqrt_phi;

    /* The body's voltage, kept above vbsc */
    Num t0 = plus(vbs, -f->vbsc - .001);
    Num vbseff = plus(times(add(t0, root(plus(square(t0), -.004 * f->vbsc))), .5), f->vbsc);
    if (vbseff.v < vbs.v) vbseff = vbs;
    Num phis, sqrt_phis;
    if (vbseff.v > 0) {
        phis = over(num(phi * phi), plus(vbseff, phi));
        sqrt_phis = over(num(phi * sqrt_phi), plus(times(vbseff, .5), phi));
    } else {
        phis = less(phi, vbseff);
        sqrt_phis = root(phis);
    }
    Num xdep = times(sqrt_phis, f->xdep0 / sqrt_phi), root_xdep = root(xdep);

    /* Threshold */
    Num x = times(vbseff, c->DVT2), lt1 = times(mul(root_xdep, bent(x, -.5, plus(x, 1), 1, 3, 3, 8)), f->factor1);
    x = times(vbseff, c->DVT2W);
    Num ltw = times(mul(root_xdep, bent(x, -.5, plus(x, 1), 1, 3, 3, 8)), f->factor1);
    Num theta0 = reach(over(num(-.5 * c->DVT1 * leff), lt1));
    double step = f->vbi - phi;
    Num narrow = times(reach(over(num(-.5 * c->DVT1W * f->weff * leff), ltw)), c->DVT0W * step);
    x = plus(times(vbseff, c->ETAB), c->ETA0);
    Num dibl = times(bent(x, 1e-4, x, 2e-4, -1, 3, -2e4), f->theta0);
    double thin = c->TOX * phi / (f->weff + c->W0);
    Num vth = plus(times(sqrt_phis, f->k1ox), f->vth0 - f->k1 * sqrt_phi + c->K3 * thin +
                   f->k1ox * (sqrt(1 + c->NLX / leff) - 1) * sqrt_phi + (c->KT1 + c->KT1L / leff) * f->warm);
    vth = add(vth, times(vbseff, c->K3B * thin + c->KT2 * f->warm - f->k2ox));
    vth = sub(sub(vth, times(theta0, c->DVT0 * step)), add(narrow, mul(dibl, vds)));

    /* Swing */
    x = mul(plus(add(times(vbseff, c->CDSCB), times(vds, c->CDSCD)), c->CDSC), theta0);
    x = times(plus(add(over(num(c->NFACTOR * EPS_SI), xdep), x), c->CIT), 1 / cox);
    Num n = bent(x, -.5, plus(x, 1), 1, 3, 3, 8);

    /* The gate itself depletes a little */
    double flat = f->vfb + phi;
    if (f->ngate > 1e18 && f->ngate < 1e25 && vgs.v > flat) {
        double t1 = 1e6 * ELECTRON * EPS_SI * f->ngate / (cox * cox);
        Num drop = times(plus(root(plus(times(plus(vgs, -flat), 2 / t1), 1)), -1), t1);
        Num t7 = less(1.07, times(square(drop), .5 / t1));
        vgs = sub(vgs, less(1.12, times(add(t7, root(plus(square(t7), .224))), .5)));
    }
    Num vgst = sub(vgs, vth), t10 = times(n, 2 * vtm), ratio = over(vgst, t10);
    Num arg = over(less(2 * c->VOFF, vgst), t10), vgsteff;
    if (ratio.v > FARTHEST) vgsteff = vgst;
    else if (arg.v > FARTHEST) vgsteff = times(expo(over(plus(vgst, -c->VOFF), times(n, vtm))), vtm * f->cdep0 / cox);
    else vgsteff = over(mul(t10, logn(plus(expo(ratio), 1))),
                        plus(times(mul(t10, expo(arg)), cox / (vtm * f->cdep0)), 1));

    /* Width, series resistance and bulk charge */
    Num rise = plus(sqrt_phis, -sqrt_phi);
    Num weff = less(f->weff, times(add(times(vgsteff, c->DWG), times(rise, c->DWB)), 2));
    weff = bent(weff, 2e-8, weff, 8e-16, -2e-8, 6e-8, -2);
    x = add(times(vgsteff, c->PRWG), times(rise, c->PRWB));
    Num rds = times(bent(x, -.9, plus(x, 1), .8, 1, 17, 20), f->rds0);
    Num t1 = over(num(.5 * f->k1ox), sqrt_phis);
    Num t5 = over(num(leff), plus(times(root(times(xdep, c->XJ)), 2), leff));
    Num abulk0 = plus(mul(t1, plus(times(t5, c->A0), c->B0 / (f->weff + c->B1))), 1);
    Num abulk = sub(abulk0, mul(times(mul(t1, mul(t5, square(t5))), c->AGS * c->A0), vgsteff));
    abulk0 = bent(abulk0, .1, abulk0, .2, -1, 3, -20);
    abulk = bent(abulk, .1, abulk, .2, -1, 3, -20);
    x = times(vbseff, c->KETA);
    x = bent(x, -.9, over(num(1), plus(x, 1)), 17, 20, .8, 1);
    abulk0 = mul(abulk0, x);
    abulk = mul(abulk, x);

    /* Mobility */
    Num field = times(c->MOBMOD == 2 ? vgsteff : add(vgsteff, times(vth, 2)), 1 / c->TOX);
    if (c->MOBMOD == 3)
        x = mul(mul(field, plus(times(field, f->ub), f->ua)), plus(times(vbseff, f->uc), 1));
    else x = mul(field, plus(add(times(vbseff, f->uc), times(field, f->ub)), f->ua));
    Num ueff = over(num(f->u0), bent(x, -.8, plus(x, 1), .6, 1, 7, 10));
    Num esatl = over(num(2 * f->vsat * leff), ueff);

    /* Where the current saturates */
    Num lambda = num(c->A2);
    if (c->A1 > 0) {
        double room = 1 - c->A2;
        x = less(room - .0001, times(vgsteff, c->A1));
        lambda = less(c->A2 + room, times(add(x, root(plus(square(x), .0004 * room))), .5));
    } else if (c->A1 < 0) {
        x = plus(times(vgsteff, c->A1), c->A2 - .0001);
        lambda = times(add(x, root(plus(square(x), .0004 * c->A2))), .5);
    }
    Num drive = plus(vgsteff, 2 * vtm), carry = times(mul(weff, rds), f->vsat * cox), vdsat;
    Num less_carry = plus(over(num(2), lambda), -1);
    if (rds.v == 0 && lambda.v == 1) vdsat = over(mul(esatl, drive), add(mul(abulk, esatl), drive));
    else {
        Num t9 = mul(abulk, carry), a = times(mul(abulk, add(plus(t9, -1), over(num(1), lambda))), 2);
        Num b = add(add(mul(drive, less_carry), mul(abulk, esatl)), times(mul(drive, t9), 3));
        Num d = mul(drive, add(esatl, times(mul(drive, carry), 2)));
        vdsat = over(sub(b, root(sub(square(b), times(mul(a, d), 2)))), a);
    }
    Num vdseff = at_most(vds, vdsat, c->DELTA);
    if (vds.v == 0) { vdseff.v = 0; vdseff.by[0] = vdseff.by[2] = 0; }
    if (vdseff.v > vds.v) vdseff.v = vds.v;
    Num past = sub(vds, vdseff);

    /* Early voltages */
    Num t9 = mul(carry, vgsteff), sat = mul(abulk, vdsat);
    Num vasat = add(add(esatl, vdsat), mul(times(t9, 2), less(1, over(times(sat, .5), drive))));
    vasat = over(vasat, add(less_carry, mul(carry, abulk)));
    Num vaclm = num(MOST), vadibl = num(MOST), vascbe = num(MOST);
    if (c->PCLM > 0 && past.v > 1e-10)
        vaclm = mul(over(times(add(abulk, over(vgsteff, esatl)), leff / (c->PCLM * f->litl)), abulk), past);
    if (f->theta_rout > 0) {
        vadibl = times(sub(drive, over(mul(drive, sat), add(drive, sat))), 1 / f->theta_rout);
        x = times(vbseff, c->PDIBLCB);
        vadibl = mul(vadibl, bent(x, -.9, over(num(1), plus(x, 1)), 17, 20, .8, 1));
    }
    x = over(times(vgsteff, c->PVAG), esatl);
    Num va = add(vasat, mul(bent(x, -.9, plus(x, 1), .8, 1, 17, 20), over(mul(vaclm, vadibl), add(vaclm, vadibl))));
    if (c->PSCBE2 > 0) {
        double hold = c->PSCBE1 * f->litl;
        vascbe = past.v > hold / FARTHEST ? times(expo(over(num(hold), past)), leff / c->PSCBE2)
                                          : num(MOST * leff / c->PSCBE2);
    }

    /* Current */
    Num gche = mul(mul(times(mul(ueff, weff), cox / leff), vgsteff), less(1, over(times(mul(abulk, vdseff), .5), drive)));
    gche = over(gche, plus(over(vdseff, esatl), 1));
    Num id = mul(gche, over(vdseff, plus(mul(gche, rds), 1)));
    id = mul(id, plus(over(past, va), 1));
    double hot = c->ALPHA0 + c->ALPHA1 * leff;
    if (hot > 0 && c->BETA0 > 0) {
        Num t = past.v > c->BETA0 / FARTHEST ? expo(over(num(-c->BETA0), past)) : num(LEAST);
        out.ib = mul(times(mul(past, t), hot / leff), id);
    }
    out.id = mul(id, plus(over(past, vascbe), 1));
    out.vth = vth.v;
    out.vdsat = vdsat.v;
    out.vov = vgst.v;

    /* Charge */
    double full = cox * f->wcv * f->lcv;
    Num acv = times(abulk0, f->abulk_cv);
    if (c->CAPMOD < 1) {
        Num body = vbseff.v < 0 ? vbs : less(phi, phis);
        Num vfb = num(c->VFBCV), over_flat = sub(sub(vgs, body), vfb);
        vgst = sub(vgs, plus(times(sqrt_phis, f->k1ox), c->VFBCV + phi));
        if (over_flat.v <= 0) {
            out.qg = times(over_flat, full);
            out.qb = times(out.qg, -1);
            return out;
        }
        if (vgst.v <= 0) {
            double half = .5 * f->k1ox;
            out.qg = times(plus(root(plus(over_flat, half * half)), -half), full * f->k1ox);
            out.qb = times(out.qg, -1);
            return out;
        }
        Num knee = over(vgst, acv), on = plus(vgs, -c->VFBCV - phi), qd;
        if (knee.v <= vds.v) {
            Num channel_charge = times(vgst, -2 / 3. * full);
            out.qg = times(sub(on, times(knee, 1 / 3.)), full);
            out.qb = times(add(out.qg, channel_charge), -1);
            qd = times(channel_charge, c->XPART > .5 ? 0 : c->XPART < .5 ? .4 : .5);
        } else {
            Num rest = sub(times(knee, 2), vds), t2 = over(vds, times(rest, 3)), t3 = mul(t2, vds);
            Num t4 = times(acv, .25 * full), all = mul(t4, times(add(rest, t3), -2));
            out.qg = times(sub(on, times(sub(vds, t3), .5)), full);
            if (c->XPART > .5) qd = mul(t4, sub(sub(times(vds, 2), rest), times(t3, 3)));
            else if (c->XPART < .5) {
                Num t6 = add(times(square(knee), 8), sub(times(square(vds), 1.2), times(mul(knee, vds), 6)));
                qd = mul(t4, sub(sub(vds, rest), mul(over(t2, rest), t6)));
            } else qd = times(all, .5);
            out.qb = times(add(out.qg, all), -1);
        }
        out.qs = times(add(add(out.qg, out.qb), qd), -1);
        return out;
    }
    Num body = vbseff.v < 0 ? vbseff : less(phi, phis);
    Num wide = times(n, c->NOFF * vtm);
    x = over(plus(vgst, -c->VOFFCV), wide);
    if (x.v > FARTHEST) vgsteff = plus(vgst, -c->VOFFCV);
    else vgsteff = mul(wide, x.v < -FARTHEST ? num(log1p(LEAST)) : via(x, log1p(exp(x.v)), 1 / (1 + exp(-x.v))));

    double zero = f->vfbzb;
    Num v3 = plus(sub(body, vgs), zero - .02);
    Num vfbeff = less(zero, times(add(v3, root(plus(square(v3), .08 * fabs(zero)))), .5));
    Num cap = num(full), t = plus(sub(vgs, body), -zero);
    bool thick = c->CAPMOD >= 3;
    if (thick) {
        x = times(t, f->acde / (1e8 * c->TOX));
        Num depth = x.v <= -FARTHEST ? num(f->ldeb * LEAST) : x.v >= FARTHEST ? num(f->ldeb * MOST)
                                                                             : times(expo(x), f->ldeb);
        double link = 1e-3 * c->TOX;
        v3 = less(f->ldeb - link, depth);
        depth = less(f->ldeb, times(add(v3, root(plus(square(v3), 4 * link * f->ldeb))), .5));
        cap = over(num(full), plus(times(depth, cox / EPS_SI), 1));
    }
    Num accumulated = mul(cap, plus(vfbeff, -zero)), depleted = num(0);
    t = sub(sub(sub(vgs, vfbeff), body), vgsteff);
    double half = .5 * f->k1ox;
    if (f->k1ox != 0)
        depleted = t.v < 0 ? mul(cap, t) : times(mul(cap, plus(root(plus(t, half * half)), -half)), f->k1ox);

    Num on = vgsteff;
    if (thick) {
        double room = f->k1ox <= 0 ? .25 * c->MOIN * vtm : c->MOIN * vtm * f->k1ox * f->k1ox;
        double lean = f->k1ox <= 0 ? .5 * sqrt_phi : f->k1ox * sqrt_phi;
        Num shift = times(logn(plus(times(mul(plus(vgsteff, 2 * lean), vgsteff), 1 / room), 1)), vtm);
        t = times(plus(vth, -zero - phi), 4);
        t = times(t.v >= 0 ? add(vgsteff, t) : plus(vgsteff, 1e-20), 1 / (2e8 * c->TOX));
        Num depth = over(num(1.9e-9), plus(expo(times(logn(t), .7)), 1));
        cap = over(num(full), plus(times(depth, cox / EPS_SI), 1));
        on = sub(vgsteff, shift);
    }
    Num vdcv = at_most(vds, over(on, acv), .02);
    if (vds.v == 0) { vdcv.v = 0; vdcv.by[0] = vdcv.by[2] = 0; }
    t0 = mul(acv, vdcv);
    Num t12 = times(plus(sub(on, times(t0, .5)), 1e-20), 12), bow = over(mul(t0, vdcv), t12);
    Num sheet = add(sub(on, times(vdcv, .5)), bow), deep = mul(less(1, acv), sub(times(vdcv, .5), bow));
    out.qs = mul(cap, source_share(c->XPART, 1, on, t0, t12, sheet, deep));
    Num held = add(accumulated, depleted);
    out.qg = add(mul(cap, sheet), held);
    out.qb = sub(mul(cap, deep), held);
    return out;
}

/* A gate's overlap, part of which thins out as the gate goes negative */
static Num overlap(const Bsim3Card *c, Num v, double fixed, double light) {
    Num q = times(v, fixed);
    if (!(light != 0) || c->CAPMOD < 1) return q;
    Num t0 = plus(v, .02), t2 = times(sub(t0, root(plus(square(t0), .08))), .5);
    Num t4 = root(less(1, times(t2, 4 / c->CKAPPA)));
    return add(q, times(sub(sub(v, t2), times(plus(t4, -1), .5 * c->CKAPPA)), light));
}

static void point_at(const Bsim3Card *c, const Fixed *of, double vgs, double vds, double vbs, Bsim3Point *out) {
    const Fixed f = *of;
    memset(out, 0, sizeof *out);
    /* Below zero the drain is the source of the channel. */
    bool swapped = vds < 0;
    Num g = {vgs, {1, 0, 0}}, d = {vds, {0, 1, 0}}, b = {vbs, {0, 0, 1}};
    Channel ch = swapped ? channel(c, &f, sub(g, d), times(d, -1), sub(b, d)) : channel(c, &f, g, d, b);
    Num qd = swapped ? ch.qs : times(add(add(ch.qg, ch.qb), ch.qs), -1);
    Num gs = overlap(c, g, f.cgso, f.wcv * c->CGSL), gd = overlap(c, sub(g, d), f.cgdo, f.wcv * c->CGDL);
    Num gb = times(sub(g, b), f.cgbo);
    Num q[3] = {add(ch.qg, add(gs, add(gd, gb))), sub(qd, gd), sub(ch.qb, gb)};
    Num id = swapped ? times(ch.id, -1) : ch.id, ib = ch.ib;
    out->id = id.v;
    out->ib = ib.v;
    for (int i = 0; i < 3; i++) {
        out->id_by[i] = id.by[i];
        out->ib_by[i] = ib.by[i];
        out->q[i] = q[i].v;
        for (int j = 0; j < 3; j++) out->q_by[i][j] = q[i].by[j];
    }
    out->vth = ch.vth;
    out->vdsat = ch.vdsat;
    out->vov = ch.vov;
    out->reversed = swapped;
}

/* Newton asks for the same transistor some five times a step, and only the voltages change. Each keeps what does not
   depend on them, and its last two points: where the step began is asked for again in every round. A place in the
   table goes by the address of the card. Everything a result depends on is compared, so one that is found is the one
   that would be worked out. */
#define KEPT 1024
typedef struct {
    Bsim3Card card;
    double w, l, kelvin;
    bool pmos, used, possible;
    Fixed fixed;
    int latest;
    bool held[2];
    double at[2][3];
    Bsim3Point point[2];
} Kept;

bool bsim3_point(const Bsim3Card *c, bool pmos, double w, double l, double kelvin,
                 double vgs, double vds, double vbs, Bsim3Point *out) {
    static Kept table[KEPT];
    crew_only_one("the table of BSIM3 transistors");
    Kept *k = &table[((uintptr_t)c >> 4) * 2654435761u % KEPT];
    if (!k->used || k->pmos != pmos || k->w != w || k->l != l || k->kelvin != kelvin || memcmp(&k->card, c, sizeof *c)) {
        k->card = *c;
        k->w = w;
        k->l = l;
        k->kelvin = kelvin;
        k->pmos = pmos;
        k->used = true;
        k->held[0] = k->held[1] = false;
        k->possible = prepare(c, pmos, w, l, kelvin, &k->fixed);
    }
    memset(out, 0, sizeof *out);
    if (!k->possible) return false;
    const double at[3] = {vgs, vds, vbs};
    int j = k->latest;
    if (!k->held[j] || memcmp(k->at[j], at, sizeof at)) {
        j = !j;
        if (!k->held[j] || memcmp(k->at[j], at, sizeof at)) {
            point_at(c, &k->fixed, vgs, vds, vbs, &k->point[j]);
            memcpy(k->at[j], at, sizeof at);
            k->held[j] = true;
        }
        k->latest = j;
    }
    *out = k->point[j];
    return isfinite(out->id) && isfinite(out->q[0]) && isfinite(out->q[1]) && isfinite(out->q[2]);
}
