/**
 * Circuit Playground - Matrix Operations for MNA Solver
 */

#ifndef MATRIX_H
#define MATRIX_H

#include "types.h"

/* `low` holds what rounding dropped from each entry as contributions were added, so data + low is
   the sum to about twice the precision. Only the extended solve reads it. */
// Matrix structure
typedef struct {
    int rows;
    int cols;
    double *data;
    double *low;
    bool extended;      // linear_solve had to use extended precision for this one
    int blocked;        // the unknown linear_solve could not find, counted from 1
    int *used;          // large matrices only: the entries written so far, each once
    int uses, room;
    unsigned char *seen;
} Matrix;

// Vector structure
typedef struct {
    int size;
    double *data;
    double *low;
} Vector;

/* Add val to *sum and keep what rounding drops from the total in *low. */
static inline void add_exact(double *sum, double *low, double val) {
    double a = *sum, s = a + val, part = s - a;
    *low += (a - (s - part)) + (val - part);
    *sum = s;
}

// Matrix functions
Matrix *matrix_create(int rows, int cols);
void matrix_free(Matrix *m);
void matrix_zero(Matrix *m);
double matrix_get(Matrix *m, int row, int col);
void matrix_set(Matrix *m, int row, int col, double val);
Matrix *matrix_clone(Matrix *m);

/* Remember that a large matrix has something at place k */
void matrix_note(Matrix *m, int k);

/* Here because a large circuit calls it hundreds of millions of times */
static inline void matrix_add(Matrix *m, int row, int col, double val) {
    if (!m || row < 0 || row >= m->rows || col < 0 || col >= m->cols) return;
    int k = row * m->cols + col;
    if (m->used && !(m->seen[k >> 3] >> (k & 7) & 1)) matrix_note(m, k);
    add_exact(&m->data[k], &m->low[k], val);
}

// Vector functions
Vector *vector_create(int size);
void vector_free(Vector *v);
void vector_zero(Vector *v);
void vector_set(Vector *v, int idx, double val);
Vector *vector_clone(Vector *v);

static inline double vector_get(const Vector *v, int idx) {
    return v && idx >= 0 && idx < v->size ? v->data[idx] : 0;
}

static inline void vector_add(Vector *v, int idx, double val) {
    if (v && idx >= 0 && idx < v->size) add_exact(&v->data[idx], &v->low[idx], val);
}
double vector_norm(Vector *v);

// Linear solver - solves Ax = b, returns x
Vector *linear_solve(Matrix *A, Vector *b);
// Replace b with b - Ax, keeping the digits that cancel
void matrix_residual(const Matrix *A, Vector *b, const Vector *x);

/* Whether A x = b holds in every row to within `most` of the size of the row's own terms */
bool matrix_holds(const Matrix *A, const Vector *b, const Vector *x, double most);

/* The sign of the determinant: 1, -1, or 0 when it has none */
int matrix_sign(Matrix *A);

#endif // MATRIX_H
