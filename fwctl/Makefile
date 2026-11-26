# SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
# SPDX-License-Identifier: MIT
#
# Build rules for the vgpu-mgmt userspace CLI: compiles the per-subcommand
# .c files plus shared helpers (fwctl_common, nvkv, prc_knob) into a single
# statically linked binary against the in-tree headers under include/.

CC := gcc
PYTHON ?= python3
CFLAGS := -O2 -Iinclude
LDFLAGS :=

TARGET := vgpu-mgmt
TEST_TARGETS := tests/test-pvmrl-set-sched-state tests/test-pvmrl-get tests/test-pvmrl-sched-log \
	tests/test-pvmrl-transport tests/pvmrl-rpc-probe tests/test-pvmrl-probe
PVMRL_COMMON_SRCS := nv_pvmrl.c fwctl_common.c nvkv.c
TEST_WRAP := -Wl,--wrap=ioctl,--wrap=close,--wrap=posix_memalign \
	-Wl,--wrap=check_nvidia_vendor_dbdf,--wrap=check_is_pf_dbdf \
	-Wl,--wrap=open_nova_core_fwctl_for_dbdf

SRCS := \
	vgpu-mgmt.c \
	fwctl_common.c \
	nv_add_vgpu_type.c \
	vgpumeta.c \
	nv_assign_vgpu_type.c \
	nv_deassign_vgpu_type.c \
	nv_query_supported_vgpu_types.c \
	nv_query_creatable_vgpu_types.c \
	nv_query_assigned_vf_vgpu_type.c \
	nv_query_vgpu_properties.c \
	nv_pvmrl_set_sched_state.c \
	nv_pvmrl_get.c \
	nv_pvmrl.c \
	nv_query_vgpu_mode.c \
	nv_set_vgpu_mode.c \
	prc_knob.c \
	nvkv.c

all: $(TARGET)

.PHONY: all test test-pvmrl-inputs test-pvmrl-inputs-sanitize clean

$(TARGET): $(SRCS) $(wildcard include/*.h)
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDFLAGS)

tests/test-pvmrl-set-sched-state: tests/test_pvmrl_set_sched_state.c nv_pvmrl_set_sched_state.c $(PVMRL_COMMON_SRCS) $(wildcard include/*.h)
	$(CC) $(CFLAGS) -Wall -Wextra -o $@ tests/test_pvmrl_set_sched_state.c nv_pvmrl_set_sched_state.c $(PVMRL_COMMON_SRCS) $(TEST_WRAP) $(LDFLAGS)

tests/test-pvmrl-get: tests/test_pvmrl_get.c nv_pvmrl_get.c $(PVMRL_COMMON_SRCS) $(wildcard include/*.h)
	$(CC) $(CFLAGS) -Wall -Wextra -o $@ tests/test_pvmrl_get.c nv_pvmrl_get.c $(PVMRL_COMMON_SRCS) $(TEST_WRAP) $(LDFLAGS)

tests/test-pvmrl-sched-log: tests/test_pvmrl_sched_log.c nv_pvmrl_get.c $(PVMRL_COMMON_SRCS) $(wildcard include/*.h)
	$(CC) $(CFLAGS) -Wall -Wextra -o $@ tests/test_pvmrl_sched_log.c nv_pvmrl_get.c $(PVMRL_COMMON_SRCS) $(TEST_WRAP) -Wl,--wrap=nanosleep $(LDFLAGS)

tests/test-pvmrl-transport: tests/test_pvmrl_transport.c $(PVMRL_COMMON_SRCS) $(wildcard include/*.h)
	$(CC) $(CFLAGS) -Wall -Wextra -o $@ tests/test_pvmrl_transport.c $(PVMRL_COMMON_SRCS) -Wl,--wrap=ioctl $(LDFLAGS)

tests/pvmrl-rpc-probe: tests/pvmrl_rpc_probe.c fwctl_common.c nvkv.c $(wildcard include/*.h)
	$(CC) $(CFLAGS) -Wall -Wextra -o $@ tests/pvmrl_rpc_probe.c fwctl_common.c nvkv.c $(LDFLAGS)

tests/test-pvmrl-probe: tests/test_pvmrl_probe.c tests/pvmrl_rpc_probe.c fwctl_common.c nvkv.c $(wildcard include/*.h)
	$(CC) $(CFLAGS) -Wall -Wextra -o $@ tests/test_pvmrl_probe.c fwctl_common.c nvkv.c $(TEST_WRAP) $(LDFLAGS)

tests/test-pvmrl-probe-sanitize: tests/test_pvmrl_probe.c tests/pvmrl_rpc_probe.c fwctl_common.c nvkv.c $(wildcard include/*.h)
	$(CC) -O1 -g -Iinclude -Wall -Wextra -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=all -o $@ tests/test_pvmrl_probe.c fwctl_common.c nvkv.c $(TEST_WRAP) $(LDFLAGS)

test-pvmrl-inputs-sanitize: tests/test-pvmrl-probe-sanitize
	ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 ./tests/test-pvmrl-probe-sanitize

test-pvmrl-inputs: tests/pvmrl-rpc-probe tests/test-pvmrl-probe
	./tests/test-pvmrl-probe
	$(PYTHON) tests/test_pvmrl_inputs.py --self-test

test: $(TEST_TARGETS)
	./tests/test-pvmrl-set-sched-state
	./tests/test-pvmrl-get
	./tests/test-pvmrl-sched-log
	./tests/test-pvmrl-transport
	./tests/test-pvmrl-probe
	$(PYTHON) tests/test_pvmrl_inputs.py --self-test

clean:
	rm -f $(TARGET) $(TEST_TARGETS) tests/test-pvmrl-probe-sanitize
