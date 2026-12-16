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
    size_t total = (size_t)D * (size_t)k;
    if (pmtp_validate_finite(X, total) != PMTP_OK) {
        return NAN;
    }

    /* Scale-safe Gram check to avoid intermediate Inf - Inf in Neumaier for large entries */
    double max_abs = 0.0;
    for (size_t i = 0; i < total; ++i) {
        double a = fabs(X[i]);
        if (a > max_abs) max_abs = a;
    }
    if (max_abs > 1e140) {
        return INFINITY;
    }

    double G[PMTP_MAX_K][PMTP_MAX_K];
    compute_gram(X, D, k, G);

    double max_diff = 0.0;
    for (uint32_t i = 0; i < k; ++i) {
        for (uint32_t j = 0; j < k; ++j) {
            double diff = fabs(G[i][j] - ((i == j) ? 1.0 : 0.0));
            if (!isfinite(diff)) return INFINITY;
            if (diff > max_diff) max_diff = diff;
        }
    }
    if (max_diff == 0.0) {
        return 0.0;
    }

    double inv_scale = 1.0 / max_diff;
    double sum = 0.0;
    double comp = 0.0;
    for (uint32_t i = 0; i < k; ++i) {
        for (uint32_t j = 0; j < k; ++j) {
            double diff = (G[i][j] - ((i == j) ? 1.0 : 0.0)) * inv_scale;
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
    return max_diff * sqrt(sum + comp);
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
        max_iters = 24;
    }

    double max_abs = 0.0;
    for (size_t i = 0; i < total; ++i) {
        double a = fabs(X[i]);
        if (a > max_abs) max_abs = a;
    }
    if (max_abs == 0.0 || !isfinite(max_abs)) {
        return PMTP_ERR_INVALID;
    }

    double defect0 = pmtp_stiefel_defect(X, D, k);
    if (out_defect_before) {
        *out_defect_before = defect0;
    }

    /* Operate on stack buffer so failed/non-convergent retractions never corrupt X */
    double X_work[PMTP_MAX_D * PMTP_MAX_K];
    double X_next[PMTP_MAX_D * PMTP_MAX_K];
    memcpy(X_work, X, total * sizeof(double));

    /*
     * Spectral safety bound:
     * If ||X^T X - I||_F <= 0.25, every singular value lies in [0.866, 1.118],
     * strictly inside the positive Order-4 Newton-Schulz basin.
     * Otherwise normalize via max_abs -> Frobenius unit norm (||X_work||_F = 1),
     * guaranteeing sigma_max(X_work) <= 1.0 < 1.55 without overflow/underflow.
     */
    if (!isfinite(defect0) || defect0 > 0.25) {
        double inv_max = 1.0 / max_abs;
        for (size_t i = 0; i < total; ++i) {
            X_work[i] *= inv_max;
        }
        double frob2 = pmtp_neumaier_dot(X_work, X_work, total);
        if (frob2 <= 0.0 || !isfinite(frob2)) {
            return PMTP_ERR_INVALID;
        }
        double inv_frob = 1.0 / sqrt(frob2);
        for (size_t i = 0; i < total; ++i) {
            X_work[i] *= inv_frob;
        }
    }

    double G[PMTP_MAX_K][PMTP_MAX_K];
    double E[PMTP_MAX_K][PMTP_MAX_K];
    double E2[PMTP_MAX_K][PMTP_MAX_K];
    double E3[PMTP_MAX_K][PMTP_MAX_K];
    double P[PMTP_MAX_K][PMTP_MAX_K];

    uint32_t iter = 0;
    double defect = pmtp_stiefel_defect(X_work, D, k);
    if (!isfinite(defect)) {
        return PMTP_ERR_NONFINITE;
    }

    for (iter = 0; iter < max_iters; ++iter) {
        if (defect <= PMTP_STIEFEL_TARGET) {
            break;
        }
        compute_gram(X_work, D, k, G);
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

        /* X_next = X_work * P */
        for (uint32_t i = 0; i < D; ++i) {
            for (uint32_t j = 0; j < k; ++j) {
                double sum = 0.0;
                double comp = 0.0;
                for (uint32_t r = 0; r < k; ++r) {
                    double term = X_work[(size_t)i * k + r] * P[r][j];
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

        memcpy(X_work, X_next, total * sizeof(double));
        defect = pmtp_stiefel_defect(X_work, D, k);
        if (!isfinite(defect)) {
            if (out_defect_after) *out_defect_after = defect;
            if (out_iters) *out_iters = iter + 1;
            return PMTP_ERR_NONFINITE;
        }
    }

    if (out_defect_after) {
        *out_defect_after = defect;
    }
    if (out_iters) {
        *out_iters = iter;
    }
    if (defect > PMTP_STIEFEL_TOL) {
        return PMTP_ERR_CONVERGE;
    }

    memcpy(X, X_work, total * sizeof(double));
    return PMTP_OK;
}
