/**
 * Circuit Playground - the BSIM3 version 3.2 MOSFET, from UC Berkeley's published equations
 * (BSIM3v3.2.2 MOSFET Model Users' Manual, 1999).
 */
#ifndef BSIM3_H
#define BSIM3_H

#include <stdbool.h>

/* A value the model card leaves out, where its default depends on others. */
#define BSIM3_UNSET 9.99e99

/* Every value of a card and its default, by the name it has there. Saved with a circuit in this order, so
   add new ones at the end only. */
#define BSIM3_VALUES(X) \
    X(TNOM, 27) X(TOX, 1.5e-8) X(TOXM, BSIM3_UNSET) X(XJ, 1.5e-7) X(NCH, BSIM3_UNSET) X(NSUB, 6e16) X(NGATE, 0) \
    X(GAMMA1, BSIM3_UNSET) X(GAMMA2, BSIM3_UNSET) X(VBX, BSIM3_UNSET) X(VBM, -3) X(XT, 1.55e-7) \
    X(VTH0, BSIM3_UNSET) X(VFB, BSIM3_UNSET) X(K1, BSIM3_UNSET) X(K2, BSIM3_UNSET) X(K3, 80) X(K3B, 0) \
    X(W0, 2.5e-6) X(NLX, 1.74e-7) X(DVT0, 2.2) X(DVT1, .53) X(DVT2, -.032) X(DVT0W, 0) X(DVT1W, 5.3e6) \
    X(DVT2W, -.032) X(U0, BSIM3_UNSET) X(UA, 2.25e-9) X(UB, 5.87e-19) X(UC, BSIM3_UNSET) X(MOBMOD, 1) \
    X(VSAT, 8e4) X(A0, 1) X(AGS, 0) X(A1, 0) X(A2, 1) X(B0, 0) X(B1, 0) X(KETA, -.047) \
    X(RDSW, 0) X(PRWG, 0) X(PRWB, 0) X(WR, 1) X(DWG, 0) X(DWB, 0) \
    X(VOFF, -.08) X(NFACTOR, 1) X(ETA0, .08) X(ETAB, -.07) X(DSUB, BSIM3_UNSET) X(CIT, 0) \
    X(CDSC, 2.4e-4) X(CDSCB, 0) X(CDSCD, 0) X(PCLM, 1.3) X(PDIBLC1, .39) X(PDIBLC2, .0086) X(PDIBLCB, 0) \
    X(DROUT, .56) X(PSCBE1, 4.24e8) X(PSCBE2, 1e-5) X(PVAG, 0) X(DELTA, .01) \
    X(ALPHA0, 0) X(ALPHA1, 0) X(BETA0, 30) \
    X(WINT, 0) X(WL, 0) X(WLN, 1) X(WW, 0) X(WWN, 1) X(WWL, 0) \
    X(LINT, 0) X(LL, 0) X(LLN, 1) X(LW, 0) X(LWN, 1) X(LWL, 0) \
    X(KT1, -.11) X(KT1L, 0) X(KT2, .022) X(UTE, -1.5) X(UA1, 4.31e-9) X(UB1, -7.61e-18) X(UC1, BSIM3_UNSET) \
    X(AT, 3.3e4) X(PRT, 0) \
    X(CAPMOD, 3) X(XPART, 0) X(CGSO, BSIM3_UNSET) X(CGDO, BSIM3_UNSET) X(CGBO, BSIM3_UNSET) \
    X(CGSL, 0) X(CGDL, 0) X(CKAPPA, .6) X(CF, BSIM3_UNSET) X(CLC, 1e-7) X(CLE, .6) X(DLC, BSIM3_UNSET) \
    X(DWC, BSIM3_UNSET) X(VFBCV, -1) X(NOFF, 1) X(VOFFCV, 0) X(ACDE, 1) X(MOIN, 15)

typedef struct {
#define X(name, value) double name;
    BSIM3_VALUES(X)
#undef X
} Bsim3Card;

/* What flows and what is stored at V_GS, V_DS and V_BS, for an N channel. Each row of slopes is by those
   three voltages in that order. */
typedef struct {
    double id, id_by[3];        /* into the drain and out of the source (A) */
    double ib, ib_by[3];        /* into the drain and out of the body, by impact ionization (A) */
    double q[3], q_by[3][3];    /* held by the gate, the drain and the body (C). The source holds the rest. */
    double vth, vdsat, vov;     /* threshold, saturation voltage and overdrive, seen from the source side */
    bool reversed;              /* the drain is the lower side, and ib flows into the source instead */
} Bsim3Point;

void bsim3_defaults(Bsim3Card *card);
/* The value a card calls `name`, or NULL. Also takes the older spellings PDIBL1, NPEAK and so on. */
double *bsim3_value(Bsim3Card *card, const char *name);
/* The names in saved order, from 0 on. NULL after the last. */
const char *bsim3_name(int k);
/* w and l as drawn (m), at a temperature in kelvin. pmos only changes defaults and the sign of VTH0.
   False if the channel has no width or length left. */
bool bsim3_point(const Bsim3Card *card, bool pmos, double w, double l, double kelvin,
                 double vgs, double vds, double vbs, Bsim3Point *out);
/* The sizes the equations work with, once the card's corrections are taken off (m) */
void bsim3_size(const Bsim3Card *card, double w, double l, double *weff, double *leff);

#endif
