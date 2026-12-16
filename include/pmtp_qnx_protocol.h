#ifndef PMTP_QNX_PROTOCOL_H
#define PMTP_QNX_PROTOCOL_H

#ifndef _QNX_SOURCE
#define _QNX_SOURCE
#endif

#include <stdint.h>
#include <stddef.h>

#ifdef __QNX__
#include <devctl.h>
#include <sys/mman.h>
#endif

/*
 * POLYDIM-QNX 8.0 Real-Time Manifold Suite
 * Unified protocol for:
 *   1) QNX 8.0 Resource Manager (/dev/pmtp) — Zero-Copy SHM + MsgSend/devctl + SCHED_FIFO
 *   2) Mathesis Real-Time Zero-Malloc C11 VM (mth_rt) — Bounded WCET Stiefel control
 *   3) Target Jitter & Invariance Profiler Agent (pmtp_profiler_agent)
 */

#define PMTP_DEV_PATH         "/dev/pmtp"
#define PMTP_MAX_SLABS        16
#define PMTP_MAX_D            256
#define PMTP_MAX_K            16
#define PMTP_SHM_NAME_LEN     64
#define PMTP_STIEFEL_TARGET   1e-15
#define PMTP_STIEFEL_TOL      1e-12

/* Status codes */
#define PMTP_OK                0
#define PMTP_ERR_INVALID      -1
#define PMTP_ERR_NONFINITE    -2
#define PMTP_ERR_BOUNDS       -3
#define PMTP_ERR_FULL         -4
#define PMTP_ERR_NOT_FOUND    -5
#define PMTP_ERR_SYSCALL      -6
#define PMTP_ERR_PERM         -7
#define PMTP_ERR_CONVERGE     -8

/* Slab metadata header placed at the start of every QNX zero-copy SHM region */
typedef struct {
    uint32_t magic;            /* 0x504D5450 ('PMTP') */
    uint32_t version;          /* 1 */
    uint32_t slab_id;
    uint32_t rows_d;           /* D: ambient dimension */
    uint32_t cols_k;           /* k: frame dimension (k <= D) */
    uint32_t flags;            /* bit 0 = retracted on St(k, D) */
    uint64_t seq_no;           /* seqlock counter: odd = write in progress, even = stable */
    double   stiefel_defect;   /* ||X^T X - I_k||_F computed with Neumaier */
    uint64_t last_cycles;      /* QNX ClockCycles() duration of last retraction */
    double   last_us;          /* microseconds of last retraction */
} pmtp_slab_header_t;

#define PMTP_SLAB_MAGIC 0x504D5450U

/* Request/Reply structs for QNX devctl() over /dev/pmtp */
typedef struct {
    uint32_t rows_d;
    uint32_t cols_k;
    uint32_t slab_id;                 /* OUT: allocated slab ID */
    uint32_t shm_bytes;               /* OUT: total SHM bytes */
#ifdef __QNX__
    shm_handle_t shm_handle;          /* OUT: QNX 8.0 capability-based shm_create_handle */
#else
    uint64_t shm_handle;
#endif
    char     shm_name[PMTP_SHM_NAME_LEN]; /* OUT: fallback POSIX shm name */
    int32_t  status;                  /* OUT: PMTP_OK or error */
} pmtp_alloc_req_t;

typedef struct {
    uint32_t slab_id;                 /* IN */
    uint32_t max_iters;               /* IN: order-4 Newton-Schulz iterations (default 12) */
    double   defect_before;           /* OUT: ||X^T X - I_k||_F before retraction */
    double   defect_after;            /* OUT: ||X^T X - I_k||_F after retraction */
    uint32_t iters_used;              /* OUT */
    uint64_t elapsed_cycles;          /* OUT: ClockCycles() */
    double   elapsed_us;              /* OUT: microseconds */
    int32_t  status;                  /* OUT */
} pmtp_retract_req_t;

typedef struct {
    uint32_t active_slabs;
    uint64_t total_retractions;
    uint64_t total_ipc_msgs;
    double   max_stiefel_defect;
    double   min_retract_us;
    double   max_retract_us;
    double   avg_retract_us;
    uint64_t cycles_per_sec;
    int32_t  sched_policy;
    int32_t  sched_priority;
} pmtp_stats_t;

/* QNX devctl command codes */
#ifdef __QNX__
#define _DCMD_PMTP   _DCMD_MISC
#define DCMD_PMTP_ALLOC_SLAB    __DIOTF(_DCMD_PMTP, 1, pmtp_alloc_req_t)
#define DCMD_PMTP_RETRACT_SLAB  __DIOTF(_DCMD_PMTP, 2, pmtp_retract_req_t)
#define DCMD_PMTP_GET_STATS     __DIOF(_DCMD_PMTP,  3, pmtp_stats_t)
#define DCMD_PMTP_FREE_SLAB     __DIOT(_DCMD_PMTP,  4, uint32_t)
#endif

/* Shared Stiefel / Neumaier C11 math API (zero-malloc, deterministic WCET) */
double pmtp_neumaier_dot(const double *a, const double *b, size_t n);
double pmtp_stiefel_defect(const double *X, uint32_t D, uint32_t k);
int    pmtp_validate_finite(const double *X, size_t n);
int    pmtp_polar_retract_order4(double *X, uint32_t D, uint32_t k,
                                 uint32_t max_iters,
                                 double *out_defect_before,
                                 double *out_defect_after,
                                 uint32_t *out_iters);

#endif /* PMTP_QNX_PROTOCOL_H */
