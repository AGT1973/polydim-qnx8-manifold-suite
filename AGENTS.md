# AGENTS.md — POLYDIM-QNX 8.0 Real-Time Manifold Suite

- **Event:** QNX Global Hackathon 2026 (`https://qnx.devpost.com`)
- **Deadline:** Tuesday, December 15, 2026 — 14:00 ET (16:00 ART)
- **Affiliation:** Independent Research / POLYDIM-EinsofOS Research Initiative (Ariel García Traba)
- **License:** MIT
- **Target Platforms:** QNX Neutrino 8.0 RTOS (`x86_64` via QEMU, `aarch64le` via Raspberry Pi 4/5)
- **Toolchain:** QNX SDP 8.0 (`qcc -Vgcc_ntox86_64`, `qcc -Vgcc_ntoaarch64le`, `mkifs`)
- **Verification Gate:** Zero warnings (`-Wall -Wextra`), zero heap allocations in the real-time Stiefel retraction & Mathesis VM critical loops, live execution inside QNX 8.0 with verified Stiefel orthogonality defect `||X^T X - I_k||_F <= 1e-15`.
