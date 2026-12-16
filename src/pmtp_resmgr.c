/*
 * POLYDIM-QNX 8.0 Native Resource Manager (/dev/pmtp)
 *
 * QNX-specific microkernel technologies demonstrated:
 *   1. Resource Manager framework (dispatch_create, resmgr_attach, iofunc_func_init)
 *   2. Synchronous Message Passing IPC via devctl() (MsgSend / MsgReceive / MsgReply)
 *   3. Capability-based Zero-Copy Shared Memory (shm_open(SHM_ANON) + shm_create_handle)
 *   4. Deterministic real-time SCHED_FIFO priority scheduling
 *   5. High-resolution Cycle Counter telemetry via ClockCycles() & SYSPAGE_ENTRY(qtime)
 */

#include "pmtp_qnx_protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/iofunc.h>
#include <sys/mman.h>
#include <sys/neutrino.h>
#include <sys/resmgr.h>
#include <sys/syspage.h>
#include <unistd.h>

typedef struct {
    int                 in_use;
    uint32_t            slab_id;
    pid_t               owner_pid;
    iofunc_ocb_t       *owner_ocb;
    int                 shm_fd;
    size_t              shm_bytes;
    void               *map_addr;
    pmtp_slab_header_t *hdr;
    double             *data;
} slab_slot_t;

static slab_slot_t  g_slabs[PMTP_MAX_SLABS];
static uint32_t     g_next_slab_id = 1;
static pmtp_stats_t g_stats;
static uint64_t     g_cps = 1000000000ULL;
static volatile sig_atomic_t g_running = 1;

static resmgr_connect_funcs_t g_connect_funcs;
static resmgr_io_funcs_t      g_io_funcs;
static iofunc_attr_t          g_attr;

static void handle_sig(int sig) {
    (void)sig;
    g_running = 0;
}

static slab_slot_t *find_slab(uint32_t slab_id) {
    for (int i = 0; i < PMTP_MAX_SLABS; ++i) {
        if (g_slabs[i].in_use && g_slabs[i].slab_id == slab_id) {
            return &g_slabs[i];
        }
    }
    return NULL;
}

static int io_close_ocb_pmtp(resmgr_context_t *ctp, void *reserved, RESMGR_OCB_T *ocb_ptr) {
    iofunc_ocb_t *ocb = (iofunc_ocb_t *)ocb_ptr;
    for (int i = 0; i < PMTP_MAX_SLABS; ++i) {
        if (g_slabs[i].in_use && g_slabs[i].owner_ocb == ocb) {
            munmap(g_slabs[i].map_addr, g_slabs[i].shm_bytes);
            close(g_slabs[i].shm_fd);
            memset(&g_slabs[i], 0, sizeof(g_slabs[i]));
            if (g_stats.active_slabs > 0) {
                g_stats.active_slabs--;
            }
        }
    }
    return iofunc_close_ocb_default(ctp, reserved, ocb_ptr);
}

static int io_read_pmtp(resmgr_context_t *ctp, io_read_t *msg, RESMGR_OCB_T *ocb_ptr) {
    iofunc_ocb_t *ocb = (iofunc_ocb_t *)ocb_ptr;
    int status = iofunc_read_verify(ctp, msg, ocb, NULL);
    if (status != EOK) {
        return status;
    }
    if ((msg->i.xtype & _IO_XTYPE_MASK) != _IO_XTYPE_NONE) {
        return ENOSYS;
    }
    if (ocb->offset < 0) {
        return EINVAL;
    }

    char buf[512];
    int len = snprintf(
        buf, sizeof(buf),
        "POLYDIM-QNX 8.0 /dev/pmtp Resource Manager\n"
        "active_slabs=%u total_retractions=%llu total_ipc=%llu\n"
        "max_stiefel_defect=%.3e min_us=%.2f avg_us=%.2f max_us=%.2f\n"
        "sched_policy=%d sched_priority=%d cycles_per_sec=%llu\n",
        g_stats.active_slabs,
        (unsigned long long)g_stats.total_retractions,
        (unsigned long long)g_stats.total_ipc_msgs,
        g_stats.max_stiefel_defect,
        g_stats.total_retractions ? g_stats.min_retract_us : 0.0,
        g_stats.avg_retract_us,
        g_stats.max_retract_us,
        g_stats.sched_policy,
        g_stats.sched_priority,
        (unsigned long long)g_stats.cycles_per_sec);

    if (len < 0) len = 0;
    if ((size_t)len >= sizeof(buf)) len = (int)sizeof(buf) - 1;

    off_t nleft = (off_t)len - ocb->offset;
    if (nleft <= 0) {
        _IO_SET_READ_NBYTES(ctp, 0);
        return EOK;
    }
    size_t nbytes = (size_t)nleft;
    if (nbytes > msg->i.nbytes) {
        nbytes = msg->i.nbytes;
    }

    MsgReply(ctp->rcvid, (int)nbytes, buf + ocb->offset, nbytes);
    ocb->offset += (off_t)nbytes;
    return _RESMGR_NOREPLY;
}

static int io_devctl_pmtp(resmgr_context_t *ctp, io_devctl_t *msg, RESMGR_OCB_T *ocb_ptr) {
    iofunc_ocb_t *ocb = (iofunc_ocb_t *)ocb_ptr;
    int sts = iofunc_devctl_default(ctp, msg, ocb);
    if (sts != _RESMGR_DEFAULT) {
        return sts;
    }

    g_stats.total_ipc_msgs++;
    void *data = _DEVCTL_DATA(msg->i);
    int nbytes = 0;

    switch (msg->i.dcmd) {
    case DCMD_PMTP_ALLOC_SLAB: {
        if (msg->i.nbytes < sizeof(pmtp_alloc_req_t)) {
            return EINVAL;
        }
        pmtp_alloc_req_t *req = (pmtp_alloc_req_t *)data;
        nbytes = (int)sizeof(*req);

        if (req->rows_d == 0 || req->cols_k == 0 ||
            req->rows_d > PMTP_MAX_D || req->cols_k > PMTP_MAX_K ||
            req->cols_k > req->rows_d) {
            req->status = PMTP_ERR_BOUNDS;
            break;
        }

        int slot_idx = -1;
        for (int i = 0; i < PMTP_MAX_SLABS; ++i) {
            if (!g_slabs[i].in_use) {
                slot_idx = i;
                break;
            }
        }
        if (slot_idx < 0) {
            req->status = PMTP_ERR_FULL;
            break;
        }

        size_t payload_bytes = (size_t)req->rows_d * (size_t)req->cols_k * sizeof(double);
        size_t total_bytes = sizeof(pmtp_slab_header_t) + payload_bytes;
        /* Page-align up to 4096 bytes */
        total_bytes = (total_bytes + 4095U) & ~4095U;

        int fd = shm_open(SHM_ANON, O_RDWR | O_CREAT, 0600);
        if (fd < 0) {
            req->status = PMTP_ERR_SYSCALL;
            break;
        }
        if (ftruncate(fd, (off_t)total_bytes) != 0) {
            close(fd);
            req->status = PMTP_ERR_SYSCALL;
            break;
        }

        void *addr = mmap(NULL, total_bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
        if (addr == MAP_FAILED) {
            close(fd);
            req->status = PMTP_ERR_SYSCALL;
            break;
        }

        /* Grant zero-copy handle strictly to the calling client PID (QNX 8.0 capability) */
        shm_handle_t handle = 0;
        if (shm_create_handle(fd, ctp->info.pid, O_RDWR, &handle, 0) != 0) {
            munmap(addr, total_bytes);
            close(fd);
            req->status = PMTP_ERR_SYSCALL;
            break;
        }

        memset(addr, 0, total_bytes);
        pmtp_slab_header_t *hdr = (pmtp_slab_header_t *)addr;
        uint32_t sid = g_next_slab_id++;
        if (g_next_slab_id == 0) g_next_slab_id = 1;
        while (sid == 0 || find_slab(sid) != NULL) {
            sid = g_next_slab_id++;
            if (g_next_slab_id == 0) g_next_slab_id = 1;
        }
        hdr->magic   = PMTP_SLAB_MAGIC;
        hdr->version = 1;
        hdr->slab_id = sid;
        hdr->rows_d  = req->rows_d;
        hdr->cols_k  = req->cols_k;
        hdr->flags   = 0;
        hdr->seq_no  = 0;

        slab_slot_t *s = &g_slabs[slot_idx];
        s->in_use    = 1;
        s->slab_id   = sid;
        s->owner_pid = ctp->info.pid;
        s->owner_ocb = ocb;
        s->shm_fd    = fd;
        s->shm_bytes = total_bytes;
        s->map_addr  = addr;
        s->hdr       = hdr;
        s->data      = (double *)((uint8_t *)addr + sizeof(pmtp_slab_header_t));

        g_stats.active_slabs++;

        req->slab_id    = sid;
        req->shm_bytes  = (uint32_t)total_bytes;
        req->shm_handle = handle;
        snprintf(req->shm_name, sizeof(req->shm_name), "shm_handle:%u", sid);
        req->status     = PMTP_OK;
        break;
    }

    case DCMD_PMTP_RETRACT_SLAB: {
        if (msg->i.nbytes < sizeof(pmtp_retract_req_t)) {
            return EINVAL;
        }
        pmtp_retract_req_t *req = (pmtp_retract_req_t *)data;
        nbytes = (int)sizeof(*req);

        slab_slot_t *s = find_slab(req->slab_id);
        if (!s) {
            req->status = PMTP_ERR_NOT_FOUND;
            break;
        }
        if (s->owner_pid != ctp->info.pid || s->owner_ocb != ocb) {
            req->status = PMTP_ERR_PERM;
            break;
        }

        uint32_t rows_d = s->hdr->rows_d;
        uint32_t cols_k = s->hdr->cols_k;
        if (rows_d == 0 || cols_k == 0 || rows_d > PMTP_MAX_D || cols_k > PMTP_MAX_K || cols_k > rows_d) {
            req->status = PMTP_ERR_BOUNDS;
            break;
        }
        size_t total = (size_t)rows_d * (size_t)cols_k;
        double work_buf[PMTP_MAX_D * PMTP_MAX_K];
        memcpy(work_buf, s->data, total * sizeof(double));

        uint64_t t0 = ClockCycles();
        double def_before = 0.0, def_after = 0.0;
        uint32_t iters = 0;
        int rc = pmtp_polar_retract_order4(
            work_buf, rows_d, cols_k,
            req->max_iters, &def_before, &def_after, &iters);
        uint64_t t1 = ClockCycles();

        uint64_t elapsed_cyc = (t1 >= t0) ? (t1 - t0) : 0;
        double elapsed_us = ((double)elapsed_cyc * 1e6) / (double)g_cps;

        req->defect_before  = def_before;
        req->defect_after   = def_after;
        req->iters_used     = iters;
        req->elapsed_cycles = elapsed_cyc;
        req->elapsed_us     = elapsed_us;
        req->status         = rc;

        if (rc == PMTP_OK) {
            uint64_t seq = __atomic_load_n(&s->hdr->seq_no, __ATOMIC_RELAXED);
            if (seq & 1ULL) seq++;
            __atomic_store_n(&s->hdr->seq_no, seq + 1ULL, __ATOMIC_RELEASE);
            __atomic_thread_fence(__ATOMIC_SEQ_CST);
            memcpy(s->data, work_buf, total * sizeof(double));
            s->hdr->flags         |= 1U;
            s->hdr->stiefel_defect = def_after;
            s->hdr->last_cycles    = elapsed_cyc;
            s->hdr->last_us        = elapsed_us;
            __atomic_store_n(&s->hdr->seq_no, seq + 2ULL, __ATOMIC_RELEASE);

            uint64_t n = g_stats.total_retractions;
            if (n == 0 || elapsed_us < g_stats.min_retract_us) {
                g_stats.min_retract_us = elapsed_us;
            }
            if (elapsed_us > g_stats.max_retract_us) {
                g_stats.max_retract_us = elapsed_us;
            }
            g_stats.avg_retract_us = ((g_stats.avg_retract_us * (double)n) + elapsed_us) / (double)(n + 1);
            if (def_after > g_stats.max_stiefel_defect) {
                g_stats.max_stiefel_defect = def_after;
            }
            g_stats.total_retractions++;
        }
        break;
    }

    case DCMD_PMTP_GET_STATS: {
        if (msg->i.nbytes < sizeof(pmtp_stats_t)) {
            return EINVAL;
        }
        pmtp_stats_t *out = (pmtp_stats_t *)data;
        *out = g_stats;
        nbytes = (int)sizeof(*out);
        break;
    }

    case DCMD_PMTP_FREE_SLAB: {
        if (msg->i.nbytes < sizeof(uint32_t)) {
            return EINVAL;
        }
        uint32_t *sid = (uint32_t *)data;
        slab_slot_t *s = find_slab(*sid);
        if (!s) {
            return ENOENT;
        }
        if (s->owner_pid != ctp->info.pid || s->owner_ocb != ocb) {
            return EPERM;
        }
        munmap(s->map_addr, s->shm_bytes);
        close(s->shm_fd);
        memset(s, 0, sizeof(*s));
        if (g_stats.active_slabs > 0) {
            g_stats.active_slabs--;
        }
        nbytes = 0;
        break;
    }

    default:
        return ENOSYS;
    }

    memset(&msg->o, 0, sizeof(msg->o));
    msg->o.nbytes = (uint32_t)nbytes;
    return _RESMGR_PTR(ctp, &msg->o, sizeof(msg->o) + (size_t)nbytes);
}

int main(int argc, char **argv) {
    int rt_prio = 20;
    if (argc > 1) {
        int p = atoi(argv[1]);
        if (p >= 1 && p <= 63) {
            rt_prio = p;
        }
    }

    signal(SIGINT, handle_sig);
    signal(SIGTERM, handle_sig);

    /* Elevate to real-time SCHED_FIFO */
    struct sched_param sp;
    memset(&sp, 0, sizeof(sp));
    sp.sched_priority = rt_prio;
    int policy = SCHED_FIFO;
    if (pthread_setschedparam(pthread_self(), policy, &sp) != 0) {
        pthread_getschedparam(pthread_self(), &policy, &sp);
    }

    g_cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
    if (g_cps == 0) g_cps = 1000000000ULL;

    memset(&g_stats, 0, sizeof(g_stats));
    g_stats.cycles_per_sec = g_cps;
    g_stats.sched_policy   = policy;
    g_stats.sched_priority = sp.sched_priority;

    dispatch_t *dpp = dispatch_create();
    if (!dpp) {
        perror("dispatch_create");
        return EXIT_FAILURE;
    }

    resmgr_attr_t rattr;
    memset(&rattr, 0, sizeof(rattr));
    rattr.nparts_max   = 1;
    rattr.msg_max_size = 4096;

    iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &g_connect_funcs,
                     _RESMGR_IO_NFUNCS, &g_io_funcs);
    g_io_funcs.read      = io_read_pmtp;
    g_io_funcs.devctl    = io_devctl_pmtp;
    g_io_funcs.close_ocb = io_close_ocb_pmtp;

    iofunc_attr_init(&g_attr, S_IFNAM | 0666, 0, 0);

    int id = resmgr_attach(dpp, &rattr, PMTP_DEV_PATH, _FTYPE_ANY, 0,
                           &g_connect_funcs, &g_io_funcs, &g_attr);
    if (id == -1) {
        perror("resmgr_attach(/dev/pmtp)");
        return EXIT_FAILURE;
    }

    dispatch_context_t *ctp = dispatch_context_alloc(dpp);
    if (!ctp) {
        perror("dispatch_context_alloc");
        return EXIT_FAILURE;
    }

    printf("[pmtp_resmgr] Mounted %s | SCHED_FIFO prio=%d | cps=%llu\n",
           PMTP_DEV_PATH, g_stats.sched_priority, (unsigned long long)g_cps);
    fflush(stdout);

    while (g_running) {
        if ((ctp = dispatch_block(ctp)) == NULL) {
            if (errno == EINTR) continue;
            perror("dispatch_block");
            break;
        }
        dispatch_handler(ctp);
    }

    for (int i = 0; i < PMTP_MAX_SLABS; ++i) {
        if (g_slabs[i].in_use) {
            munmap(g_slabs[i].map_addr, g_slabs[i].shm_bytes);
            close(g_slabs[i].shm_fd);
        }
    }
    return EXIT_SUCCESS;
}
