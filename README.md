# POLYDIM-QNX 8.0 Real-Time Manifold Suite

**Deterministic Zero-Copy Stiefel Manifold Computing ($St(k, D)$), Real-Time Mathesis C11 VM, and `SCHED_FIFO` Jitter Profiler on QNX Neutrino 8.0 RTOS**

*Submission for the QNX Global Hackathon 2026 — Independent Research / POLYDIM-EinsofOS Research Initiative (Ariel García Traba)*

---

## Overview

Modern edge robotics, aerospace, and medical control systems require **sub-millisecond deterministic scheduling** alongside **provable numerical stability** for high-dimensional state estimation and geometric control. Standard user-space runtimes suffer from garbage-collection pauses, heap fragmentation, serialization overhead, and floating-point drift off orthogonal manifolds.

**POLYDIM-QNX 8.0 Real-Time Manifold Suite** brings native geometric computing directly onto the **QNX 8.0 microkernel** through three integrated, zero-malloc C11 components + a host telemetry profiler:

1. **`pmtp_resmgr` (`/dev/pmtp` — Native QNX 8.0 Resource Manager):**
   - Mounts `/dev/pmtp` in QNX pathname space via `dispatch_create()`, `iofunc_func_init()`, and `resmgr_attach()`.
   - Exchanges tensor commands via synchronous QNX Message Passing (`devctl()` / `MsgSend` / `MsgReceive` / `MsgReply`).
   - Allocates capability-protected **zero-copy shared memory slabs** (`shm_open(SHM_ANON)` + `shm_create_handle()` scoped to the calling client PID, mapped via `shm_open_handle()`).
   - Executes **Order-4 Polar Retraction** on the Stiefel manifold $St(k, D) = \{X \in \mathbb{R}^{D \times k} : X^T X = I_k\}$ using Neumaier compensated summation with zero heap allocations and fail-closed `NaN`/`Inf` rejection under `SCHED_FIFO`.
   - Exposes live kernel-cycle telemetry (`ClockCycles()` + `SYSPAGE_ENTRY(qtime)->cycles_per_sec`) via both `DCMD_PMTP_GET_STATS` and plain `read()` on `/dev/pmtp`.

2. **`mth_rt_vm` (Mathesis Real-Time C11 VM):**
   - Deterministic, bounded-WCET geometric control VM running under `SCHED_FIFO` with **zero `malloc`/`free`** in the control loop.
   - Maps a zero-copy `/dev/pmtp` slab via `shm_open_handle()`, executes a Mathesis instruction sequence (`INIT_FRAME → PERTURB_DRIFT → REMOTE_RETRACT → ASSERT_MANIFOLD → HALT_EQUILIBRIUM`), and enforces a fail-closed orthogonality gate ($\|X^T X - I_k\|_F \le 10^{-12}$).

3. **`pmtp_profiler_agent` + `host/qnx_stiefel_profiler.py` (RTOS Jitter & Invariance Profiler):**
   - Target agent running a periodic `SCHED_FIFO` timer (`clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, ...)`), measuring wake-up jitter and zero-copy IPC latency via `ClockCycles()`, and emitting JSONL telemetry.
   - Host Python tool computing p50/p95/p99/max jitter, IPC latency, and worst-case Stiefel defect, and rendering a standalone interactive HTML5/SVG dashboard (`docs/qnx_telemetry_dashboard.html`).

---

## Repository Structure

```text
├── include/
│   └── pmtp_qnx_protocol.h        # Shared devctl(), SHM slab header & Stiefel math API
├── src/
│   ├── pmtp_stiefel_core.c        # Zero-malloc C11 Neumaier + Order-4 Polar Retraction
│   ├── pmtp_resmgr.c              # QNX 8.0 /dev/pmtp Resource Manager (SCHED_FIFO)
│   ├── mth_rt_vm.c                # Deterministic Mathesis Real-Time C11 VM
│   └── pmtp_profiler_agent.c      # Periodic SCHED_FIFO jitter & invariance target agent
├── host/
│   └── qnx_stiefel_profiler.py    # Host JSONL analyzer & HTML5/SVG dashboard generator
├── qnx_image/
│   └── polydim_qnx8.build         # QNX 8.0 x86_64 multiboot IFS buildfile (mkifs)
├── scripts/
│   ├── build_all.bat              # Cross-compile all 6 binaries (x86_64 + aarch64le)
│   └── run_qemu_aladin.sh         # Boot QNX 8.0 IFS headlessly in QEMU x86_64
├── docs/
│   ├── qnx8_live_run.jsonl        # Verified raw serial output from QNX 8.0 on QEMU
│   └── qnx_telemetry_dashboard.html
└── LICENSE                        # MIT License
```

---

## Build & Run Instructions

### Prerequisites
- **QNX Software Development Platform (SDP) 8.0** (`qcc`, `mkifs`, `qnxsdp-env.bat` / `qnxsdp-env.sh`)
- **QEMU** (`qemu-system-x86_64`) for x86_64 virtual target execution, or a **Raspberry Pi 4/5** (`aarch64le` binaries included)
- **Python 3.10+** for the host profiler

### 1. Cross-Compile for QNX 8.0 (`x86_64` and `aarch64le`)
```bat
scripts\build_all.bat
```
Produces 6 native QNX 8.0 ELF binaries in `build/` with `-std=gnu11 -O3 -Wall -Wextra` and zero warnings:
- `pmtp_resmgr_x86_64`, `mth_rt_vm_x86_64`, `pmtp_profiler_agent_x86_64`
- `pmtp_resmgr_aarch64le`, `mth_rt_vm_aarch64le`, `pmtp_profiler_agent_aarch64le`

### 2. Build the Bootable QNX 8.0 x86_64 IFS Image
```bat
call qnxsdp-env.bat
mkifs -v qnx_image\polydim_qnx8.build qnx_image\polydim_qnx8.ifs
```

### 3. Boot on QNX 8.0 in QEMU
```bash
qemu-system-x86_64 -m 512M -smp 2 -nographic -no-reboot -kernel qnx_image/polydim_qnx8.ifs | tee docs/qnx8_live_run.jsonl
```

### 4. Generate the Host Telemetry Dashboard
```bash
python3 host/qnx_stiefel_profiler.py docs/qnx8_live_run.jsonl --out docs/qnx_telemetry_dashboard.html
```

---

## License

MIT License — see [LICENSE](LICENSE).
