/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: MIT
 *
 * Read PF scheduler capabilities, state and log over PVMRL GMCAPI.
 * Like production NVML scheduler queries, all commands select GR0.
 */
#include <ctype.h>
#include <errno.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <getopt.h>

#include "fwctl_common.h"
#include "fwctl_pvmrl.h"

struct pvmrl_get_options {
        NvU32 loop_seconds;
        int once;
};

/* Emit output only after validating the entire firmware reply. */
static int get_sched_caps(int fd, const char *bdf)
{
        struct fwctl_sched_caps caps;
        const NvU32 policies[] = {
                GMCAPI_PVMRL_SCHED_POLICY_BEST_EFFORT,
                GMCAPI_PVMRL_SCHED_POLICY_EQUAL_SHARE,
                GMCAPI_PVMRL_SCHED_POLICY_FIXED_SHARE,
        };
        unsigned int i, printed = 0;

        if (fwctl_query_sched_caps(fd, &caps))
                return -1;
        printf("GPU %s\n", bdf);
        printf("vGPU scheduler capabilities\n");
        for (i = 0; i < sizeof(policies) / sizeof(policies[0]); i++) {
                if (!fwctl_sched_policy_supported(&caps, policies[i]))
                        continue;
                printf("    %-32s: %s\n", printed++ ? "" : "Supported Policies",
                       fwctl_sched_policy_name(policies[i]));
        }
        if (!printed)
                printf("    %-32s: None\n", "Supported Policies");
        printf("    %-32s: %s\n", "ARR Mode",
               (caps.values[NVGMC_PVMRL_SCHED_CAPS_FLAGS] &
                GMCAPI_PVMRL_SCHED_CAP_ARR_SUPPORTED) ?
               "Supported" : "Not Supported");
        printf("    Supported Timeslice Range\n");
        printf("        %-28s: %u ns\n", "Maximum Timeslice",
               caps.values[NVGMC_PVMRL_SCHED_CAPS_MAX_TIMESLICE_NS]);
        printf("        %-28s: %u ns\n", "Minimum Timeslice",
               caps.values[NVGMC_PVMRL_SCHED_CAPS_MIN_TIMESLICE_NS]);
        printf("    Supported Scheduling Frequency\n");
        printf("        %-28s: %u Hz\n", "Maximum Frequency",
               caps.values[NVGMC_PVMRL_SCHED_CAPS_MAX_FREQUENCY_FOR_ARR]);
        printf("        %-28s: %u Hz\n", "Minimum Frequency",
               caps.values[NVGMC_PVMRL_SCHED_CAPS_MIN_FREQUENCY_FOR_ARR]);
        printf("    Supported ARR Averaging Factor\n");
        printf("        %-28s: %u\n", "Maximum Avg Factor",
               caps.values[NVGMC_PVMRL_SCHED_CAPS_MAX_AVG_FACTOR_FOR_ARR]);
        printf("        %-28s: %u\n", "Minimum Avg Factor",
               caps.values[NVGMC_PVMRL_SCHED_CAPS_MIN_AVG_FACTOR_FOR_ARR]);
        return 0;
}

/* Match nvidia-smi's v2 display: no runtime fields for inactive/Best Effort. */
static int get_sched_state(int fd, const char *bdf)
{
        struct fwctl_sched_state state;

        if (fwctl_query_sched_state(fd, &state))
                return -1;
        printf("GPU %s\n", bdf);
        printf("    %-32s: %u\n", "Active vGPUs", state.active_vgpu_count);
        printf("    %-32s: %s%s\n", "Scheduler Policy",
               fwctl_sched_policy_name(state.policy),
               state.policy == GMCAPI_PVMRL_SCHED_POLICY_OTHER ?
               " [not supported]" : "");
        if (!state.active_vgpu_count ||
            (state.policy != GMCAPI_PVMRL_SCHED_POLICY_EQUAL_SHARE &&
             state.policy != GMCAPI_PVMRL_SCHED_POLICY_FIXED_SHARE))
                return 0;
        printf("    %-32s: %u\n", "Average Factor", state.avg_factor);
        printf("    %-32s: %u\n", "Time Slice(ns)", state.timeslice_ns);
        return 0;
}

static const char sched_log_separator[] =
        "+------------------------------------------------------------------------------------------------------------------+";

/* Consume LOG first and use its policy for display. STATE supplies only the
 * active-vGPU count after a successful read. A failed ioctl can use STATE to
 * identify Best Effort; other failures remain errors. OTHER displays policy
 * information only, while UNKNOWN/configurable policies require active vGPUs
 * before displaying rows.
 */
static int print_sched_log_read(int fd,
                                 const char *bdf, struct fwctl_sched_log *log)
{
        struct fwctl_sched_state state;
        unsigned int i;
        int rpc_errno = 0;

        if (fwctl_query_sched_log_quiet(fd, log, &rpc_errno)) {
                /* Nova reports firmware failures as EIO. Confirm Best Effort
                 * through STATE before replacing that error with a notice.
                 */
                if ((rpc_errno == EIO || rpc_errno == EOPNOTSUPP) &&
                    fwctl_query_sched_state(fd, &state) == 0 &&
                    state.policy == GMCAPI_PVMRL_SCHED_POLICY_BEST_EFFORT) {
                        puts(sched_log_separator);
                        printf("GPU %s is operating with policy %s\n", bdf,
                               fwctl_sched_policy_name(state.policy));
                        printf("Scheduler logging is not supported for this policy.\n");
                        puts(sched_log_separator);
                        return 0;
                }
                if (rpc_errno)
                        fprintf(stderr, "FWCTL command 0x%08x failed: %s\n",
                                FWCTL_CMD_NOVA_CORE_GMCAPI_PVMRL_GET_SCHED_LOG,
                                strerror(rpc_errno));
                return -1;
        }
        if (fwctl_query_sched_state(fd, &state))
                return -1;
        puts(sched_log_separator);
        printf("GPU %s\n", bdf);
        printf("Engine Id          %u\n", log->engine_id);
        printf("Scheduler Policy   %s%s\n", fwctl_sched_policy_name(log->policy),
               log->policy == GMCAPI_PVMRL_SCHED_POLICY_OTHER ?
               " [not supported]" : "");
        if (log->policy == GMCAPI_PVMRL_SCHED_POLICY_OTHER) {
                puts(sched_log_separator);
                return 0;
        }
        if (!state.active_vgpu_count) {
                printf("GPU %s has no active VM runlist.\n", bdf);
                puts(sched_log_separator);
                return 0;
        }
        printf("Avg Factor         %u\n", log->avg_factor);
        printf("Time Slice(ns)     %u\n", log->timeslice_ns);
        puts(sched_log_separator);
        printf("%-12s %10s %8s %19s %16s %15s %15s %14s\n",
               "GPU", "SW Runlist", "Weight", "Time", "Cumulative",
               "Prev Timeslice", "Target Time", "Cumulative");
        printf("%-12s %10s %8s %19s %16s %15s %15s %14s\n",
               "BDF", "Id", "(0x)", "Stamp(ns)", "Run Time(ns)",
               "Runtime(ns)", "Slice(ns)", "Preempt(ns)");
        for (i = 0; i < log->count; i++) {
                const struct fwctl_sched_log_entry *entry = &log->entries[i];

                printf("%-12s %10u %8.8x %19" PRIu64 " %16" PRId64
                       " %15u %15u %14" PRIu64 "\n", bdf, entry->swrl_id,
                       entry->weight, (uint64_t)entry->timestamp_ns,
                       (int64_t)entry->time_run_total_ns, entry->time_run_ns,
                       entry->target_timeslice_ns,
                       (uint64_t)entry->cumulative_preemption_ns);
        }
        puts(sched_log_separator);
        return 0;
}

static volatile sig_atomic_t sched_log_stop;

static void stop_sched_log(int signo)
{
        (void)signo;
        sched_log_stop = 1;
}

/* Match -sl's 1,000-entry cycle with ten 100-entry GMCAPI reads and one-second polling.
 * Restore signal handlers so this command does not change its caller's state.
 */
static int get_sched_log(int fd, const char *bdf,
                          const struct pvmrl_get_options *opts)
{
        struct fwctl_sched_log *log;
        struct sigaction action = { .sa_handler = stop_sched_log };
        struct sigaction old_int, old_term;
        int ret = 0;

        log = calloc(1, sizeof(*log));
        if (!log) {
                perror("allocate scheduler log");
                return -1;
        }
        sched_log_stop = 0;
        sigemptyset(&action.sa_mask);
        if (sigaction(SIGINT, &action, &old_int) < 0) {
                perror("install scheduler log SIGINT handler");
                free(log);
                return -1;
        }
        if (sigaction(SIGTERM, &action, &old_term) < 0) {
                perror("install scheduler log SIGTERM handler");
                sigaction(SIGINT, &old_int, NULL);
                free(log);
                return -1;
        }
        do {
                struct timespec delay = { .tv_sec = opts->loop_seconds };
                unsigned int i;

                for (i = 0; i < 10 && !sched_log_stop; i++) {
                        if (print_sched_log_read(fd, bdf, log)) {
                                ret = sched_log_stop ? 0 : -1;
                                goto out;
                        }
                }
                fflush(stdout);
                if (opts->once || sched_log_stop)
                        break;
                while (!sched_log_stop && nanosleep(&delay, &delay) < 0) {
                        if (errno != EINTR) {
                                perror("scheduler log polling delay");
                                ret = -1;
                                goto out;
                        }
                }
        } while (!sched_log_stop);
out:
        sigaction(SIGTERM, &old_term, NULL);
        sigaction(SIGINT, &old_int, NULL);
        free(log);
        return ret;
}

/* Each public command has its own parser entry; only LOG accepts polling. */
enum pvmrl_query { PVMRL_CAPS, PVMRL_STATE, PVMRL_LOG };

static void usage_pvmrl_get(const char *prog, enum pvmrl_query query)
{
        fprintf(stderr,
                "Usage: %s -b <pf-bdf>%s\n\n"
                "  -b, --bdf <bdf>  PF BDF selecting the Nova/fwctl device\n"
                "  -h, --help       show this help\n",
                prog, query == PVMRL_LOG ? " [--once] [-l <seconds>]" : "");
        if (query == PVMRL_LOG)
                fprintf(stderr,
                        "  -l, --loop <sec> polling interval, 1..10 (default 1)\n"
                        "      --once       one cycle of ten consuming 100-entry reads\n");
        fprintf(stderr, "\nEngine is always GR0. BDF selects the endpoint locally.\n");
}

static int cmd_pvmrl_get(const char *prog, int argc, char **argv,
                          enum pvmrl_query query)
{
        static const struct option long_options[] = {
                { "bdf", required_argument, NULL, 'b' },
                { "loop", required_argument, NULL, 'l' },
                { "once", no_argument, NULL, 256 },
                { "help", no_argument, NULL, 'h' },
                { NULL, 0, NULL, 0 },
        };
        struct pvmrl_get_options opts = { .loop_seconds = 1 };
        NvU64 dbdf = 0;
        char bdf[32];
        int opt, got_dbdf = 0, got_loop = 0, fd, ret;

        while ((opt = getopt_long(argc, argv, "b:l:h", long_options, NULL)) != -1) {
                switch (opt) {
                case 'b':
                        if (got_dbdf++)
                                goto duplicate;
                        if (parse_dbdf(optarg, &dbdf)) {
                                fprintf(stderr, "error: invalid -b value '%s'\n", optarg);
                                return EXIT_FAILURE;
                        }
                        break;
                case 'l':
                        if (got_loop++)
                                goto duplicate;
                        if (parse_u32("--loop", optarg, &opts.loop_seconds))
                                return EXIT_FAILURE;
                        if (opts.loop_seconds < 1 || opts.loop_seconds > 10) {
                                fprintf(stderr, "error: --loop must be between 1 and 10 seconds\n");
                                return EXIT_FAILURE;
                        }
                        break;
                case 256:
                        if (opts.once++)
                                goto duplicate;
                        break;
                case 'h':
                        usage_pvmrl_get(prog, query);
                        return EXIT_SUCCESS;
                default:
                        usage_pvmrl_get(prog, query);
                        return EXIT_FAILURE;
                }
        }
        if (reject_extra_args(prog, argc, argv))
                return EXIT_FAILURE;
        if (!got_dbdf) {
                fprintf(stderr, "error: -b <pf-bdf> is required\n\n");
                usage_pvmrl_get(prog, query);
                return EXIT_FAILURE;
        }
        if (query != PVMRL_LOG && (got_loop || opts.once)) {
                fprintf(stderr, "error: --loop and --once require pvmrl-get-sched-log\n");
                return EXIT_FAILURE;
        }
        if (fwctl_pvmrl_check_pf(dbdf) < 0 || check_nvidia_vendor_dbdf(dbdf) < 0)
                return EXIT_FAILURE;
        fd = open_nova_core_fwctl_for_dbdf(dbdf);
        if (fd < 0) {
                fprintf(stderr, "no nova-core fwctl device found\n");
                return EXIT_FAILURE;
        }
        format_dbdf(dbdf, bdf, sizeof(bdf));
        for (char *p = bdf; *p; p++)
                *p = (char)toupper((unsigned char)*p);
        switch (query) {
        case PVMRL_CAPS: ret = get_sched_caps(fd, bdf); break;
        case PVMRL_STATE: ret = get_sched_state(fd, bdf); break;
        default: ret = get_sched_log(fd, bdf, &opts); break;
        }
        close(fd);
        return ret ? EXIT_FAILURE : EXIT_SUCCESS;
duplicate:
        fprintf(stderr, "error: duplicate PVMRL option '%s'\n", argv[optind - 1]);
        return EXIT_FAILURE;
}

int cmd_pvmrl_get_sched_state(const char *prog, int argc, char **argv)
{
        return cmd_pvmrl_get(prog, argc, argv, PVMRL_STATE);
}

int cmd_pvmrl_get_sched_caps(const char *prog, int argc, char **argv)
{
        return cmd_pvmrl_get(prog, argc, argv, PVMRL_CAPS);
}

int cmd_pvmrl_get_sched_log(const char *prog, int argc, char **argv)
{
        return cmd_pvmrl_get(prog, argc, argv, PVMRL_LOG);
}
