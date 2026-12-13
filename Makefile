# Cross-platform Makefile for POLYDIM-QNX 8.0 Real-Time Manifold Suite
# Requires QNX SDP 8.0 environment sourced (source qnxsdp-env.sh)

ARCHS   := x86_64 aarch64le
CFLAGS  := -std=gnu11 -O3 -Wall -Wextra -Iinclude
LDFLAGS := -lm
BUILD   := build

.PHONY: all clean ifs

all: $(BUILD) $(foreach A,$(ARCHS),$(BUILD)/pmtp_resmgr_$(A) $(BUILD)/mth_rt_vm_$(A) $(BUILD)/pmtp_profiler_agent_$(A))

$(BUILD):
	mkdir -p $(BUILD)

define BUILD_RULES
$(BUILD)/pmtp_resmgr_$(1): src/pmtp_stiefel_core.c src/pmtp_resmgr.c include/pmtp_qnx_protocol.h | $(BUILD)
	qcc -Vgcc_nto$(1) $$(CFLAGS) src/pmtp_stiefel_core.c src/pmtp_resmgr.c -o $$@ $$(LDFLAGS)

$(BUILD)/mth_rt_vm_$(1): src/pmtp_stiefel_core.c src/mth_rt_vm.c include/pmtp_qnx_protocol.h | $(BUILD)
	qcc -Vgcc_nto$(1) $$(CFLAGS) src/pmtp_stiefel_core.c src/mth_rt_vm.c -o $$@ $$(LDFLAGS)

$(BUILD)/pmtp_profiler_agent_$(1): src/pmtp_stiefel_core.c src/pmtp_profiler_agent.c include/pmtp_qnx_protocol.h | $(BUILD)
	qcc -Vgcc_nto$(1) $$(CFLAGS) src/pmtp_stiefel_core.c src/pmtp_profiler_agent.c -o $$@ $$(LDFLAGS)
endef

$(foreach A,$(ARCHS),$(eval $(call BUILD_RULES,$(A))))

ifs: $(BUILD)/pmtp_resmgr_x86_64 $(BUILD)/mth_rt_vm_x86_64 $(BUILD)/pmtp_profiler_agent_x86_64
	mkifs -v qnx_image/polydim_qnx8.build qnx_image/polydim_qnx8.ifs

clean:
	rm -rf $(BUILD) qnx_image/polydim_qnx8.ifs
