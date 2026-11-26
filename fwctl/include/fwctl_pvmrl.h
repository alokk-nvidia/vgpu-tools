/* SPDX-License-Identifier: MIT */
/* PF-only PVMRL transport and scheduler response decoding. */
#ifndef FWCTL_PVMRL_H
#define FWCTL_PVMRL_H

#include <stddef.h>
#include <stdint.h>
#include "nvkv.h"
#include "gmcapi_pvmrl.h"

#define FWCTL_SCHED_CAPS_NVKV_WORDS NVGMC_PVMRL_SCHED_CAPS_RESPONSE_KV_COUNT
#define FWCTL_SCHED_STATE_NVKV_WORDS NVGMC_PVMRL_SCHED_STATE_RESPONSE_KV_COUNT

struct fwctl_sched_caps {
        /* Scalar capability values are indexed by NVGMC_PVMRL_SCHED_CAPS_*. */
        NvU32 values[NVGMC_PVMRL_SCHED_CAPS_MIN_AVG_FACTOR_FOR_ARR + 1];
};

struct fwctl_sched_state {
        NvU32 policy;
        NvU32 arr_enabled;
        NvU32 timeslice_ns;
        NvU32 avg_factor;
        NvU32 active_vgpu_count;
};

struct fwctl_sched_log_entry {
        NvU64 timestamp_ns;
        int64_t time_run_total_ns;
        NvU64 cumulative_preemption_ns;
        NvU64 cumulative_idle_ns;
        NvU32 time_run_ns;
        NvU32 swrl_id;
        NvU32 target_timeslice_ns;
        NvU32 weight;
        NvU64 counters[NVGMC_PVMRL_SCHED_LOG_COUNTER_COUNT];
};

struct fwctl_sched_log {
        NvU32 engine_id, count, policy, arr_enabled, avg_factor, timeslice_ns;
        struct fwctl_sched_log_entry entries[NVGMC_PVMRL_SCHED_LOG_MAX_ENTRIES];
};

/* BDF selects the PF endpoint locally; it is never sent in the payload. */
int fwctl_pvmrl_check_pf(NvU64 dbdf);

/* Send only raw NVKV words after the standard Nova FWCTL header. */
int fwctl_pvmrl_rpc(int fd, NvU32 command_id, const NvU64 *kv,
                    NvU32 kv_count, void *out_buf, size_t out_size,
                    size_t *out_payload_size);
int fwctl_query_sched_caps(int fd, struct fwctl_sched_caps *caps);
int fwctl_query_sched_state(int fd, struct fwctl_sched_state *state);
/* Consumes up to 100 unread records from the same buffer as nvidia-smi -sl. */
int fwctl_query_sched_log(int fd, struct fwctl_sched_log *log);
/* Capture an ioctl failure without printing it; zero means no ioctl error. */
int fwctl_query_sched_log_quiet(int fd, struct fwctl_sched_log *log,
                               int *rpc_errno);
const char *fwctl_sched_policy_name(NvU32 gmc_policy);
int fwctl_sched_policy_supported(const struct fwctl_sched_caps *caps,
                                 NvU32 gmc_policy);

#endif /* FWCTL_PVMRL_H */
