/*
 * QNX 8.0 Real-Time Jitter & Stiefel Invariance Profiler Agent (pmtp_profiler_agent)
 *
 * Runs a periodic SCHED_FIFO loop (default 1000 us / 1 kHz) using clock_nanosleep
 * with TIMER_ABSTIME, measures wake-up jitter via ClockCycles(), executes a zero-copy
 * /dev/pmtp Stiefel retraction each tick, and emits JSONL samples for the Host Tool.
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
#include <time.h>
#include <unistd.h>

static void add_ns(struct timespec *ts, long long ns) {
    long long total_ns = (long long)ts->tv_nsec + ns;
    ts->tv_sec += (time_t)(total_ns / 1000000000LL);
    long long rem = total_ns % 1000000000LL;
    if (rem < 0) {
        rem += 1000000000LL;
        ts->tv_sec -= 1;
    }
    ts->tv_nsec = (long)rem;
}

static int parse_u32(const char *s, uint32_t *out) {
    if (!s || *s == '\0' || *s == '-') return -1;
    errno = 0;
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0' || v > UINT32_MAX) return -1;
    *out = (uint32_t)v;
    return 0;
}

static int parse_long(const char *s, long *out) {
    if (!s || *s == '\0') return -1;
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno != 0 || end == s || *end != '\0') return -1;
    *out = v;
    return 0;
}

static double diff_us(const struct timespec *a, const struct timespec *b) {
    double ds = (double)(a->tv_sec - b->tv_sec);
    double dns = (double)(a->tv_nsec - b->tv_nsec);
    return ds * 1e6 + dns * 1e-3;
}

int main(int argc, char **argv) {
    uint32_t samples   = 100;
    long     period_us = 2000; /* 2 ms (500 Hz) safe even inside non-KVM QEMU */
    uint32_t D = 64;
    uint32_t k = 8;

    if ((argc > 1 && parse_u32(argv[1], &samples) != 0) ||
        (argc > 2 && parse_long(argv[2], &period_us) != 0) ||
        (argc > 3 && parse_u32(argv[3], &D) != 0) ||
        (argc > 4 && parse_u32(argv[4], &k) != 0)) {
        fprintf(stderr, "Invalid CLI arguments (expected: samples period_us D k)\n");
        return EXIT_FAILURE;
    }
    if (samples == 0 || period_us <= 0 || period_us > 10000000L ||
        D == 0 || k == 0 || D > PMTP_MAX_D || k > PMTP_MAX_K || k > D) {
        fprintf(stderr, "Out-of-bounds CLI params: samples=%u period_us=%ld D=%u k=%u\n",
                samples, period_us, D, k);
        return EXIT_FAILURE;
    }

    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = 22;
    pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp);

    uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    if (cps == 0) cps = 1000000000ULL;

    int fd = open(PMTP_DEV_PATH, O_RDWR);
    if (fd < 0) {
        perror("open(/dev/pmtp)");
        return EXIT_FAILURE;
    }

    pmtp_alloc_req_t areq;
    memset(&areq, 0, sizeof(areq));
    areq.rows_d = D;
    areq.cols_k = k;

    if (devctl(fd, DCMD_PMTP_ALLOC_SLAB, &areq, sizeof(areq), NULL) != EOK ||
        areq.status != PMTP_OK) {
        fprintf(stderr, "Alloc slab failed (%d)\n", areq.status);
        close(fd);
        return EXIT_FAILURE;
    }

    int shm_fd = shm_open_handle(areq.shm_handle, O_RDWR);
    if (shm_fd < 0) {
        perror("shm_open_handle");
        close(fd);
        return EXIT_FAILURE;
    }

    void *map = mmap(NULL, areq.shm_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
    if (map == MAP_FAILED) {
        perror("mmap");
        close(shm_fd);
        close(fd);
        return EXIT_FAILURE;
    }

    double *X = (double *)((uint8_t *)map + sizeof(pmtp_slab_header_t));
    size_t total = (size_t)D * (size_t)k;
    for (uint32_t i = 0; i < D; ++i) {
        for (uint32_t j = 0; j < k; ++j) {
            X[(size_t)i * k + j] = (i == j) ? 1.0 : 0.0;
        }
    }

    struct timespec next_t, now_t;
    clock_gettime(CLOCK_MONOTONIC, &next_t);
    uint32_t overruns = 0;

    for (uint32_t s = 0; s < samples; ++s) {
        add_ns(&next_t, (long long)period_us * 1000LL);
        clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next_t, NULL);
        clock_gettime(CLOCK_MONOTONIC, &now_t);
        double jitter_us = diff_us(&now_t, &next_t);
        int overrun = (jitter_us > (double)period_us) ? 1 : 0;
        if (overrun) {
            overruns++;
            /* Re-anchor schedule after overrun to prevent unbounded drift accumulation */
            next_t = now_t;
        }

        /* Inject deterministic perturbation */
        for (size_t idx = 0; idx < total; ++idx) {
            X[idx] += 1e-3 * sin((double)(s + idx));
        }

        pmtp_retract_req_t rreq;
        memset(&rreq, 0, sizeof(rreq));
        rreq.slab_id   = areq.slab_id;
        rreq.max_iters = 24;

        uint64_t t0 = ClockCycles();
        int rc = devctl(fd, DCMD_PMTP_RETRACT_SLAB, &rreq, sizeof(rreq), NULL);
        uint64_t t1 = ClockCycles();
        double ipc_us = ((double)(t1 - t0) * 1e6) / (double)cps;

        printf("{\"type\":\"sample\",\"tick\":%u,\"period_us\":%ld,\"jitter_us\":%.3f,"
               "\"overrun\":%d,\"ipc_us\":%.3f,\"retract_us\":%.3f,\"iters\":%u,"
               "\"defect_before\":%.3e,\"defect_after\":%.3e,\"rc\":%d}\n",
               s, period_us, jitter_us, overrun, ipc_us, rreq.elapsed_us,
               rreq.iters_used, rreq.defect_before, rreq.defect_after,
               (rc == EOK && rreq.status == PMTP_OK) ? 0 : -1);
    }

    pmtp_stats_t stats;
    memset(&stats, 0, sizeof(stats));
    if (devctl(fd, DCMD_PMTP_GET_STATS, &stats, sizeof(stats), NULL) == EOK) {
        printf("{\"type\":\"summary\",\"active_slabs\":%u,\"total_retractions\":%llu,"
               "\"total_ipc_msgs\":%llu,\"overruns\":%u,\"max_stiefel_defect\":%.6e,"
               "\"min_retract_us\":%.3f,\"avg_retract_us\":%.3f,\"max_retract_us\":%.3f,"
               "\"sched_policy\":%d,\"sched_priority\":%d,\"cycles_per_sec\":%llu}\n",
               stats.active_slabs,
               (unsigned long long)stats.total_retractions,
               (unsigned long long)stats.total_ipc_msgs,
               overruns,
               stats.max_stiefel_defect,
               stats.min_retract_us,
               stats.avg_retract_us,
               stats.max_retract_us,
               stats.sched_policy,
               stats.sched_priority,
               (unsigned long long)stats.cycles_per_sec);
    }

    uint32_t sid = areq.slab_id;
    devctl(fd, DCMD_PMTP_FREE_SLAB, &sid, sizeof(sid), NULL);
    munmap(map, areq.shm_bytes);
    close(shm_fd);
    close(fd);
    return EXIT_SUCCESS;
}
