/*
 * Mathesis Real-Time C11 VM (mth_rt) for QNX 8.0
 *
 * Zero-malloc, bounded-WCET geometric control VM executing on St(k, D):
 *   - Connects to QNX 8.0 /dev/pmtp Resource Manager
 *   - Maps capability-protected zero-copy SHM slab via shm_open_handle()
 *   - Runs deterministic Mathesis instruction program under SCHED_FIFO
 *   - Fail-closed checks: NaN/Inf rejection, max_steps cap, Stiefel defect gate
 *   - Emits machine-readable JSON telemetry for the Host Profiler
 */

#include "pmtp_qnx_protocol.h"

#include <devctl.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/syspage.h>
#include <unistd.h>

typedef enum {
    MTH_OP_INIT_FRAME = 1,
    MTH_OP_PERTURB_DRIFT = 2,
    MTH_OP_REMOTE_RETRACT = 3,
    MTH_OP_ASSERT_MANIFOLD = 4,
    MTH_OP_HALT_EQUILIBRIUM = 5
} mth_opcode_t;

typedef struct {
    mth_opcode_t op;
    double       arg0;
    uint32_t     arg1;
} mth_instr_t;

/* Deterministic xorshift64* PRNG (zero syscalls, zero heap) */
static uint64_t g_rng = 0x9E3779B97F4A7C15ULL;
static double next_uniform(void) {
    uint64_t x = g_rng;
    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    g_rng = x;
    uint64_t r = x * 2685821657736338717ULL;
    return ((double)(r >> 11) * (1.0 / 9007199254740992.0)) * 2.0 - 1.0;
}

int main(int argc, char **argv) {
    uint32_t D = 64;
    uint32_t k = 8;
    uint32_t cycles = 50;
    if (argc > 1) D = (uint32_t)atoi(argv[1]);
    if (argc > 2) k = (uint32_t)atoi(argv[2]);
    if (argc > 3) cycles = (uint32_t)atoi(argv[3]);

    if (D == 0 || k == 0 || D > PMTP_MAX_D || k > PMTP_MAX_K || k > D) {
        fprintf(stderr, "Invalid dimensions D=%u k=%u (max D=%u k=%u)\n",
                D, k, PMTP_MAX_D, PMTP_MAX_K);
        return EXIT_FAILURE;
    }

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 18;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    if (cps == 0) cps = 1000000000ULL;

    int fd = open(PMTP_DEV_PATH, O_RDWR);
    if (fd < 0) {
        perror("open(/dev/pmtp) — start pmtp_resmgr first");
        return EXIT_FAILURE;
    }

    pmtp_alloc_req_t alloc_req;
    memset(&alloc_req, 0, sizeof(alloc_req));
    alloc_req.rows_d = D;
    alloc_req.cols_k = k;

    if (devctl(fd, DCMD_PMTP_ALLOC_SLAB, &alloc_req, sizeof(alloc_req), NULL) != EOK ||
        alloc_req.status != PMTP_OK) {
        fprintf(stderr, "DCMD_PMTP_ALLOC_SLAB failed (status=%d)\n", alloc_req.status);
        close(fd);
        return EXIT_FAILURE;
    }

    int shm_fd = shm_open_handle(alloc_req.shm_handle, O_RDWR);
    if (shm_fd < 0) {
        perror("shm_open_handle");
        close(fd);
        return EXIT_FAILURE;
    }

    void *map = mmap(NULL, alloc_req.shm_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    if (map == MAP_FAILED) {
        perror("mmap");
        close(shm_fd);
        close(fd);
        return EXIT_FAILURE;
    }

    pmtp_slab_header_t *hdr = (pmtp_slab_header_t *)map;
    double *X = (double *)((uint8_t *)map + sizeof(pmtp_slab_header_t));
    size_t total = (size_t)D * (size_t)k;

    /* Static Mathesis bytecode program (zero heap) */
    const mth_instr_t prog[] = {
        { MTH_OP_INIT_FRAME,       0.0,   0  },
        { MTH_OP_PERTURB_DRIFT,    0.05,  0  },
        { MTH_OP_REMOTE_RETRACT,   0.0,   16 },
        { MTH_OP_ASSERT_MANIFOLD,  1e-12, 0  },
        { MTH_OP_HALT_EQUILIBRIUM, 0.0,   0  }
    };
    const size_t prog_len = sizeof(prog) / sizeof(prog[0]);

    double worst_defect = 0.0;
    double sum_ipc_us = 0.0;
    double max_ipc_us = 0.0;
    double min_ipc_us = 1e18;
    uint32_t passed = 0;

    for (uint32_t c = 0; c < cycles; ++c) {
        int halted = 0;
        for (size_t pc = 0; pc < prog_len && !halted; ++pc) {
            const mth_instr_t *ins = &prog[pc];
            switch (ins->op) {
            case MTH_OP_INIT_FRAME:
                if (c == 0) {
                    for (uint32_t i = 0; i < D; ++i) {
                        for (uint32_t j = 0; j < k; ++j) {
                            X[(size_t)i * k + j] = (i == j) ? 1.0 : 0.02 * next_uniform();
                        }
                    }
                }
                break;

            case MTH_OP_PERTURB_DRIFT:
                for (size_t idx = 0; idx < total; ++idx) {
                    X[idx] += ins->arg0 * next_uniform();
                }
                break;

            case MTH_OP_REMOTE_RETRACT: {
                pmtp_retract_req_t rreq;
                memset(&rreq, 0, sizeof(rreq));
                rreq.slab_id   = alloc_req.slab_id;
                rreq.max_iters = ins->arg1;

                uint64_t t0 = ClockCycles();
                int drc = devctl(fd, DCMD_PMTP_RETRACT_SLAB, &rreq, sizeof(rreq), NULL);
                uint64_t t1 = ClockCycles();

                if (drc != EOK || rreq.status != PMTP_OK) {
                    fprintf(stderr, "Cycle %u: retract failed (drc=%d, status=%d)\n",
                            c, drc, rreq.status);
                    goto cleanup;
                }
                double ipc_us = ((double)(t1 - t0) * 1e6) / (double)cps;
                if (ipc_us < min_ipc_us) min_ipc_us = ipc_us;
                if (ipc_us > max_ipc_us) max_ipc_us = ipc_us;
                sum_ipc_us += ipc_us;
                if (rreq.defect_after > worst_defect) worst_defect = rreq.defect_after;
                break;
            }

            case MTH_OP_ASSERT_MANIFOLD: {
                double def = pmtp_stiefel_defect(X, D, k);
                if (!isfinite(def) || def > ins->arg0) {
                    fprintf(stderr, "FAIL-CLOSED: cycle %u defect=%.3e > gate=%.3e\n",
                            c, def, ins->arg0);
                    goto cleanup;
                }
                break;
            }

            case MTH_OP_HALT_EQUILIBRIUM:
                halted = 1;
                passed++;
                break;
            }
        }
    }

    printf("{\"component\":\"mth_rt_vm\",\"slab_id\":%u,\"D\":%u,\"k\":%u,\"cycles\":%u,"
           "\"passed\":%u,\"shm_bytes\":%u,\"seq_no\":%llu,"
           "\"worst_stiefel_defect\":%.6e,\"min_ipc_us\":%.3f,\"avg_ipc_us\":%.3f,\"max_ipc_us\":%.3f,"
           "\"zero_malloc\":true,\"status\":\"HALT_EQUILIBRIUM_OK\"}\n",
           alloc_req.slab_id, D, k, cycles, passed, alloc_req.shm_bytes,
           (unsigned long long)hdr->seq_no,
           worst_defect,
           passed ? min_ipc_us : 0.0,
           passed ? (sum_ipc_us / (double)passed) : 0.0,
           max_ipc_us);

cleanup:
    {
        uint32_t sid = alloc_req.slab_id;
        devctl(fd, DCMD_PMTP_FREE_SLAB, &sid, sizeof(sid), NULL);
    }
    munmap(map, alloc_req.shm_bytes);
    close(shm_fd);
    close(fd);
    return (passed == cycles) ? EXIT_SUCCESS : EXIT_FAILURE;
}
