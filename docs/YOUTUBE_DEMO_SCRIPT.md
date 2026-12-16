# QNX Global Hackathon 2026 — Demo Video Script (< 3 Minutes)

**Title:** POLYDIM-QNX 8.0: Zero-Copy Stiefel Manifold Resource Manager, Mathesis RT VM & SCHED_FIFO Profiler
**Target Duration:** 2 min 30 sec (strictly under 3:00 limit)

---

## Shot-by-Shot Script

### [0:00 – 0:25] Problem & Architecture (Slide / README)
- **Narration:** "Hi, I'm Ariel García Traba, presenting the POLYDIM-QNX 8.0 Real-Time Manifold Suite. High-dimensional robotics, medical, and aerospace controllers need two things simultaneously: deterministic real-time scheduling and provable numerical stability without garbage-collection pauses or serialization drift. We built a complete zero-malloc C11 geometric computing stack natively on QNX 8.0."
- **On screen:** Show the 3-component architecture in `README.md`:
  1. `/dev/pmtp` QNX 8.0 Resource Manager (`resmgr_attach`, `MsgSend`/`devctl`, `shm_open_handle`, `SCHED_FIFO`)
  2. `mth_rt_vm` Mathesis Real-Time C11 VM (zero heap allocations in control loop)
  3. `pmtp_profiler_agent` + Host HTML5 Telemetry Dashboard

### [0:25 – 0:55] Cross-Compilation with QNX SDP 8.0 (`qcc`)
- **Narration:** "Using QNX SDP 8.0, a single command cross-compiles all three components with `-std=gnu11 -O3 -Wall -Wextra` and zero warnings for both `x86_64` (QEMU) and `aarch64le` (Raspberry Pi 5), then builds a 2.6 MB bootable QNX 8.0 Neutrino SMP image with `mkifs`."
- **On screen:** Run `scripts\build_all.bat` and `mkifs -v qnx_image\polydim_qnx8.build qnx_image\polydim_qnx8.ifs`.

### [0:55 – 1:50] Live Boot & Execution on QNX 8.0 (QEMU)
- **Narration:** "Now we boot QNX 8.0 Neutrino SMP live inside QEMU. First, `/bin/pmtp_resmgr` mounts `/dev/pmtp` at `SCHED_FIFO` priority 20. Next, `mth_rt_vm` opens `/dev/pmtp`, receives a PID-scoped zero-copy shared memory handle via `shm_create_handle` and `shm_open_handle`, and executes 50 Mathesis manifold control cycles—enforcing Stiefel orthogonality gate $\|X^T X - I_k\|_F \le 10^{-12}$ (target $\le 10^{-15}$) using Order-4 Polar Retraction and Neumaier compensated summation. Finally, `pmtp_profiler_agent` runs 100 periodic `SCHED_FIFO` ticks measuring wake-up jitter and IPC latency with `ClockCycles()`."
- **On screen:** Show the live QEMU serial output (`pidin info`, `cat /dev/pmtp`, `mth_rt_vm` JSON output `HALT_EQUILIBRIUM_OK`, `pmtp_profiler_agent` JSONL stream, and final `cat /dev/pmtp` stats).

### [1:50 – 2:30] Host Profiler Dashboard & Wrap-Up
- **Narration:** "Feeding the raw QNX 8.0 serial telemetry into our host profiler generates an interactive HTML5 dashboard showing p50/p99 `SCHED_FIFO` jitter, zero-copy IPC latency, and worst-case Stiefel defect below $10^{-15}$. The entire suite is MIT-licensed and ready to reproduce on QEMU or Raspberry Pi 5. Thank you!"
- **On screen:** Run `python3 host/qnx_stiefel_profiler.py docs/qnx8_live_run.jsonl` and open `docs/qnx_telemetry_dashboard.html` in the browser.
