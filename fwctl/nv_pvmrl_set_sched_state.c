/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: MIT
 *
 * PVMRL scheduler-state update. SCHED_STATE follows production NVML's non-MIG
 * interface: GR0, active-vGPU preflight, direct GMC policy encoding, capability-based
 * ARR validation, and status-only SET completion.
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <getopt.h>
#include <sys/ioctl.h>

#include "fwctl.h"
#include "fwctl_common.h"
#include "fwctl_pvmrl.h"
#include "gmcapi_pvmrl.h"
#include "nvkv.h"

#define PVMRL_SET_MAX_NVKV_WORDS 4U

struct pvmrl_set_options {
        NvU32 sched_policy;
        NvU32 frequency_for_arr;
        NvU32 avg_factor_for_arr;
        int got_sched_policy;
        int got_frequency_for_arr;
        int got_avg_factor_for_arr;
};

/* CLI policy values are the GMC wire values; validate without translating. */
static int validate_sched_policy(NvU32 policy)
{
        switch (policy) {
        case GMCAPI_PVMRL_SCHED_POLICY_BEST_EFFORT:
        case GMCAPI_PVMRL_SCHED_POLICY_EQUAL_SHARE:
        case GMCAPI_PVMRL_SCHED_POLICY_FIXED_SHARE:
                return 0;
        default:
                fprintf(stderr,
                        "error: --policy must be 1 (Best Effort), "
                        "2 (Equal Share), or 3 (Fixed Share); got %u\n", policy);
                return -1;
        }
}

/* Check the required policy and encode locally; ARR compatibility is checked
 * after the active-vGPU preflight.
 */
static int encode_sched_state(const struct pvmrl_set_options *opts,
                              NvU64 *kv, NvU32 kv_limit, NvU32 *kv_count)
{
        NVKVContext ctx;
        NvU64 count;

        if (!opts->got_sched_policy) {
                fprintf(stderr, "error: sched-state requires --policy\n");
                return -1;
        }
        if (validate_sched_policy(opts->sched_policy))
                return -1;
        ctx = NVKV_BEGIN(kv, 0, kv_limit);
        nvkvSetImm32(&ctx, 0, NVGMC_PVMRL_SCHED_STATE_ENGINE_ID,
                     NVGMC_ENGINE_ID_DEF(GR, 0));
        nvkvSetImm32(&ctx, 0, NVGMC_PVMRL_SCHED_STATE_SCHED_POLICY,
                     opts->sched_policy);
        if (opts->got_frequency_for_arr)
                nvkvSetImm32(&ctx, 0,
                             NVGMC_PVMRL_SCHED_STATE_FREQUENCY_FOR_ARR,
                             opts->frequency_for_arr);
        if (opts->got_avg_factor_for_arr)
                nvkvSetImm32(&ctx, 0,
                             NVGMC_PVMRL_SCHED_STATE_AVG_FACTOR_FOR_ARR,
                             opts->avg_factor_for_arr);
        count = NVKV_END(&ctx);
        if (count > kv_limit) {
                fprintf(stderr, "error: sched-state NVKV payload overflow\n");
                return -1;
        }
        *kv_count = (NvU32)count;
        return 0;
}

/* Match nvidia-smi's active-vGPU preflight, then NVML's CAPS validation. */
static int validate_sched_state(int fd, const struct pvmrl_set_options *opts)
{
        struct fwctl_sched_state state;
        struct fwctl_sched_caps caps;
        NvU32 min_freq, max_freq, min_avg, max_avg;

        if (fwctl_query_sched_state(fd, &state))
                return -1;
        if (state.active_vgpu_count != 0) {
                fprintf(stderr,
                        "error: vGPU scheduler state cannot be configured while "
                        "vGPU instance%s %s active on this GPU [vGPU count = %u]; "
                        "stop all vGPU instances and retry\n",
                        state.active_vgpu_count == 1 ? "" : "s",
                        state.active_vgpu_count == 1 ? "is" : "are",
                        state.active_vgpu_count);
                return -1;
        }
        if ((opts->got_frequency_for_arr || opts->got_avg_factor_for_arr) &&
            opts->sched_policy == GMCAPI_PVMRL_SCHED_POLICY_BEST_EFFORT) {
                fprintf(stderr,
                        "error: -asf/--arr-frequency and -aavg/--arr-avg-factor "
                        "require Equal Share (-p 2) or Fixed Share (-p 3); "
                        "Best Effort (-p 1) does not accept ARR options\n");
                return -1;
        }
        /* GSP-RM still checks permissions in case a vGPU starts after GET. */
        if (fwctl_query_sched_caps(fd, &caps))
                return -1;
        if (!fwctl_sched_policy_supported(&caps, opts->sched_policy)) {
                fprintf(stderr, "error: policy %u is not supported by this GPU\n",
                        opts->sched_policy);
                return -1;
        }
        if ((opts->got_frequency_for_arr || opts->got_avg_factor_for_arr) &&
            !(caps.values[NVGMC_PVMRL_SCHED_CAPS_FLAGS] &
              GMCAPI_PVMRL_SCHED_CAP_ARR_SUPPORTED)) {
                fprintf(stderr, "error: this GPU does not support ARR options\n");
                return -1;
        }
        min_freq = caps.values[NVGMC_PVMRL_SCHED_CAPS_MIN_FREQUENCY_FOR_ARR];
        max_freq = caps.values[NVGMC_PVMRL_SCHED_CAPS_MAX_FREQUENCY_FOR_ARR];
        min_avg = caps.values[NVGMC_PVMRL_SCHED_CAPS_MIN_AVG_FACTOR_FOR_ARR];
        max_avg = caps.values[NVGMC_PVMRL_SCHED_CAPS_MAX_AVG_FACTOR_FOR_ARR];
        if (opts->frequency_for_arr != 0 &&
            (opts->frequency_for_arr < min_freq ||
             opts->frequency_for_arr > max_freq)) {
                fprintf(stderr,
                        "error: ARR frequency must be 0 (default) or "
                        "%u..%u Hz; got %u\n", min_freq, max_freq,
                        opts->frequency_for_arr);
                return -1;
        }
        if (opts->avg_factor_for_arr != 0 &&
            (opts->avg_factor_for_arr < min_avg ||
             opts->avg_factor_for_arr > max_avg)) {
                fprintf(stderr,
                        "error: ARR averaging factor must be 0 (default) or "
                        "%u..%u; got %u\n", min_avg, max_avg,
                        opts->avg_factor_for_arr);
                return -1;
        }
        return 0;
}

static void usage_pvmrl_set_sched_state(const char *prog)
{
        fprintf(stderr,
                "Usage: %s -b <pf-bdf> -p <1|2|3> [options]\n"
                "\n"
                "  -b, --bdf <bdf>             PF BDF selecting the pGPU/fwctl device\n"
                "  -p, --policy <1|2|3>        1=Best Effort, 2=Equal Share, 3=Fixed Share\n"
                "  -asf, --arr-frequency <Hz>  ARR frequency; 0/omitted selects defaults\n"
                "  -aavg, --arr-avg-factor <v> ARR average; 0/omitted selects defaults\n"
                "                              ARR options require -p 2 or -p 3;\n"
                "                              nonzero limits come from GPU SCHED_CAPS\n"
                "  -h, --help                  show this help\n"
                "\n"
                "Engine is always GR0. SET returns status only, not effective settings.\n"
                "The PF BDF selects the Nova endpoint; no BDF is sent to GSP.\n",
                prog);
}

int cmd_pvmrl_set_sched_state(const char *prog, int argc, char **argv)
{
        static const struct option long_options[] = {
                { "bdf", required_argument, NULL, 'b' },
                { "policy", required_argument, NULL, 'p' },
                { "arr-frequency", required_argument, NULL, 'f' },
                { "asf", required_argument, NULL, 'f' },
                { "arr-avg-factor", required_argument, NULL, 'a' },
                { "aavg", required_argument, NULL, 'a' },
                { "help", no_argument, NULL, 'h' },
                { NULL, 0, NULL, 0 },
        };
        struct pvmrl_set_options opts = {0};
        _Alignas(16) struct fwctl_rpc_nova_core response = {0};
        NvU64 kv[PVMRL_SET_MAX_NVKV_WORDS] = {0};
        NvU64 dbdf = 0;
        NvU32 kv_count = 0;
        size_t payload_size;
        int got_dbdf = 0, fd = -1, ret = EXIT_FAILURE, opt;

        while ((opt = getopt_long_only(argc, argv, "b:p:h",
                                       long_options, NULL)) != -1) {
                switch (opt) {
                case 'b':
                        if (got_dbdf++)
                                goto duplicate;
                        if (parse_dbdf(optarg, &dbdf)) {
                                fprintf(stderr, "error: invalid -b value '%s'\n", optarg);
                                return EXIT_FAILURE;
                        }
                        break;
                case 'p':
                        if (opts.got_sched_policy++)
                                goto duplicate;
                        if (parse_u32("--policy", optarg, &opts.sched_policy))
                                return EXIT_FAILURE;
                        break;
                case 'f':
                        if (opts.got_frequency_for_arr++)
                                goto duplicate;
                        if (parse_u32("--arr-frequency", optarg,
                                      &opts.frequency_for_arr))
                                return EXIT_FAILURE;
                        break;
                case 'a':
                        if (opts.got_avg_factor_for_arr++)
                                goto duplicate;
                        if (parse_u32("--arr-avg-factor", optarg,
                                      &opts.avg_factor_for_arr))
                                return EXIT_FAILURE;
                        break;
                case 'h':
                        usage_pvmrl_set_sched_state(prog);
                        return EXIT_SUCCESS;
                default:
                        usage_pvmrl_set_sched_state(prog);
                        return EXIT_FAILURE;
                }
        }
        if (reject_extra_args(prog, argc, argv))
                return EXIT_FAILURE;
        if (!got_dbdf) {
                fprintf(stderr, "error: -b <pf-bdf> is required\n\n");
                usage_pvmrl_set_sched_state(prog);
                return EXIT_FAILURE;
        }
        if (encode_sched_state(&opts, kv, PVMRL_SET_MAX_NVKV_WORDS, &kv_count))
                return EXIT_FAILURE;
        if (fwctl_pvmrl_check_pf(dbdf) < 0 || check_nvidia_vendor_dbdf(dbdf) < 0)
                return EXIT_FAILURE;
        fd = open_nova_core_fwctl_for_dbdf(dbdf);
        if (fd < 0) {
                fprintf(stderr, "no nova-core fwctl device found\n");
                return EXIT_FAILURE;
        }
        if (validate_sched_state(fd, &opts))
                goto out;
        if (fwctl_pvmrl_rpc(fd, FWCTL_CMD_NOVA_CORE_GMCAPI_PVMRL_SET_SCHED_STATE, kv, kv_count, &response,
                       sizeof(response), &payload_size))
                goto out;
        if (payload_size != 0) {
                fprintf(stderr, "error: unexpected PVMRL_SET_SCHED_STATE response payload\n");
                goto out;
        }
        fprintf(stdout, "PVMRL_SET_SCHED_STATE: OK\n");
        ret = EXIT_SUCCESS;
out:
        if (fd >= 0)
                close(fd);
        return ret;
duplicate:
        fprintf(stderr, "error: duplicate PVMRL_SET_SCHED_STATE option '%s'\n", argv[optind - 1]);
        return EXIT_FAILURE;
}
