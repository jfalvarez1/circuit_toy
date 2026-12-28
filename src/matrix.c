/**
 * Circuit Playground - Matrix Operations Implementation
 */

#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "matrix.h"
#if defined(_MSC_VER) && defined(_M_X64)
#include <intrin.h>
#define FUSED_ON_REQUEST
#endif

/* A circuit's matrix is nearly all zeros. From this size on it pays to know where the others are. */
#define SPARSE_FROM 64

/* Large matrices are used again rather than made and cleared from end to end */
static Matrix *g_spare[4];
static Matrix *g_scratch;       /* the one of matrix_create_scratch() */

int matrix_note(Matrix *m, int k) {
    if (!m->used) return k;
    if (m->slot[k]) return m->slot[k] - 1;
    if (m->lent) return -m->rows - 1 - k;        /* for the one who has it, see gather_notes() */
    if (m->uses == m->room) {
        int room = 2 * m->room;
        int *more = realloc(m->used, (size_t)room * sizeof *more);
        if (!more) abort();
        m->used = more;
        double *cell = realloc(m->cell, 2 * (size_t)room * sizeof *cell);
        if (!cell) abort();
        m->cell = cell;
        m->room = room;
    }
    m->cell[2 * m->uses] = m->cell[2 * m->uses + 1] = 0;
    m->used[m->uses] = k;
    m->slot[k] = ++m->uses;
    return m->uses - 1;
}

void stamp_tape_grow(StampTape *t) {
    int room = 2 * t->room + 256;
    StampNote *more = realloc(t->note, (size_t)room * sizeof *more);
    if (!more) return;
    t->note = more;
    t->room = room;
}

static unsigned g_laid;

/* Empty a large matrix, and its entries give up their places */
static void forget_places(Matrix *m) {
    m->laid = ++g_laid;
    m->filled = 0;
    for (int e = 0; e < m->uses; e++) m->slot[m->used[e]] = 0;
    m->uses = 0;
    m->extended = false;
    m->blocked = 0;
}

/* Empty a large matrix for its next use. The entries keep their places: the next use is nearly always the same
   circuit again, which writes to the same ones in the same order, and then nothing has to be found or listed
   anew. An entry nothing writes to any more stays as a zero. Now and then they are counted, and a matrix that is
   mostly such zeros starts afresh. */
#define RECOUNT_EVERY 256
static void forget_entries(Matrix *m) {
    if (++m->rounds % RECOUNT_EVERY == 0) {
        int live = 0;
        for (int e = 0; e < m->uses; e++) live += m->cell[2 * e] != 0 || m->cell[2 * e + 1] != 0;
        if (m->uses > 2 * live + 64) {
            forget_places(m);
            return;
        }
    }
    memset(m->cell, 0, 2 * (size_t)m->uses * sizeof *m->cell);
    m->filled = 0;
    m->extended = false;
    m->blocked = 0;
}

static Matrix *matrix_new(int rows, int cols, bool sparse) {
    Matrix *m = calloc(1, sizeof(Matrix));
    if (!m) return NULL;

    m->laid = ++g_laid;
    m->rows = rows;
    m->cols = cols;
    m->extended = false;
    m->blocked = 0;
    if (sparse) m->room = 8 * rows;
    m->cell = calloc(2 * (size_t)(sparse ? m->room : rows * cols), sizeof(double));

    if (!m->cell) {
        free(m);
        return NULL;
    }
    if (!sparse && rows == cols && rows > 0) {
        m->col_pivot = malloc((size_t)rows * sizeof(double));
        if (!m->col_pivot) {
            free(m->cell);
            free(m);
            return NULL;
        }
        for (int i = 0; i < rows; i++) m->col_pivot[i] = 1.0;
    }
    if (sparse) {
        m->used = malloc((size_t)m->room * sizeof *m->used);
        m->slot = calloc((size_t)(rows * cols), sizeof *m->slot);
        if (!m->used || !m->slot) {
            free(m->used);
            free(m->slot);
            free(m->cell);
            free(m);
            return NULL;
        }
    }

    return m;
}

Matrix *matrix_create(int rows, int cols) {
    bool sparse = rows == cols && rows >= SPARSE_FROM;
    for (int i = 0; sparse && i < 4; i++)
        if (g_spare[i] && g_spare[i]->rows == rows) {
            Matrix *again = g_spare[i];
            g_spare[i] = NULL;
            return again;
        }
    return matrix_new(rows, cols, sparse);
}

Matrix *matrix_create_scratch(int rows, int cols) {
    bool sparse = rows == cols && rows >= SPARSE_FROM;
    if (sparse && g_scratch && g_scratch->rows == rows) {
        Matrix *again = g_scratch;
        g_scratch = NULL;
        return again;
    }
    Matrix *m = matrix_new(rows, cols, sparse);
    if (m) m->scratch = sparse;
    return m;
}

static void give_back(Matrix *m) {
    if (!m) return;
    free(m->used);
    free(m->slot);
    free(m->col_pivot);
    free(m->cell);
    free(m);
}

void matrix_free(Matrix *m) {
    if (!m) return;
    if (m->scratch) {
        forget_places(m);
        Matrix *old = g_scratch;
        g_scratch = m;
        if (!old) return;
        m = old;                /* of another size */
    } else if (m->used) {
        forget_entries(m);
        for (int i = 0; i < 4; i++) {
            Matrix *old = g_spare[i];
            if (old && old->rows == m->rows) continue;
            g_spare[i] = m;
            if (!old) return;
            m = old;            /* a size no longer in use makes way */
            break;
        }
    }
    give_back(m);
}

/* The places go into the order in which a circuit is solved, and that into the last digit. With those of the circuit before,
   the same circuit would not give the same twice. Nor with as many put aside as another one left, or with its order. */
static void plan_drop(void);
void matrix_forget_circuit(void) {
    plan_drop();
    for (int i = 0; i < 4; i++) give_back(g_spare[i]), g_spare[i] = NULL;
    give_back(g_scratch);
    g_scratch = NULL;
}

void matrix_zero(Matrix *m) {
    if (m && m->used) {
        forget_places(m);
    } else if (m && m->cell) {
        memset(m->cell, 0, 2 * (size_t)(m->rows * m->cols) * sizeof(double));
        m->filled = 0;
    }
}

void matrix_reset(Matrix *m) {
    if (!m) return;
    if (m->used) {
        forget_entries(m);
    } else if (m->cell) {
        memset(m->cell, 0, 2 * (size_t)(m->rows * m->cols) * sizeof(double));
        m->filled = 0;
        m->extended = false;
        m->blocked = 0;
    }
    m->pivot = 1;
}

void matrix_refilled(Matrix *m, const int *changed, int num_changed) {
    static unsigned number;
    m->follows = changed ? m->filled : 0;
    m->filled = ++number ? number : ++number;
    m->changed = changed;
    m->num_changed = num_changed;
    m->extended = false;
    m->blocked = 0;
    m->pivot = 1;
}

double matrix_get(Matrix *m, int row, int col) {
    if (!m || row < 0 || row >= m->rows || col < 0 || col >= m->cols) {
        return 0.0;
    }
    return MAT(m, row * m->cols + col);
}

void matrix_set(Matrix *m, int row, int col, double val) {
    if (m && row >= 0 && row < m->rows && col >= 0 && col < m->cols) {
        int at = matrix_note(m, row * m->cols + col);
        m->cell[2 * at] = val;
        m->cell[2 * at + 1] = 0;
    }
}

Matrix *matrix_clone(Matrix *m) {
    if (!m) return NULL;

    Matrix *clone = matrix_create(m->rows, m->cols);
    if (clone && m->used) {
        for (int i = 0; i < m->uses; i++) {
            int at = matrix_note(clone, m->used[i]);
            clone->cell[2 * at] = m->cell[2 * i];
            clone->cell[2 * at + 1] = m->cell[2 * i + 1];
        }
    } else if (clone) {
        memcpy(clone->cell, m->cell, 2 * (size_t)(m->rows * m->cols) * sizeof(double));
    }
    return clone;
}

Vector *vector_create(int size) {
    Vector *v = malloc(sizeof(Vector));
    if (!v) return NULL;

    v->size = size;
    v->tape = NULL;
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

void vector_set(Vector *v, int idx, double val) {
    if (v && idx >= 0 && idx < v->size) {
        v->data[idx] = val;
        v->low[idx] = 0;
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
/* And one this small has no size at all. A leak of 1e-12 S divided by a gain of 1000 S is a pivot like any other: at a
   limit of 1e-15 a net that a source holds at 5 V came out at 0 V beside a controlled source with nothing on it. */
#define NOTHING 1e-300

static Pair pair(double hi, double lo) {
    double s = hi + lo;
    return (Pair){ s, lo - (s - hi) };
}

#ifdef FUSED_ON_REQUEST
#define ALWAYS_INLINE static __forceinline
/* Whether this processor multiplies and adds with one rounding, and the system keeps the registers it does that in */
static bool fused_here(void) {
    static int known = -1;
    if (known < 0) {
        int r[4];
        __cpuid(r, 1);
        known = r[2] >> 12 & 1 && r[2] >> 27 & 1 && (_xgetbv(0) & 6) == 6;
    }
    return known;
}
#else
#define ALWAYS_INLINE static inline
#endif

/* What rounding dropped from p = a * b. Without an instruction for it, fma is a slow library call. `fused` says that
   this processor has the instruction though the compiler could not count on it. The answer is the same. */
ALWAYS_INLINE double product_error(double a, double b, double p, bool fused) {
#ifdef FP_FAST_FMA
    (void)fused;
    return fma(a, b, -p);
#else
#ifdef FUSED_ON_REQUEST
    if (fused) return _mm_cvtsd_f64(_mm_fmsub_sd(_mm_set_sd(a), _mm_set_sd(b), _mm_set_sd(p)));
#else
    (void)fused;
#endif
    double s = 134217729.0 * a, t = 134217729.0 * b;       /* 2^27 + 1 splits a double in halves */
    double ah = s - (s - a), al = a - ah, bh = t - (t - b), bl = b - bh;
    return ((ah * bh - p) + ah * bl + al * bh) + al * bl;
#endif
}

/* a - f * b */
ALWAYS_INLINE Pair less_product(Pair a, Pair f, Pair b, bool fused) {
    double p = f.hi * b.hi, e = product_error(f.hi, b.hi, p, fused) + (f.hi * b.lo + f.lo * b.hi);
    double s = a.hi - p, part = s - a.hi;
    return pair(s, (a.hi - (s - part)) - (p + part) + (a.lo - e));
}

ALWAYS_INLINE Pair divide(Pair a, Pair b, bool fused) {
    double q = a.hi / b.hi;
    Pair left = less_product(a, (Pair){ q, 0 }, b, fused);
    return pair(q, left.hi / b.hi);
}

static Pair pair_less_product(Pair a, Pair f, Pair b) { return less_product(a, f, b, false); }
static Pair pair_divide(Pair a, Pair b) { return divide(a, b, false); }

bool matrix_holds(const Matrix *A, const Vector *b, const Vector *x, double most) {
    int n = A->rows;
    double *sum = malloc(2 * (size_t)n * sizeof *sum), *size = sum + n;
    if (!sum) return false;
    for (int i = 0; i < n; i++) sum[i] = -b->data[i], size[i] = fabs(sum[i]);
    for (int e = 0; e < (A->used ? A->uses : n * n); e++) {
        int k = A->used ? A->used[e] : e, i = k / n;
        double term = A->cell[2 * e] * x->data[k - i * n];
        sum[i] += term;
        size[i] += fabs(term);
    }
    bool holds = true;
    for (int i = 0; i < n && holds; i++) holds = fabs(sum[i]) <= most * size[i];
    free(sum);
    return holds;
}

void matrix_residual(const Matrix *A, Vector *b, const Vector *x) {
    if (A->used) {
        for (int e = 0; e < A->uses; e++) {
            int k = A->used[e], i = k / A->cols;
            Pair r = pair_less_product((Pair){ b->data[i], b->low[i] }, (Pair){ A->cell[2 * e], A->cell[2 * e + 1] },
                                       (Pair){ x->data[k - i * A->cols], 0 });
            b->data[i] = r.hi;
            b->low[i] = r.lo;
        }
        return;
    }
    for (int i = 0; i < A->rows; i++) {
        Pair r = { b->data[i], b->low[i] };
        for (int j = 0; j < A->cols; j++) {
            int k = i * A->cols + j;
            if (MAT(A, k) != 0 || MAT_LOW(A, k) != 0)
                r = pair_less_product(r, (Pair){ MAT(A, k), MAT_LOW(A, k) }, (Pair){ x->data[j], 0 });
        }
        b->data[i] = r.hi;
        b->low[i] = r.lo;
    }
}

/* The same elimination as linear_solve, with the same treatment of a row that decides nothing. */
static Vector *linear_solve_extended(Matrix *A, const Vector *b) {
    int n = A->rows, w = n + 1;
    Pair *aug = malloc((size_t)n * w * sizeof(Pair));
    Vector *x = vector_create(n);
    if (!aug || !x) {
        free(aug);
        vector_free(x);
        return NULL;
    }
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) aug[i * w + j] = pair(MAT(A, i * n + j), MAT_LOW(A, i * n + j));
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
            if (!(fabs(aug[col * w + n].hi) <= 1e-9)) {
                A->blocked = col + 1;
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

/* ---- Large systems ----
   Elimination that touches only entries in use. The next pivot is the one that adds the fewest new entries
   (Markowitz, 1957), among those at least a tenth of the largest in their column. There are so few entries
   that all of it is done in pairs of doubles. */
typedef struct { int start, count, room; } Span;
typedef struct { int *at, count, room; } Tape;

typedef struct {
    int n, *col, ends, col_room;                /* the entries of every row, one after another */
    Pair *val;
    int *slot, slots;                           /* the number an entry keeps when it moves, in order of arrival */
    Tape *tape;                                 /* where to write down what is done, or NULL */
    int *row, rows_end, row_room;               /* which rows each column is in; spent rows stay listed */
    Span *of_row, *of_col;
    int *live, *place;
    bool *row_done, *col_done;
    int *pivot_row, *pivot_col;
} Sparse;

static void tape_put(Tape *t, int v) {
    if (t->count == t->room) {
        t->room = 2 * t->room + 1024;
        int *more = realloc(t->at, (size_t)t->room * sizeof *more);
        if (!more) abort();
        t->at = more;
    }
    t->at[t->count++] = v;
}

static void sparse_free(Sparse *s) {
    free(s->col);
    free(s->val);
    free(s->slot);
    free(s->row);
    free(s->of_row);
    free(s->of_col);
    free(s->live);
    free(s->place);
    free(s->row_done);
    free(s->col_done);
    free(s->pivot_row);
    free(s->pivot_col);
}

/* A row that has outgrown its place moves to the end. */
static bool row_append(Sparse *s, int r, int c, Pair v) {
    Span *w = &s->of_row[r];
    if (w->count == w->room) {
        int room = 2 * w->room + 4;
        if (s->ends + room > s->col_room) {
            int more = 2 * s->col_room + room;
            int *col = realloc(s->col, (size_t)more * sizeof *col);
            if (col) s->col = col;
            Pair *val = realloc(s->val, (size_t)more * sizeof *val);
            if (val) s->val = val;
            int *slot = realloc(s->slot, (size_t)more * sizeof *slot);
            if (slot) s->slot = slot;
            if (!col || !val || !slot) return false;
            s->col_room = more;
        }
        memcpy(s->col + s->ends, s->col + w->start, (size_t)w->count * sizeof *s->col);
        memcpy(s->val + s->ends, s->val + w->start, (size_t)w->count * sizeof *s->val);
        memcpy(s->slot + s->ends, s->slot + w->start, (size_t)w->count * sizeof *s->slot);
        w->start = s->ends;
        w->room = room;
        s->ends += room;
    }
    s->col[w->start + w->count] = c;
    s->slot[w->start + w->count] = s->slots++;
    s->val[w->start + w->count++] = v;
    w = &s->of_col[c];
    if (w->count == w->room) {
        int room = 2 * w->room + 4;
        if (s->rows_end + room > s->row_room) {
            int more = 2 * s->row_room + room;
            int *row = realloc(s->row, (size_t)more * sizeof *row);
            if (!row) return false;
            s->row = row;
            s->row_room = more;
        }
        memcpy(s->row + s->rows_end, s->row + w->start, (size_t)w->count * sizeof *s->row);
        w->start = s->rows_end;
        w->room = room;
        s->rows_end += room;
    }
    s->row[w->start + w->count++] = r;
    s->live[c]++;
    return true;
}

static int find_in_row(const Sparse *s, int r, int c) {
    const Span *w = &s->of_row[r];
    for (int i = w->start; i < w->start + w->count; i++) if (s->col[i] == c) return i;
    return -1;
}

static bool sparse_load(Sparse *s, const Matrix *A, const int *key, int keys, Tape *tape) {
    int n = A->rows;
    size_t size = (size_t)n;
    *s = (Sparse){ .n = n, .tape = tape };
    s->col_room = s->row_room = 4 * keys + 8 * n;
    s->col = malloc((size_t)s->col_room * sizeof *s->col);
    s->val = malloc((size_t)s->col_room * sizeof *s->val);
    s->slot = malloc((size_t)s->col_room * sizeof *s->slot);
    s->row = malloc((size_t)s->row_room * sizeof *s->row);
    s->of_row = calloc(size, sizeof *s->of_row);
    s->of_col = calloc(size, sizeof *s->of_col);
    s->live = calloc(size, sizeof *s->live);
    s->place = calloc(size, sizeof *s->place);
    s->row_done = calloc(size, sizeof *s->row_done);
    s->col_done = calloc(size, sizeof *s->col_done);
    s->pivot_row = malloc(size * sizeof *s->pivot_row);
    s->pivot_col = malloc(size * sizeof *s->pivot_col);
    if (!key || !s->col || !s->val || !s->slot || !s->row || !s->of_row || !s->of_col || !s->live || !s->place || !s->row_done ||
        !s->col_done || !s->pivot_row || !s->pivot_col) return false;
    for (int e = 0; e < keys; e++) {
        int k = key[e], r = k / n;
        if (!row_append(s, r, k - r * n, pair(MAT(A, k), MAT_LOW(A, k)))) return false;
    }
    return true;
}

/* The best pivot among the few emptiest columns. Marks a column that has nothing left as done. */
static bool choose_pivot(Sparse *s, int *row, int *col) {
    enum { LOOK = 4 };
    int near[LOOK], found = 0;
    for (int c = 0; c < s->n; c++) {
        if (s->col_done[c]) continue;
        int at = found < LOOK ? found++ : LOOK;
        while (at > 0 && s->live[near[at-1]] > s->live[c]) {
            if (at < LOOK) near[at] = near[at-1];
            at--;
        }
        if (at < LOOK) near[at] = c;
    }
    double least = INFINITY, largest = 0;
    bool any = false;
    for (int i = 0; i < found; i++) {
        int c = near[i];
        const Span *w = &s->of_col[c];
        double top = 0;
        if (any && (double)(s->live[c] - 1) * (s->live[c] - 1) > least) break;
        for (int j = w->start; j < w->start + w->count; j++)
            if (!s->row_done[s->row[j]]) {
                int e = find_in_row(s, s->row[j], c);
                if (e >= 0) top = fmax(top, fabs(s->val[e].hi));
            }
        if (!(top >= 1e-15)) { s->col_done[c] = true; continue; }
        for (int j = w->start; j < w->start + w->count; j++) {
            int r = s->row[j], e = s->row_done[r] ? -1 : find_in_row(s, r, c);
            if (e < 0) continue;
            double size = fabs(s->val[e].hi), cost = (double)(s->of_row[r].count - 1) * (s->live[c] - 1);
            if (size < .1 * top || cost > least || (cost == least && size <= largest)) continue;
            least = cost;
            largest = size;
            *row = r;
            *col = c;
            any = true;
        }
    }
    return any;
}

/* Eliminates. Returns how many pivots there were, or -1 without memory. `b` may be NULL. */
static int sparse_reduce(Sparse *s, Pair *b) {
    int done = 0;
    for (;;) {
        int p = -1, c = -1;
        while (!choose_pivot(s, &p, &c)) {
            bool left = false;
            for (int j = 0; j < s->n && !left; j++) left = !s->col_done[j];
            if (!left) return done;
        }
        int at = find_in_row(s, p, c), rows = 0, rows_at = 0;
        Pair top = s->val[at];
        if (s->tape) {
            tape_put(s->tape, s->slot[at]);
            tape_put(s->tape, p);
            rows_at = s->tape->count;
            tape_put(s->tape, 0);
        }
        s->row_done[p] = s->col_done[c] = true;
        s->pivot_row[done] = p;
        s->pivot_col[done++] = c;
        int count = s->of_row[p].count;
        for (int j = 0; j < count; j++) s->live[s->col[s->of_row[p].start + j]]--;
        int listed = s->of_col[c].count;
        for (int i = 0; i < listed; i++) {
            int r = s->row[s->of_col[c].start + i];
            if (s->row_done[r]) continue;
            int e = find_in_row(s, r, c);
            if (e < 0) continue;
            Pair factor = pair_divide(s->val[e], top);
            Span *w = &s->of_row[r];
            int last = w->start + --w->count;
            if (s->tape) {
                rows++;
                tape_put(s->tape, r);
                tape_put(s->tape, s->slot[e]);
                tape_put(s->tape, count - 1);
            }
            s->col[e] = s->col[last];
            s->val[e] = s->val[last];
            s->slot[e] = s->slot[last];
            for (int j = 0; j < w->count; j++) s->place[s->col[w->start + j]] = j + 1;
            for (int j = 0; j < count; j++) {
                int from = s->of_row[p].start + j, k = s->col[from];
                if (k == c) continue;
                if (s->tape) {
                    tape_put(s->tape, s->place[k] ? s->slot[w->start + s->place[k] - 1] : s->slots);
                    tape_put(s->tape, s->slot[from]);
                }
                if (s->place[k]) {
                    Pair *v = &s->val[w->start + s->place[k] - 1];
                    *v = pair_less_product(*v, factor, s->val[from]);
                } else if (!row_append(s, r, k, pair_less_product((Pair){ 0, 0 }, factor, s->val[from]))) {
                    return -1;
                }
            }
            for (int j = 0; j < w->count; j++) s->place[s->col[w->start + j]] = 0;
            if (b) b[r] = pair_less_product(b[r], factor, b[p]);
        }
        if (s->tape) s->tape->at[rows_at] = rows;
    }
}

/* The entries that are not zero, and those of `also` that are zero now but were not before */
static int *keys_in_use(const Matrix *A, const int *also, int others, int *count) {
    int all = A->used ? A->uses : A->rows * A->rows, n = 0;
    int *key = malloc(((size_t)all + others + 1) * sizeof *key);
    if (!key) return NULL;
    for (int e = 0; e < all; e++) {
        int k = A->used ? A->used[e] : e;
        if (A->cell[2 * e] != 0 || A->cell[2 * e + 1] != 0) key[n++] = k;
    }
    int now = n;
    for (int e = 0; e < others; e++) if (MAT(A, also[e]) == 0 && MAT_LOW(A, also[e]) == 0) key[n++] = also[e];
    *count = 2 * n > 3 * now ? now : n;         /* too many: they were of another circuit */
    return key;
}

/* ---- The same elimination again ----
   From one solve of a circuit to the next the numbers change, and hardly ever which entries are in use. So the
   order found above is kept with every step it led to, and the next solve repeats those. The pivots may be poor
   ones by then: at first each is at least a tenth of what is left in its column. Once one is less than 1/AGAIN_MOST
   of it, the order is found afresh. A poor pivot costs as many digits as it is small, and there are 31.

   Without a bent part in the circuit not even the numbers change for as long as the step keeps its length, and only
   the right side is taken through the steps. */
#define AGAIN_MOST 1e3

typedef struct { int key, slot; } Place;

static struct {
    int n, keys, slots, *key;                   /* entry e of the matrix is slot e */
    Place *sorted;
    Tape down, up;                              /* the elimination, and the way back through the pivots */
    Pair *val;                                  /* what the elimination left. Where an entry went, its factor */
    Pair *now, *was;                            /* the entries it began with, this time and last */
    bool worked;                                /* `was` and `val` are of a solve that went through */
    /* Where the entry at each position of the last matrix went: its key, and its slot or -1 for none. The next
       matrix is nearly always filled in the same order, and then needs no search. */
    int *seen_key, *seen_slot, seen, seen_room;
    unsigned laid;                              /* the last matrix, if it had its entries where this one has: Matrix.laid */
    int laid_uses;
    unsigned filled;                            /* and Matrix.filled of it, if it has one */
    /* A row comes out as it did last time if nothing in it has changed, and nothing in the rows taken away from it. */
    int *row_of;                                /* the row each slot is in */
    int *from, *to, steps;                      /* row `from` is taken away from row `to`, in this order */
    unsigned char *moved;                       /* a row: it comes out another way than last time */
    unsigned long long kept;                    /* rows that did not, over all solves */
} g_plan;

unsigned long long matrix_rows_kept(void) { return g_plan.kept; }

static int by_key(const void *a, const void *b) {
    int x = ((const Place *)a)->key, y = ((const Place *)b)->key;
    return (x > y) - (x < y);
}

static void plan_drop(void) {
    free(g_plan.key);
    free(g_plan.sorted);
    free(g_plan.val);
    free(g_plan.now);
    free(g_plan.was);
    free(g_plan.row_of);
    free(g_plan.from);
    free(g_plan.moved);
    g_plan.row_of = g_plan.from = g_plan.to = NULL;
    g_plan.moved = NULL;
    g_plan.key = NULL;
    g_plan.sorted = NULL;
    g_plan.val = g_plan.now = g_plan.was = NULL;
    g_plan.worked = false;
    g_plan.n = g_plan.keys = 0;
    g_plan.down.count = g_plan.up.count = 0;
    g_plan.seen = 0;
}

/* Takes over `key` */
static void plan_keep(const Sparse *s, int *key, int keys) {
    g_plan.key = key;
    g_plan.keys = keys;
    g_plan.slots = s->slots;
    g_plan.seen = 0;
    g_plan.sorted = malloc((size_t)keys * sizeof *g_plan.sorted);
    g_plan.val = malloc((size_t)s->slots * sizeof *g_plan.val);
    g_plan.now = malloc((size_t)keys * sizeof *g_plan.now);
    g_plan.was = malloc((size_t)keys * sizeof *g_plan.was);
    if (!g_plan.sorted || !g_plan.val || !g_plan.now || !g_plan.was) { plan_drop(); return; }
    for (int e = 0; e < keys; e++) g_plan.sorted[e] = (Place){ key[e], e };
    qsort(g_plan.sorted, (size_t)keys, sizeof *g_plan.sorted, by_key);
    for (int k = s->n - 1; k >= 0; k--) {
        int r = s->pivot_row[k], c = s->pivot_col[k];
        const Span *w = &s->of_row[r];
        tape_put(&g_plan.up, r);
        tape_put(&g_plan.up, c);
        tape_put(&g_plan.up, s->slot[find_in_row(s, r, c)]);
        tape_put(&g_plan.up, w->count - 1);
        for (int i = w->start; i < w->start + w->count; i++) {
            if (s->col[i] == c) continue;
            tape_put(&g_plan.up, s->col[i]);
            tape_put(&g_plan.up, s->slot[i]);
        }
    }
    /* Which row each slot is in, and which rows meet: counted first, then written down */
    for (int pass = 0; pass < 2; pass++) {
        if (pass) {
            g_plan.row_of = malloc((size_t)s->slots * sizeof *g_plan.row_of);
            g_plan.from = malloc(2 * (size_t)(g_plan.steps + 1) * sizeof *g_plan.from);
            g_plan.moved = malloc((size_t)s->n);
            if (!g_plan.row_of || !g_plan.from || !g_plan.moved) { plan_drop(); return; }
            g_plan.to = g_plan.from + g_plan.steps + 1;
            for (int i = 0; i < keys; i++) g_plan.row_of[i] = key[i] / s->n;
        }
        g_plan.steps = 0;
        for (const int *t = g_plan.down.at, *end = t + g_plan.down.count; t < end; ) {
            int p = t[1], rows = t[2];
            for (t += 3; rows-- > 0; g_plan.steps++) {
                int r = t[0], entry = t[1], count = t[2];
                if (pass) g_plan.from[g_plan.steps] = p, g_plan.to[g_plan.steps] = r, g_plan.row_of[entry] = r;
                for (t += 3; count > 0; count--, t += 2) if (pass) g_plan.row_of[t[0]] = r;
            }
        }
    }
    g_plan.n = s->n;
}

/* Not the same number bit for bit, which 0 and -0 are not */
static inline bool other_bits(Pair a, Pair b) {
    unsigned long long x[2], y[2];
    memcpy(x, &a, sizeof x);
    memcpy(y, &b, sizeof y);
    return ((x[0] ^ y[0]) | (x[1] ^ y[1])) != 0;
}

/* The entries of a matrix that has them where the last one had them: which rows did they change in? False if one the
   order does not have is no longer zero. */
static inline bool changes_in_place(const Matrix *A, bool *same) {
    Pair *was = g_plan.was;
    const bool known = g_plan.filled && (A->filled == g_plan.filled || A->follows == g_plan.filled);
    const int count = !known ? A->uses : A->filled == g_plan.filled ? 0 : A->num_changed;
    memset(g_plan.moved, 0, (size_t)A->rows);
    for (int i = 0; i < count; i++) {
        const int e = known ? A->changed[i] : i;
        const Pair a = pair(A->cell[2 * e], A->cell[2 * e + 1]);
        int at = g_plan.seen_slot[e];
        if (at < 0) {
            if (a.hi == 0 && a.lo == 0) continue;
            return false;
        }
        if (other_bits(a, was[at])) {
            was[at] = a;
            g_plan.moved[g_plan.row_of[at]] = 1;
            *same = false;
        }
    }
    return true;
}

/* The entries of any other matrix of this order, and which rows they changed in. False as above, or without memory. */
static bool changes_by_key(const Matrix *A, bool *same) {
    Pair *now = g_plan.now;
    memset(now, 0, (size_t)g_plan.keys * sizeof *now);
    if (A->uses > g_plan.seen_room) {
        int room = A->uses + A->uses / 2 + 16;
        int *keys = realloc(g_plan.seen_key, (size_t)room * sizeof *keys);
        if (!keys) return false;
        g_plan.seen_key = keys;
        int *slots = realloc(g_plan.seen_slot, (size_t)room * sizeof *slots);
        if (!slots) return false;
        g_plan.seen_slot = slots;
        g_plan.seen_room = room;
    }
    g_plan.laid_uses = -1;                                      /* until all of them are written down */
    for (int e = 0, next = 0; e < A->uses; e++) {
        int k = A->used[e], at;
        if (e < g_plan.seen && g_plan.seen_key[e] == k) at = g_plan.seen_slot[e];
        else {
            if (next < g_plan.keys && g_plan.key[next] == k) at = next;
            else {                                              /* a part was stamped another way than then */
                Place want = { k, 0 };
                const Place *found = bsearch(&want, g_plan.sorted, (size_t)g_plan.keys, sizeof want, by_key);
                at = found ? found->slot : -1;
            }
            g_plan.seen_key[e] = k;
            g_plan.seen_slot[e] = at;
        }
        if (at < 0) {                                           /* the order has no such entry: fine while it is zero */
            if (A->cell[2 * e] == 0 && A->cell[2 * e + 1] == 0) continue;
            return false;
        }
        now[at] = pair(A->cell[2 * e], A->cell[2 * e + 1]);
        next = at + 1;
    }
    if (A->uses > g_plan.seen) g_plan.seen = A->uses;
    g_plan.laid = A->laid;
    g_plan.laid_uses = A->uses;
    const Pair *was = g_plan.was;
    memset(g_plan.moved, !*same, (size_t)A->rows);
    for (int i = 0; *same && i < g_plan.keys; i++) *same = !other_bits(now[i], was[i]);
    if (!*same) for (int i = 0; i < g_plan.keys; i++) if (other_bits(now[i], was[i])) g_plan.moved[g_plan.row_of[i]] = 1;
    g_plan.now = g_plan.was;
    g_plan.was = now;
    return true;
}

/* False if there is no such order, or it no longer serves. A large circuit spends much of its time here. */
ALWAYS_INLINE bool solve_in_order(const Matrix *A, const Vector *b, Pair *y, Pair *z, Vector *x, bool fused) {
    int n = A->rows;
    if (g_plan.n != n) return false;
    Pair *val = g_plan.val;
    unsigned char *moved = g_plan.moved;
    bool same = g_plan.worked && !A->whole;
    bool in_place = same && g_plan.laid == A->laid && g_plan.laid_uses == A->uses;
    g_plan.worked = false;                                      /* until this one has gone through */
    if (!(in_place ? changes_in_place(A, &same) : changes_by_key(A, &same))) return false;
    g_plan.filled = A->filled;
    if (!same) {
        for (int i = 0; i < g_plan.steps; i++) moved[g_plan.to[i]] |= moved[g_plan.from[i]];
        for (int i = 0; i < g_plan.keys; i++) if (moved[g_plan.row_of[i]]) val[i] = g_plan.was[i];
        for (int i = g_plan.keys; i < g_plan.slots; i++) if (moved[g_plan.row_of[i]]) val[i] = pair(0, 0);
    }
    for (int i = 0; i < n; i++) g_plan.kept += !moved[i];
    for (int i = 0; i < n; i++) y[i] = pair(b->data[i], b->low[i]);
    const int *t = g_plan.down.at, *end = t + g_plan.down.count;
    while (t < end) {
        Pair top = val[*t++];
        int p = *t++, rows = *t++;
        if (!(fabs(top.hi) >= 1e-15)) return false;
        while (rows-- > 0) {
            int r = *t++;
            Pair *entry = &val[*t++], factor = *entry;
            int count = *t++;
            if (factor.hi == 0) { t += 2 * count; continue; }
            if (!moved[r]) t += 2 * count;
            else {
                if (!(fabs(factor.hi) <= AGAIN_MOST * fabs(top.hi))) return false;
                factor = *entry = divide(factor, top, fused);
                for (; count > 0; count--, t += 2) val[t[0]] = less_product(val[t[0]], factor, val[t[1]], fused);
            }
            y[r] = less_product(y[r], factor, y[p], fused);
        }
    }
    t = g_plan.up.at;
    end = t + g_plan.up.count;
    while (t < end) {
        Pair sum = y[t[0]], top = val[t[2]];
        int c = t[1], count = t[3];
        for (t += 4; count > 0; count--, t += 2) sum = less_product(sum, val[t[1]], z[t[0]], fused);
        z[c] = divide(sum, top, fused);
        x->data[c] = z[c].hi;
        if (!(fabs(z[c].hi) < INFINITY)) return false;          /* not finite, without a call to ask */
    }
    g_plan.worked = true;
    return true;
}

static bool solve_again(const Matrix *A, const Vector *b, Pair *y, Pair *z, Vector *x) {
#ifdef FUSED_ON_REQUEST
    if (fused_here()) return solve_in_order(A, b, y, z, x, true);
#endif
    return solve_in_order(A, b, y, z, x, false);
}

static Vector *linear_solve_sparse(Matrix *A, const Vector *b) {
    int n = A->rows;
    Sparse s;
    Pair *y = malloc((size_t)n * sizeof *y), *z = calloc((size_t)n, sizeof *z);
    Vector *x = vector_create(n);
    if (y && z && x && solve_again(A, b, y, z, x)) {
        free(y);
        free(z);
        A->extended = true;
        return x;
    }
    if (z) memset(z, 0, (size_t)n * sizeof *z);
    if (x) vector_zero(x);
    int keys = 0, *key = keys_in_use(A, g_plan.key, g_plan.n == n ? g_plan.keys : 0, &keys);
    plan_drop();
    bool ok = sparse_load(&s, A, key, keys, &g_plan.down) && y && z && x;
    int found = -1;
    if (ok) {
        for (int i = 0; i < n; i++) ok = ok && isfinite(b->data[i]), y[i] = pair(b->data[i], b->low[i]);
        for (int e = 0; e < A->uses; e++) ok = ok && isfinite(A->cell[2 * e]);
        found = ok ? sparse_reduce(&s, y) : -1;
    }
    /* What nothing determines is zero, as in linear_solve. A row left over with something in it is an
       equation no answer can satisfy. */
    for (int i = 0; i < n && found >= 0; i++)
        if (!s.row_done[i] && !(fabs(y[i].hi) <= 1e-9)) {
            A->blocked = i + 1;
            found = -1;
        }
    for (int k = found - 1; k >= 0; k--) {
        int r = s.pivot_row[k], c = s.pivot_col[k];
        const Span *w = &s.of_row[r];
        Pair sum = y[r], top = { 1, 0 };
        for (int i = w->start; i < w->start + w->count; i++) {
            if (s.col[i] == c) top = s.val[i];
            else sum = pair_less_product(sum, s.val[i], z[s.col[i]]);
        }
        z[c] = pair_divide(sum, top);
        x->data[c] = z[c].hi;
    }
    if (found == n) plan_keep(&s, key, keys);
    else free(key);
    sparse_free(&s);
    free(y);
    free(z);
    A->extended = true;
    if (found < 0) {
        vector_free(x);
        return NULL;
    }
    return x;
}

static int parity(const int *order, int n) {
    int sign = 1;
    bool *seen = calloc((size_t)n, sizeof *seen);
    for (int i = 0; seen && i < n; i++) {
        if (seen[i]) continue;
        int length = 0;
        for (int j = i; !seen[j]; j = order[j]) seen[j] = true, length++;
        if (length % 2 == 0) sign = -sign;
    }
    free(seen);
    return sign;
}

int matrix_sign(Matrix *A) {
    int n = A->rows, sign = 1;
    int keys = 0, *key = keys_in_use(A, NULL, 0, &keys);
    Sparse s;
    int found = sparse_load(&s, A, key, keys, NULL) ? sparse_reduce(&s, NULL) : -1;
    if (found == n) {
        for (int k = 0; k < n; k++) if (s.val[find_in_row(&s, s.pivot_row[k], s.pivot_col[k])].hi < 0) sign = -sign;
        sign *= parity(s.pivot_row, n) * parity(s.pivot_col, n);
    } else {
        sign = 0;
    }
    sparse_free(&s);
    free(key);
    return sign;
}

/**
 * Solve linear system Ax = b using Gaussian elimination with partial pivoting,
 * writing the answer into caller-supplied vector x.
 */
bool linear_solve_into(Matrix *A, Vector *b, Vector *x) {
    if (!A || !b || !x || A->rows != A->cols || A->rows != b->size || x->size != A->rows) {
        return false;
    }

    A->pivot = 1;
    if (A->used) {
        Vector *sol = linear_solve_sparse(A, b);
        if (!sol) return false;
        memcpy(x->data, sol->data, 2 * (size_t)A->rows * sizeof(double));
        vector_free(sol);
        return true;
    }

    int n = A->rows;
    int w = n + 1;

    // Small dense systems fit on the stack without hitting the heap every Newton iteration.
    double stack_aug[33 * 33];
    double *aug = (n <= 32) ? stack_aug : malloc((size_t)w * (size_t)w * sizeof(double));
    if (!aug) return false;
    double *peak = aug + (size_t)n * (size_t)w;       /* the largest entry of each column */
    for (int j = 0; j < n; j++) peak[j] = 0;

    /* The rows stay in their own units. Scaling them to the same size moves the pivots, and then the test for
       a cancelled pivot below misses a net that only leakage holds beside a large conductance. */
    const double *ac = A->cell;
    for (int i = 0; i < n; i++) {
        double *arow = aug + (size_t)i * (size_t)w;
        const double *crow = ac + 2 * (size_t)i * (size_t)n;
        for (int j = 0; j < n; j++) {
            double entry = crow[2 * j], size = fabs(entry);
            arow[j] = entry;
            if (size > peak[j]) peak[j] = size;
        }
        arow[n] = b->data[i];
    }

    // Forward elimination with partial pivoting
    for (int col = 0; col < n; col++) {
        double *prow = aug + (size_t)col * (size_t)w;
        // Find pivot
        int max_row = col;
        double max_val = fabs(prow[col]);

        for (int row = col + 1; row < n; row++) {
            double val = fabs(aug[(size_t)row * (size_t)w + col]);
            if (val > max_val) {
                max_val = val;
                max_row = row;
            }
        }

        // Swap rows if needed (columns < col are already eliminated)
        if (max_row != col) {
            double *mrow = aug + (size_t)max_row * (size_t)w;
            for (int j = col; j <= n; j++) {
                double temp = prow[j];
                prow[j] = mrow[j];
                mrow[j] = temp;
            }
        }

        double pivot = prow[col];
        if (fabs(pivot) < PIVOT_CANCELLED * peak[col]) {
            if (aug != stack_aug) free(aug);
            A->extended = true;
            A->pivot = 1;
            if (A->col_pivot) for (int j = 0; j < n; j++) A->col_pivot[j] = 1.0;
            Vector *sol = linear_solve_extended(A, b);
            if (!sol) return false;
            memcpy(x->data, sol->data, 2 * (size_t)n * sizeof(double));
            vector_free(sol);
            return true;
        }
        double cp = (peak[col] > 0) ? fabs(pivot) / peak[col] : 1.0;
        if (A->col_pivot) A->col_pivot[col] = cp;
        if (peak[col] > 0) A->pivot = fmin(A->pivot, cp);

        // Check for singular matrix. What cancelled is dealt with above, so this column never held anything.
        if (fabs(pivot) < NOTHING) {
            /* The column is all zero after pivoting, so this variable is not determined by the
               system. That happens constantly and harmlessly in an editor - a terminal nobody has
               wired yet has an all-zero row - and the answer for it is zero, not b/1e-15.

               Faking the pivot at 1e-15 and dividing by it was the old behaviour, and where the
               right-hand side was also zero it happened to give zero back. Where it was NOT zero
               the equation says 0 = something, which has no solution, and the divide turned that
               into a number around 1e15 that the solver then reported as an answer.

               So: an undetermined variable is set to zero, and an inconsistent row is a failure
               the caller can see. */
            if (!(fabs(prow[n]) <= 1e-9)) {
                A->blocked = col + 1;
                if (aug != stack_aug) free(aug);
                return false;
            }
            prow[col] = 1.0;
            prow[n] = 0.0;
            continue;                       /* the column below is already zero */
        }

        // Eliminate column. Most rows of a circuit have nothing in it.
        for (int row = col + 1; row < n; row++) {
            double *rrow = aug + (size_t)row * (size_t)w;
            double lead = rrow[col];
            if (lead == 0.0) continue;
            double factor = lead / pivot;
            for (int j = col + 1; j <= n; j++) {
                double pv = prow[j];
                if (pv != 0.0) rrow[j] -= factor * pv;
            }
        }
    }

    // Back substitution
    for (int i = n - 1; i >= 0; i--) {
        double *arow = aug + (size_t)i * (size_t)w;
        double sum = arow[n];
        for (int j = i + 1; j < n; j++) {
            double aij = arow[j];
            if (aij != 0.0) sum -= aij * x->data[j];
        }
        double diag = arow[i];
        x->data[i] = (fabs(diag) >= NOTHING) ? sum / diag : 0.0;
        x->low[i] = 0.0;
    }

    if (aug != stack_aug) free(aug);
    return true;
}

bool linear_solve_cached(Matrix *A, Vector *b, Vector *x, DenseLU *lu) {
    if (!lu || !A || !b || !x || A->used || A->rows != A->cols ||
        A->rows != b->size || x->size != A->rows || A->rows <= 0 || A->rows > 32) {
        return linear_solve_into(A, b, x);
    }

    int n = A->rows;
    int nn = n * n;
    const double *ac = A->cell;

    /* Cache hit: exact bit-for-bit match of all n*n matrix entries -> O(n^2) solve */
    if (lu->valid && lu->n == n) {
        bool same = true;
        const double *orig = lu->a_orig;
        if (A->filled && lu->filled && (A->filled == lu->filled || A->follows == lu->filled)) {
            for (int i = 0; same && A->filled != lu->filled && i < A->num_changed; i++)
                same = ac[2 * A->changed[i]] == orig[A->changed[i]];
        } else for (int k = 0; k < nn; k++) {
            if (ac[2 * k] != orig[k]) { same = false; break; }
        }
        if (same) {
            lu->filled = A->filled;
            A->pivot = lu->pivot_ratio;
            if (A->col_pivot) memcpy(A->col_pivot, lu->col_pivot, (size_t)n * sizeof(double));
            A->extended = false;
            A->blocked = 0;
            double rhs[32];
            for (int i = 0; i < n; i++) rhs[i] = b->data[i];
            /* Apply the full row permutation P*b first, matching the swapped L multipliers. */
            for (int col = 0; col < n; col++) {
                int mr = lu->piv[col];
                if (mr != col) {
                    double t = rhs[col];
                    rhs[col] = rhs[mr];
                    rhs[mr] = t;
                }
            }
            for (int col = 0; col < n; col++) {
                double rc = rhs[col];
                if (rc != 0.0) {
                    for (int row = col + 1; row < n; row++) {
                        double f = lu->lu[row * n + col];
                        if (f != 0.0) rhs[row] -= f * rc;
                    }
                }
            }
            for (int i = n - 1; i >= 0; i--) {
                const double *urow = lu->lu + i * n;
                double sum = rhs[i];
                for (int j = i + 1; j < n; j++) {
                    double aij = urow[j];
                    if (aij != 0.0) sum -= aij * x->data[j];
                }
                double diag = urow[i];
                x->data[i] = (diag != 0.0) ? sum / diag : 0.0;
                x->low[i] = 0.0;
            }
            return true;
        }
    }

    /* Factor A with the exact same partial pivoting and operation order as linear_solve_into.
       Fall back cleanly on cancelled pivots (extended precision) or singular rows. */
    lu->valid = false;
    A->pivot = 1;
    double peak[32];
    double rhs[32];
    for (int j = 0; j < n; j++) peak[j] = 0;
    for (int i = 0; i < n; i++) {
        double *lrow = lu->lu + i * n;
        double *orow = lu->a_orig + i * n;
        const double *crow = ac + 2 * i * n;
        for (int j = 0; j < n; j++) {
            double entry = crow[2 * j], size = fabs(entry);
            orow[j] = lrow[j] = entry;
            if (size > peak[j]) peak[j] = size;
        }
        rhs[i] = b->data[i];
    }

    for (int col = 0; col < n; col++) {
        double *prow = lu->lu + col * n;
        int max_row = col;
        double max_val = fabs(prow[col]);
        for (int row = col + 1; row < n; row++) {
            double val = fabs(lu->lu[row * n + col]);
            if (val > max_val) {
                max_val = val;
                max_row = row;
            }
        }
        lu->piv[col] = max_row;
        if (max_row != col) {
            double *mrow = lu->lu + max_row * n;
            /* Swap entire row so previously stored L multipliers stay aligned with row permutations. */
            for (int j = 0; j < n; j++) {
                double t = prow[j];
                prow[j] = mrow[j];
                mrow[j] = t;
            }
            double tr = rhs[col];
            rhs[col] = rhs[max_row];
            rhs[max_row] = tr;
        }
        double pivot = prow[col];
        if (fabs(pivot) < PIVOT_CANCELLED * peak[col] || fabs(pivot) < NOTHING) {
            return linear_solve_into(A, b, x);
        }
        double cp = (peak[col] > 0) ? fabs(pivot) / peak[col] : 1.0;
        lu->col_pivot[col] = cp;
        if (A->col_pivot) A->col_pivot[col] = cp;
        if (peak[col] > 0) A->pivot = fmin(A->pivot, cp);

        double rc = rhs[col];
        for (int row = col + 1; row < n; row++) {
            double *rrow = lu->lu + row * n;
            double lead = rrow[col];
            if (lead == 0.0) continue;
            double factor = lead / pivot;
            rrow[col] = factor;
            for (int j = col + 1; j < n; j++) {
                double pv = prow[j];
                if (pv != 0.0) rrow[j] -= factor * pv;
            }
            if (rc != 0.0) rhs[row] -= factor * rc;
        }
    }

    for (int i = n - 1; i >= 0; i--) {
        const double *urow = lu->lu + i * n;
        double sum = rhs[i];
        for (int j = i + 1; j < n; j++) {
            double aij = urow[j];
            if (aij != 0.0) sum -= aij * x->data[j];
        }
        double diag = urow[i];
        x->data[i] = (diag != 0.0) ? sum / diag : 0.0;
        x->low[i] = 0.0;
    }

    lu->n = n;
    lu->pivot_ratio = A->pivot;
    lu->filled = A->filled;
    lu->valid = true;
    return true;
}

Vector *linear_solve(Matrix *A, Vector *b) {
    if (!A || !b || A->rows != A->cols || A->rows != b->size) {
        return NULL;
    }
    if (A->used) {
        A->pivot = 1;
        return linear_solve_sparse(A, b);
    }
    Vector *x = vector_create(A->rows);
    if (!x) return NULL;
    if (!linear_solve_into(A, b, x)) {
        vector_free(x);
        return NULL;
    }
    return x;
}
