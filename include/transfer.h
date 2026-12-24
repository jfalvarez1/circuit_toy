/**
 * Circuit Playground - transfer functions written as text.
 *
 * Reads what a LAPLACE source is given, as in 1/(1+s*1u) or exp(-s*2u)/(s^2+3*s+1), and brings it
 * into one form: a sum of delayed polynomials in s over one common polynomial.
 */
#ifndef TRANSFER_H
#define TRANSFER_H

#include <stdbool.h>
#include <stddef.h>

#define TRANSFER_ORDER 12       /* highest power of s below the line */
#define TRANSFER_PATHS 4        /* different delays in one function */

typedef struct {
    int order;                              /* of the polynomial below the line */
    double under[TRANSFER_ORDER + 1];       /* its factors of 1, s, s^2 ... The last one is 1 */
    int paths;
    struct {
        double delay;                       /* seconds, 0 or more */
        double over[TRANSFER_ORDER + 2];    /* at most one power more than below the line */
    } path[TRANSFER_PATHS];
} Transfer;

/* False if the text is not such a function, with the reason in err. */
bool transfer_parse(const char *text, Transfer *t, char *err, size_t err_size);

#endif // TRANSFER_H
