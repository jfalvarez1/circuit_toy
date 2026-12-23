/**
 * Circuit Playground - Matrix Operations Implementation
 */

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "matrix.h"

/* Add val to *sum and keep what rounding drops from the total in *low. */
static void add_exact(double *sum, double *low, double val) {
    double a = *sum, s = a + val, part = s - a;
    *low += (a - (s - part)) + (val - part);
    *sum = s;
}

Matrix *matrix_create(int rows, int cols) {
    Matrix *m = malloc(sizeof(Matrix));
    if (!m) return NULL;

    m->rows = rows;
    m->cols = cols;
    m->extended = false;
    m->data = calloc(2 * (size_t)(rows * cols), sizeof(double));

    if (!m->data) {
        free(m);
        return NULL;
    }
    m->low = m->data + rows * cols;

    return m;
}

void matrix_free(Matrix *m) {
    if (m) {
        free(m->data);
        free(m);
    }
}

void matrix_zero(Matrix *m) {
    if (m && m->data) {
        memset(m->data, 0, 2 * (size_t)(m->rows * m->cols) * sizeof(double));
    }
}

double matrix_get(Matrix *m, int row, int col) {
    if (!m || row < 0 || row >= m->rows || col < 0 || col >= m->cols) {
        return 0.0;
    }
    return m->data[row * m->cols + col];
}

void matrix_set(Matrix *m, int row, int col, double val) {
    if (m && row >= 0 && row < m->rows && col >= 0 && col < m->cols) {
        m->data[row * m->cols + col] = val;
        m->low[row * m->cols + col] = 0;
    }
}

void matrix_add(Matrix *m, int row, int col, double val) {
    if (m && row >= 0 && row < m->rows && col >= 0 && col < m->cols) {
        add_exact(&m->data[row * m->cols + col], &m->low[row * m->cols + col], val);
    }
}

Matrix *matrix_clone(Matrix *m) {
    if (!m) return NULL;

    Matrix *clone = matrix_create(m->rows, m->cols);
    if (clone) {
        memcpy(clone->data, m->data, 2 * (size_t)(m->rows * m->cols) * sizeof(double));
    }
    return clone;
}

Vector *vector_create(int size) {
    Vector *v = malloc(sizeof(Vector));
    if (!v) return NULL;

    v->size = size;
    v->data = calloc(2 * (size_t)size, sizeof(double));

    if (!v->data) {
        free(v);
        return NULL;
    }
    v->low = v->data + size;

    return v;
}

void vector_free(Vector *v) {
    if (v) {
        free(v->data);
        free(v);
    }
}

void vector_zero(Vector *v) {
    if (v && v->data) {
        memset(v->data, 0, 2 * (size_t)v->size * sizeof(double));
    }
}

double vector_get(Vector *v, int idx) {
    if (!v || idx < 0 || idx >= v->size) {
        return 0.0;
    }
    return v->data[idx];
}

void vector_set(Vector *v, int idx, double val) {
    if (v && idx >= 0 && idx < v->size) {
        v->data[idx] = val;
        v->low[idx] = 0;
    }
}

void vector_add(Vector *v, int idx, double val) {
    if (v && idx >= 0 && idx < v->size) {
        add_exact(&v->data[idx], &v->low[idx], val);
    }
}

Vector *vector_clone(Vector *v) {
    if (!v) return NULL;

    Vector *clone = vector_create(v->size);
    if (clone) {
        memcpy(clone->data, v->data, 2 * (size_t)v->size * sizeof(double));
    }
    return clone;
}

double vector_norm(Vector *v) {
    if (!v) return 0.0;

    double sum = 0.0;
    for (int i = 0; i < v->size; i++) {
        sum += v->data[i] * v->data[i];
    }
    return sqrt(sum);
}

/* ---- Extended precision ----
   A capacitor of C stands in the matrix as C/dt. Float it on leakage alone and its two rows are
   that number and its negative, with the leakage in the last few digits: at 1 uF and 0.1 ps it is
   1.7e7 S beside 1e-9 S, which is all sixteen. The difference across the capacitor still comes out
   right, but the level of the pair is decided by digits that are gone. It came out as -2 V, and the
   step control took the noise for a fast signal and shortened the step, which made it worse.

   So entries keep their rounding error as they are summed, and a solve that finds a pivot nearly
   cancelled is done again with pairs of doubles, good for about 31 digits. */
typedef struct { double hi, lo; } Pair;

/* A pivot this small beside the entries of its own column has kept five digits at most. */
#define PIVOT_CANCELLED 1e-11

static Pair pair(double hi, double lo) {
    double s = hi + lo;
    return (Pair){ s, lo - (s - hi) };
}

/* What rounding dropped from p = a * b. Without an instruction for it, fma is a slow library call. */
static double product_error(double a, double b, double p) {
#ifdef FP_FAST_FMA
    return fma(a, b, -p);
#else
    double s = 134217729.0 * a, t = 134217729.0 * b;       /* 2^27 + 1 splits a double in halves */
    double ah = s - (s - a), al = a - ah, bh = t - (t - b), bl = b - bh;
    return ((ah * bh - p) + ah * bl + al * bh) + al * bl;
#endif
}

/* a - f * b */
static Pair pair_less_product(Pair a, Pair f, Pair b) {
    double p = f.hi * b.hi, e = product_error(f.hi, b.hi, p) + (f.hi * b.lo + f.lo * b.hi);
    double s = a.hi - p, part = s - a.hi;
    return pair(s, (a.hi - (s - part)) - (p + part) + (a.lo - e));
}

static Pair pair_divide(Pair a, Pair b) {
    double q = a.hi / b.hi;
    Pair left = pair_less_product(a, (Pair){ q, 0 }, b);
    return pair(q, left.hi / b.hi);
}

void matrix_residual(const Matrix *A, Vector *b, const Vector *x) {
    for (int i = 0; i < A->rows; i++) {
        Pair r = { b->data[i], b->low[i] };
        for (int j = 0; j < A->cols; j++) {
            int k = i * A->cols + j;
            if (A->data[k] != 0 || A->low[k] != 0)
                r = pair_less_product(r, (Pair){ A->data[k], A->low[k] }, (Pair){ x->data[j], 0 });
        }
        b->data[i] = r.hi;
        b->low[i] = r.lo;
    }
}

/* The same elimination as linear_solve, with the same treatment of a row that decides nothing. */
static Vector *linear_solve_extended(const Matrix *A, const Vector *b) {
    int n = A->rows, w = n + 1;
    Pair *aug = malloc((size_t)n * w * sizeof(Pair));
    Vector *x = vector_create(n);
    if (!aug || !x) {
        free(aug);
        vector_free(x);
        return NULL;
    }
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) aug[i * w + j] = pair(A->data[i * n + j], A->low[i * n + j]);
        aug[i * w + n] = pair(b->data[i], b->low[i]);
    }
    for (int col = 0; col < n; col++) {
        int best = col;
        for (int row = col + 1; row < n; row++)
            if (fabs(aug[row * w + col].hi) > fabs(aug[best * w + col].hi)) best = row;
        if (best != col)
            for (int j = 0; j <= n; j++) {
                Pair t = aug[col * w + j];
                aug[col * w + j] = aug[best * w + j];
                aug[best * w + j] = t;
            }
        Pair pivot = aug[col * w + col];
        if (fabs(pivot.hi) < 1e-15) {
            if (fabs(aug[col * w + n].hi) > 1e-9) {
                free(aug);
                vector_free(x);
                return NULL;
            }
            aug[col * w + col] = (Pair){ 1, 0 };
            aug[col * w + n] = (Pair){ 0, 0 };
            continue;
        }
        for (int row = col + 1; row < n; row++) {
            if (aug[row * w + col].hi == 0) continue;
            Pair factor = pair_divide(aug[row * w + col], pivot);
            for (int j = col + 1; j <= n; j++)
                if (aug[col * w + j].hi != 0)
                    aug[row * w + j] = pair_less_product(aug[row * w + j], factor, aug[col * w + j]);
            aug[row * w + col] = (Pair){ 0, 0 };
        }
    }
    /* Keep both halves of each answer until every row above has used it. */
    for (int i = n - 1; i >= 0; i--) {
        Pair sum = aug[i * w + n];
        for (int j = i + 1; j < n; j++)
            if (aug[i * w + j].hi != 0) sum = pair_less_product(sum, aug[i * w + j], aug[j * w + n]);
        aug[i * w + n] = pair_divide(sum, aug[i * w + i]);
        x->data[i] = aug[i * w + n].hi;
    }
    free(aug);
    return x;
}

/**
 * Solve linear system Ax = b using Gaussian elimination with partial pivoting
 */
Vector *linear_solve(Matrix *A, Vector *b) {
    if (!A || !b || A->rows != A->cols || A->rows != b->size) {
        return NULL;
    }

    int n = A->rows;

    // Create augmented matrix [A|b]
    double *aug = malloc((size_t)(n + 1) * (n + 1) * sizeof(double));
    if (!aug) return NULL;
    double *peak = aug + (size_t)n * (n + 1);       /* the largest entry of each column */
    for (int j = 0; j < n; j++) peak[j] = 0;

    // Copy A and b into augmented matrix
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            double entry = A->data[i * n + j], size = fabs(entry);
            aug[i * (n + 1) + j] = entry;
            if (size > peak[j]) peak[j] = size;
        }
        aug[i * (n + 1) + n] = b->data[i];
    }

    // Forward elimination with partial pivoting
    for (int col = 0; col < n; col++) {
        // Find pivot
        int max_row = col;
        double max_val = fabs(aug[col * (n + 1) + col]);

        for (int row = col + 1; row < n; row++) {
            double val = fabs(aug[row * (n + 1) + col]);
            if (val > max_val) {
                max_val = val;
                max_row = row;
            }
        }

        // Swap rows if needed
        if (max_row != col) {
            for (int j = 0; j <= n; j++) {
                double temp = aug[col * (n + 1) + j];
                aug[col * (n + 1) + j] = aug[max_row * (n + 1) + j];
                aug[max_row * (n + 1) + j] = temp;
            }
        }

        double pivot = aug[col * (n + 1) + col];
        if (fabs(pivot) < PIVOT_CANCELLED * peak[col]) {
            free(aug);
            A->extended = true;
            return linear_solve_extended(A, b);
        }

        // Check for singular matrix
        if (fabs(pivot) < 1e-15) {
            /* The column is all zero after pivoting, so this variable is not determined by the
               system. That happens constantly and harmlessly in an editor - a terminal nobody has
               wired yet has an all-zero row - and the answer for it is zero, not b/1e-15.

               Faking the pivot at 1e-15 and dividing by it was the old behaviour, and where the
               right-hand side was also zero it happened to give zero back. Where it was NOT zero
               the equation says 0 = something, which has no solution, and the divide turned that
               into a number around 1e15 that the solver then reported as an answer.

               So: an undetermined variable is set to zero, and an inconsistent row is a failure
               the caller can see. */
            double rhs = aug[col * (n + 1) + n];
            if (fabs(rhs) > 1e-9) {
                free(aug);
                return NULL;
            }
            aug[col * (n + 1) + col] = 1.0;
            aug[col * (n + 1) + n] = 0.0;
            continue;                       /* the column below is already zero */
        }

        // Eliminate column. Most rows of a circuit have nothing in it.
        for (int row = col + 1; row < n; row++) {
            if (aug[row * (n + 1) + col] == 0) continue;
            double factor = aug[row * (n + 1) + col] / pivot;
            for (int j = col; j <= n; j++) {
                aug[row * (n + 1) + j] -= factor * aug[col * (n + 1) + j];
            }
        }
    }

    // Back substitution
    Vector *x = vector_create(n);
    if (!x) {
        free(aug);
        return NULL;
    }

    for (int i = n - 1; i >= 0; i--) {
        double sum = aug[i * (n + 1) + n];
        for (int j = i + 1; j < n; j++) {
            sum -= aug[i * (n + 1) + j] * x->data[j];
        }
        double diag = aug[i * (n + 1) + i];
        x->data[i] = (fabs(diag) > 1e-15) ? sum / diag : 0.0;
    }

    free(aug);
    return x;
}
