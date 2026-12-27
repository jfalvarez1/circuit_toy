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
    double *cell;       // an entry is two numbers side by side: its sum, and what rounding dropped from it.
                        // A small matrix keeps entry k at cell[2k]. A large one keeps only the entries in
                        // use, the e-th of them at cell[2e]
    bool extended;      // linear_solve had to use extended precision for this one
    double pivot;       // its smallest pivot, as a part of the largest entry in that column
    double *col_pivot;  // per-column pivot ratio for dense solves (length rows, NULL for sparse)
    int blocked;        // the unknown linear_solve could not find, counted from 1
    int *used;          // large matrices only: the entries written so far, each once
    int uses, room;
    int *slot;          // large matrices only: for each place, one more than where its entry is in `used`, or 0
    unsigned rounds;    // times a large matrix was emptied with its entries keeping their places
    bool scratch;       // from matrix_create_scratch()
} Matrix;

// Vector structure
typedef struct {
    int size;
    double *data;
    double *low;
} Vector;

/* Where entry k is kept in `cell`, or -1 where a large matrix has nothing */
static inline int matrix_place(const Matrix *m, int k) { return m->used ? m->slot[k] - 1 : k; }
static inline double matrix_hi(const Matrix *m, int k) {
    int at = matrix_place(m, k);
    return at < 0 ? 0 : m->cell[2 * at];
}
static inline double matrix_lo(const Matrix *m, int k) {
    int at = matrix_place(m, k);
    return at < 0 ? 0 : m->cell[2 * at + 1];
}
/* Entry k of a matrix, to read */
#define MAT(m, k) matrix_hi(m, k)
#define MAT_LOW(m, k) matrix_lo(m, k)

/* Add val to *sum and keep what rounding drops from the total in *low. */
static inline void add_exact(double *sum, double *low, double val) {
    double a = *sum, s = a + val, part = s - a;
    *low += (a - (s - part)) + (val - part);
    *sum = s;
}

// Matrix functions
Matrix *matrix_create(int rows, int cols);
/* The same, for a matrix that is filled with one part, read and emptied by matrix_zero(), over and over. It is
   kept apart from those of the solves, whose entries keep their places. */
Matrix *matrix_create_scratch(int rows, int cols);
void matrix_free(Matrix *m);
void matrix_zero(Matrix *m);
/* Clear entries for another solve of the same circuit, keeping sparse slot places. */
void matrix_reset(Matrix *m);
double matrix_get(Matrix *m, int row, int col);
void matrix_set(Matrix *m, int row, int col, double val);
Matrix *matrix_clone(Matrix *m);

/* Give entry k a place in `cell` if it has none, and say where it is */
int matrix_note(Matrix *m, int k);

/* Here because a large circuit calls it hundreds of millions of times */
static inline void matrix_add(Matrix *m, int row, int col, double val) {
    if (!m || row < 0 || row >= m->rows || col < 0 || col >= m->cols) return;
    int k = row * m->cols + col;
    if (m->used) k = m->slot[k] ? m->slot[k] - 1 : matrix_note(m, k);
    add_exact(&m->cell[2 * k], &m->cell[2 * k + 1], val);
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

/* Cached dense LU factorization for small systems (n <= 32) whose matrix repeats across steps. */
typedef struct DenseLU {
    int n;
    bool valid;
    double pivot_ratio;
    double col_pivot[32];
    int piv[32];
    double a_orig[32 * 32];
    double lu[32 * 32];
} DenseLU;

// Linear solver - solves Ax = b, returns x
Vector *linear_solve(Matrix *A, Vector *b);
// Same, writing into a caller-owned vector x of size A->rows
bool linear_solve_into(Matrix *A, Vector *b, Vector *x);
// Same, reusing cached dense LU factors when A matches the previous solve (lu may be NULL)
bool linear_solve_cached(Matrix *A, Vector *b, Vector *x, DenseLU *lu);
// Replace b with b - Ax, keeping the digits that cancel
void matrix_residual(const Matrix *A, Vector *b, const Vector *x);

/* Whether A x = b holds in every row to within `most` of the size of the row's own terms */
bool matrix_holds(const Matrix *A, const Vector *b, const Vector *x, double most);

/* The sign of the determinant: 1, -1, or 0 when it has none */
int matrix_sign(Matrix *A);

#endif // MATRIX_H
