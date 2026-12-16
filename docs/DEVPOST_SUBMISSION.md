# Devpost Submission Copy — QNX Global Hackathon 2026

## Project Name
**POLYDIM-QNX 8.0 Real-Time Manifold Suite**

## Tagline
Zero-copy Stiefel manifold Resource Manager (`/dev/pmtp`), deterministic zero-malloc Mathesis C11 VM, and `SCHED_FIFO` jitter profiler on QNX Neutrino 8.0 RTOS.

## Recommended Track & Bonus Prizes
- **Primary Track:** Low-level Software
- **Bonus Prize Target:** Best Use of QNX-specific Technologies (`resmgr_attach`, `MsgSend`/`MsgReceive`/`MsgReply`, `shm_open(SHM_ANON)` + `shm_create_handle`/`shm_open_handle`, `SCHED_FIFO`, `ClockCycles()`)

## Inspiration
High-dimensional robotics, medical, and aerospace control loops require both microsecond real-time determinism and provable geometric stability. Conventional user-space runtimes suffer from garbage-collection pauses, heap fragmentation, serialization bottlenecks, and numerical drift off orthogonal manifolds.

## What It Does
1. **`/dev/pmtp` QNX 8.0 Native Resource Manager (`pmtp_resmgr`):** Runs under `SCHED_FIFO`, mounts `/dev/pmtp` in QNX pathname space, allocates PID-scoped capability-protected zero-copy shared memory slabs via `shm_create_handle()`, and performs zero-malloc Order-4 Polar Retraction on the Stiefel manifold $St(k, D)$ using Neumaier compensated summation.
2. **Mathesis Real-Time C11 VM (`mth_rt_vm`):** Maps zero-copy slabs via `shm_open_handle()` and executes bounded-WCET manifold control cycles with fail-closed `NaN`/`Inf` and orthogonality gates ($\|X^T X - I_k\|_F \le 10^{-12}$, polishing to target $10^{-15}$).
3. **RTOS Jitter & Invariance Profiler (`pmtp_profiler_agent` + `host/qnx_stiefel_profiler.py`):** Measures periodic `SCHED_FIFO` wake-up jitter and zero-copy IPC latency via `ClockCycles()` and renders a standalone HTML5/SVG telemetry dashboard.

## Built With
- C11 (`gnu11`), QNX SDP 8.0 (`qcc`, `mkifs`), QNX Neutrino 8.0 Microkernel (`resmgr`, `devctl`, `shm_open_handle`, `SCHED_FIFO`, `ClockCycles`), QEMU (`x86_64`), Python 3, HTML5/SVG.
