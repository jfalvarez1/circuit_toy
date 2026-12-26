/**
 * Circuit Playground - a number that carries its slopes by the three terminal voltages of a transistor, so that a
 * current or a charge and what Newton needs of it come out of one set of equations and cannot disagree.
 */
#ifndef NUM_H
#define NUM_H

#include <math.h>

typedef struct { double v, by[3]; } Num;

/* These are a few operations each, and a call would cost as much as they do. */
#ifdef _MSC_VER
#define NUM_INLINE static __forceinline
#else
#define NUM_INLINE static inline
#endif

NUM_INLINE Num num(double v) { return (Num){v, {0}}; }

/* A function of a, whose value and slope there are known */
NUM_INLINE Num via(Num a, double v, double slope) {
    return (Num){v, {slope * a.by[0], slope * a.by[1], slope * a.by[2]}};
}

NUM_INLINE Num mix(Num a, double ka, Num b, double kb, double v) {
    return (Num){v, {ka * a.by[0] + kb * b.by[0], ka * a.by[1] + kb * b.by[1], ka * a.by[2] + kb * b.by[2]}};
}

NUM_INLINE Num add(Num a, Num b) { return mix(a, 1, b, 1, a.v + b.v); }
NUM_INLINE Num sub(Num a, Num b) { return mix(a, 1, b, -1, a.v - b.v); }
NUM_INLINE Num mul(Num a, Num b) { return mix(a, b.v, b, a.v, a.v * b.v); }
NUM_INLINE Num over(Num a, Num b) { return mix(a, 1 / b.v, b, -a.v / (b.v * b.v), a.v / b.v); }
NUM_INLINE Num into(double k, Num a) { return via(a, k / a.v, -k / (a.v * a.v)); }
NUM_INLINE Num plus(Num a, double k) { a.v += k; return a; }
NUM_INLINE Num times(Num a, double k) { return via(a, a.v * k, k); }
NUM_INLINE Num less(double k, Num a) { return via(a, k - a.v, -1); }
NUM_INLINE Num root(Num a) { double r = sqrt(a.v); return via(a, r, r > 0 ? .5 / r : 0); }
NUM_INLINE Num expo(Num a) { double r = exp(a.v); return via(a, r, r); }
NUM_INLINE Num logn(Num a) { return via(a, log(a.v), 1 / a.v); }
NUM_INLINE Num square(Num a) { return via(a, a.v * a.v, 2 * a.v); }

/* a to a power that is no function of the voltages, for a above 0 */
NUM_INLINE Num power(Num a, double k) { double r = pow(a.v, k); return via(a, r, k * r / a.v); }

/* `plain` down to x = from, and below it (a + b x) / (c + d x), which stays clear of zero */
NUM_INLINE Num bent(Num x, double from, Num plain, double a, double b, double c, double d) {
    return x.v >= from ? plain : over(plus(times(x, b), a), plus(times(x, d), c));
}

/* v up to `most`, and `most` from there on, rounded over about the root of `soft` */
NUM_INLINE Num at_most(Num v, Num most, double soft) {
    Num gap = plus(sub(most, v), -soft);
    return sub(most, times(add(gap, root(add(square(gap), times(most, 4 * soft)))), .5));
}

#endif
