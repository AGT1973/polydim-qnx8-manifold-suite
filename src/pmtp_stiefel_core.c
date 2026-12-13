#include "pmtp_qnx_protocol.h"
#include <math.h>
#include <string.h>

/*
 * Zero-malloc, deterministic-WCET Stiefel manifold St(k, D) math kernel.
 * Layout: X is column-major or row-major? We use row-major D x k:
 *   X[i * k + j]  for row i in [0, D), col j in [0, k).
 *
 * Uses Neumaier compensated summation for inner products and Frobenius norm,
 * and Order-4 Polar Retraction (Newton-Schulz / Pade-4):
 *   G = X^T X  (k x k symmetric)
 *   E = I_k - G
 *   X_{n+1} = X_n * (I_k + 1/2 E + 3/8 E^2 + 5/16 E^3)
 * with initial spectral norm scaling (Frobenius upper bound) to guarantee
 * convergence for arbitrary well-conditioned input frames without malloc.
 */

double pmtp_neumaier_dot(const double *a, const double *b, size_t n) {
    double sum = 0.0;
    double comp = 0.0;
    for (size_t i = 0; i < n; ++i) {
        double term = a[i] * b[i];
        double t = sum + term;
        if (fabs(sum) >= fabs(term)) {
            comp += (sum - t) + term;
        } else {
            comp += (term - t) + sum;
        }
        sum = t;
    }
    return sum + comp;
}

int pmtp_validate_finite(const double *X, size_t n) {
    if (!X || n == 0) {
        return PMTP_ERR_INVALID;
    }
    for (size_t i = 0; i < n; ++i) {
        if (!isfinite(X[i])) {
            return PMTP_ERR_NONFINITE;
        }
    }
    return PMTP_OK;
}

static void compute_gram(const double *X, uint32_t D, uint32_t k, double G[PMTP_MAX_K][PMTP_MAX_K]) {
    for (uint32_t j1 = 0; j1 < k; ++j1) {
        for (uint32_t j2 = j1; j2 < k; ++j2) {
            double sum = 0.0;
            double comp = 0.0;
            for (uint32_t i = 0; i < D; ++i) {
                double term = X[(size_t)i * k + j1] * X[(size_t)i * k + j2];
                double t = sum + term;
                if (fabs(sum) >= fabs(term)) {
                    comp += (sum - t) + term;
                } else {
                    comp += (term - t) + sum;
                }
                sum = t;
            }
            double val = sum + comp;
            G[j1][j2] = val;
            G[j2][j1] = val;
        }
    }
}

double pmtp_stiefel_defect(const double *X, uint32_t D, uint32_t k) {
    if (!X || D == 0 || k == 0 || D > PMTP_MAX_D || k > PMTP_MAX_K || k > D) {
        return NAN;
    }
    double G[PMTP_MAX_K][PMTP_MAX_K];
    compute_gram(X, D, k, G);
    double sum = 0.0;
    double comp = 0.0;
    for (uint32_t i = 0; i < k; ++i) {
        for (uint32_t j = 0; j < k; ++j) {
            double diff = G[i][j] - ((i == j) ? 1.0 : 0.0);
            double term = diff * diff;
            double t = sum + term;
            if (fabs(sum) >= fabs(term)) {
                comp += (sum - t) + term;
            } else {
                comp += (term - t) + sum;
            }
            sum = t;
        }
    }
    return sqrt(sum + comp);
}

static void matmul_kk(const double A[PMTP_MAX_K][PMTP_MAX_K],
                      const double B[PMTP_MAX_K][PMTP_MAX_K],
                      double C[PMTP_MAX_K][PMTP_MAX_K],
                      uint32_t k) {
    for (uint32_t i = 0; i < k; ++i) {
        for (uint32_t j = 0; j < k; ++j) {
            double sum = 0.0;
            double comp = 0.0;
            for (uint32_t r = 0; r < k; ++r) {
                double term = A[i][r] * B[r][j];
                double t = sum + term;
                if (fabs(sum) >= fabs(term)) {
                    comp += (sum - t) + term;
                } else {
                    comp += (term - t) + sum;
                }
                sum = t;
            }
            C[i][j] = sum + comp;
        }
    }
}

int pmtp_polar_retract_order4(double *X, uint32_t D, uint32_t k,
                              uint32_t max_iters,
                              double *out_defect_before,
                              double *out_defect_after,
                              uint32_t *out_iters) {
    if (!X || D == 0 || k == 0 || D > PMTP_MAX_D || k > PMTP_MAX_K || k > D) {
        return PMTP_ERR_BOUNDS;
    }
    size_t total = (size_t)D * (size_t)k;
    int rc = pmtp_validate_finite(X, total);
    if (rc != PMTP_OK) {
        return rc;
    }
    if (max_iters == 0) {
        max_iters = 16;
    }

    double defect0 = pmtp_stiefel_defect(X, D, k);
    if (out_defect_before) {
        *out_defect_before = defect0;
    }

    /* Pre-scale X by ||X||_F if spectral bound > 1.2 so Newton-Schulz is globally convergent */
    double frob2 = pmtp_neumaier_dot(X, X, total);
    if (frob2 <= 1e-300) {
        return PMTP_ERR_INVALID;
    }
    double frob = sqrt(frob2);
    if (frob > 1.2 * sqrt((double)k) || frob < 0.5) {
        double inv = 1.0 / frob;
        for (size_t i = 0; i < total; ++i) {
            X[i] *= inv;
        }
    }

    double G[PMTP_MAX_K][PMTP_MAX_K];
    double E[PMTP_MAX_K][PMTP_MAX_K];
    double E2[PMTP_MAX_K][PMTP_MAX_K];
    double E3[PMTP_MAX_K][PMTP_MAX_K];
    double P[PMTP_MAX_K][PMTP_MAX_K];
    double X_next[PMTP_MAX_D * PMTP_MAX_K];

    uint32_t iter = 0;
    double defect = pmtp_stiefel_defect(X, D, k);

    for (iter = 0; iter < max_iters; ++iter) {
        if (defect <= 1e-15) {
            break;
        }
        compute_gram(X, D, k, G);
        for (uint32_t i = 0; i < k; ++i) {
            for (uint32_t j = 0; j < k; ++j) {
                E[i][j] = ((i == j) ? 1.0 : 0.0) - G[i][j];
            }
        }
        matmul_kk(E, E, E2, k);
        matmul_kk(E2, E, E3, k);

        /* P = I + 0.5*E + 0.375*E^2 + 0.3125*E^3 (Order-4 Polar Retraction) */
        for (uint32_t i = 0; i < k; ++i) {
            for (uint32_t j = 0; j < k; ++j) {
                P[i][j] = ((i == j) ? 1.0 : 0.0)
                        + 0.5    * E[i][j]
                        + 0.375  * E2[i][j]
                        + 0.3125 * E3[i][j];
            }
        }

        /* X_next = X * P */
        for (uint32_t i = 0; i < D; ++i) {
            for (uint32_t j = 0; j < k; ++j) {
                double sum = 0.0;
                double comp = 0.0;
                for (uint32_t r = 0; r < k; ++r) {
                    double term = X[(size_t)i * k + r] * P[r][j];
                    double t = sum + term;
                    if (fabs(sum) >= fabs(term)) {
                        comp += (sum - t) + term;
                    } else {
                        comp += (term - t) + sum;
                    }
                    sum = t;
                }
                X_next[(size_t)i * k + j] = sum + comp;
            }
        }

        memcpy(X, X_next, total * sizeof(double));
        defect = pmtp_stiefel_defect(X, D, k);
        if (!isfinite(defect)) {
            return PMTP_ERR_NONFINITE;
        }
    }

    if (out_defect_after) {
        *out_defect_after = defect;
    }
    if (out_iters) {
        *out_iters = iter;
    }
    return PMTP_OK;
}
