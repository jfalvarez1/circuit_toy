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

// Matrix functions
Matrix *matrix_create(int rows, int cols);
void matrix_free(Matrix *m);
void matrix_zero(Matrix *m);
double matrix_get(Matrix *m, int row, int col);
void matrix_set(Matrix *m, int row, int col, double val);
void matrix_add(Matrix *m, int row, int col, double val);
Matrix *matrix_clone(Matrix *m);

// Vector functions
Vector *vector_create(int size);
void vector_free(Vector *v);
void vector_zero(Vector *v);
double vector_get(Vector *v, int idx);
void vector_set(Vector *v, int idx, double val);
void vector_add(Vector *v, int idx, double val);
Vector *vector_clone(Vector *v);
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
