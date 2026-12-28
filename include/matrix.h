/**
 * Circuit Playground - Matrix Operations for MNA Solver
 */

#ifndef MATRIX_H
#define MATRIX_H

#include "types.h"

/* What a part adds when it is stamped, in order, written down and not added */
typedef struct { int place; double value; } StampNote;      /* where in `cell`, or ~row of the right-hand side */
typedef struct {
    StampNote *note;
    int count, room;
    bool lost;          /* there was no memory for one of them */
} StampTape;
void stamp_tape_grow(StampTape *t);

static inline void stamp_note(StampTape *t, int place, double value) {
    if (t->count == t->room) stamp_tape_grow(t);
    if (t->count == t->room) {
        t->lost = true;
        return;
    }
    StampNote *n = &t->note[t->count++];
    n->place = place;
    n->value = value;
}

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
    unsigned laid;      // a number no other matrix has, and a new one when the entries give up their places
    bool whole;         // solved from end to end, with nothing taken over from the last solve. For the test
    StampTape *tape;    // where additions are written down and not added, or NULL
    bool lent;          // a copy of this struct for another thread, which must not give out places
    /* For a matrix that is not emptied between solves, and 0 for any other: a number for what it holds, the number
       of what it held before, and the entries in which the two may differ */
    unsigned filled, follows;
    const int *changed;
    int num_changed;
} Matrix;

// Vector structure
typedef struct {
    int size;
    double *data;
    double *low;
    StampTape *tape;    // as in Matrix
} Vector;

/* How many entries `cell` keeps */
static inline int matrix_entries(const Matrix *m) { return m->used ? m->uses : m->rows * m->cols; }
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
void matrix_forget_circuit(void);       /* those put aside are given back, as they have the places of another circuit */
void matrix_zero(Matrix *m);
/* Clear entries for another solve of the same circuit, keeping sparse slot places. */
void matrix_reset(Matrix *m);
/* The entries of a matrix were written over, only these of them, or any of them if `changed` is NULL. The list has to
   last until the matrix is solved. */
void matrix_refilled(Matrix *m, const int *changed, int num_changed);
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
    if (m->tape) stamp_note(m->tape, k, val);
    else add_exact(&m->cell[2 * k], &m->cell[2 * k + 1], val);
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
    if (!v || idx < 0 || idx >= v->size) return;
    if (v->tape) stamp_note(v->tape, ~idx, val);
    else add_exact(&v->data[idx], &v->low[idx], val);
}
double vector_norm(Vector *v);

/* Cached dense LU factorization for small systems (n <= 32) whose matrix repeats across steps. */
typedef struct DenseLU {
    int n;
    bool valid;
    unsigned filled;            // Matrix.filled of the matrix this is of, if it has one
    double pivot_ratio;
    double col_pivot[32];
    int piv[32];
    double a_orig[32 * 32];
    double lu[32 * 32];
} DenseLU;

/* How many rows large solves have taken over from the one before since the program began */
unsigned long long matrix_rows_kept(void);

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
