/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
 * SPDX-License-Identifier: MIT
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */

#ifndef GMCAPI_PVMRL_H
#define GMCAPI_PVMRL_H

#include "gmcapi_engine_types.h"

/*
 * PF-only PVMRL scheduler management commands:
 *   GMCAPI_CMD_PVMRL_SET_SCHED_STATE  0x00050001
 *   GMCAPI_CMD_PVMRL_GET_SCHED_STATE  0x00050002
 *   GMCAPI_CMD_PVMRL_GET_SCHED_CAPS   0x00050003
 *   GMCAPI_CMD_PVMRL_GET_SCHED_LOG    0x00050004
 *
 * The transport endpoint selects the PF; the payload carries no BDF,
 * target type or parameter-ID envelope. The PF must have SR-IOV and
 * GSP-plugin offload enabled, with MIG disabled. All four commands currently
 * support non-MIG pGPUs only and carry no GPU-instance selector. Inputs and
 * GET outputs are NVKV streams whose byte counts must be multiples of
 * sizeof(NvU64).
 *
 * Every request requires one scalar U32 ENGINE_ID at index zero, encoded
 * using gmcapi_engine_types.h. Currently only NVGMC_ENGINE_ID_DEF(GR, 0)
 * (GR0) is supported. GET accepts only ENGINE_ID; SET accepts the fields
 * described below. Invalid types, nonzero indices, duplicate or unknown
 * keys, output-only input keys and missing required keys are rejected.
 *
 * SET returns status with no output payload. A successful GET reports the
 * actual encoded output byte count, which can be less than its capacity.
 * Constants below identify NVKV keys; policy values and feature-bit masks
 * have separate GMC definitions. All wire values and layouts are owned by
 * GMC, independently of the implementation's scheduler representation.
 */

/*
 * Stable scheduler policy values used by SET and STATE/LOG responses. These
 * numbers must not change when the implementation's scheduler enums change;
 * GSP translates at the implementation boundary. Policy fields carry U32
 * NVKV values rather than native C enum objects. CAPS uses separate capability
 * bits to advertise the configurable policies.
 *
 * SET accepts only BEST_EFFORT, EQUAL_SHARE and FIXED_SHARE, using values
 * 1 through 3. UNKNOWN (0) and OTHER (4) are output-only. UNKNOWN means the
 * internal policy is unrecognized or unavailable; OTHER represents a known
 * internal policy outside the three configurable vGPU policies, such as a
 * default, WDDM-compatible or channel-interleaved scheduler policy. Neither
 * requests a default policy when supplied to SET. Policy values outside this
 * enum are not encoded in replies.
 */
enum NV_ABI_STABLE GMCAPI_PVMRL_SCHED_POLICY
{
    GMCAPI_PVMRL_SCHED_POLICY_UNKNOWN     = 0,
    GMCAPI_PVMRL_SCHED_POLICY_BEST_EFFORT = 1,
    GMCAPI_PVMRL_SCHED_POLICY_EQUAL_SHARE = 2,
    GMCAPI_PVMRL_SCHED_POLICY_FIXED_SHARE = 3,
    GMCAPI_PVMRL_SCHED_POLICY_OTHER       = 4,
};

/*
 * Stable U32 values for the ARR_ENABLED field in STATE and LOG responses.
 * DEFAULT means no explicit ARR mode applies, including Best Effort;
 * DISABLED and ENABLED report the explicit ARR mode. This field is an enum,
 * distinct from the SCHED_CAPS FLAGS bitmask below.
 */
enum NV_ABI_STABLE GMCAPI_PVMRL_ARR_MODE
{
    GMCAPI_PVMRL_ARR_MODE_DEFAULT  = 0,
    GMCAPI_PVMRL_ARR_MODE_DISABLED = 1,
    GMCAPI_PVMRL_ARR_MODE_ENABLED  = 2,
};

/*
 * Stable capability bits for the U32 SCHED_CAPS FLAGS field. Bit 0 advertises
 * ARR support; bits 1 through 3 advertise configurable scheduler policies.
 * All remaining bits are unassigned. NONE sets no bits.
 * Producers leave unassigned bits clear; consumers ignore unknown bits and
 * test each capability with its mask. Policy capability masks are independent
 * of GMCAPI_PVMRL_SCHED_POLICY values used by STATE and LOG. Numeric limits
 * remain separate U32 fields.
 */
enum NV_ABI_STABLE GMCAPI_PVMRL_SCHED_CAP_FLAGS
{
    GMCAPI_PVMRL_SCHED_CAP_NONE                  = 0x00000000U,
    GMCAPI_PVMRL_SCHED_CAP_ARR_SUPPORTED         = 0x00000001U,
    GMCAPI_PVMRL_SCHED_CAP_BEST_EFFORT_SUPPORTED = 0x00000002U,
    GMCAPI_PVMRL_SCHED_CAP_EQUAL_SHARE_SUPPORTED = 0x00000004U,
    GMCAPI_PVMRL_SCHED_CAP_FIXED_SHARE_SUPPORTED = 0x00000008U,
};

/*
 * SCHED_STATE fields are scalar U32 NVKV values at index zero. Key numbers
 * are shared between SET and GET; the accepted input fields differ.
 *
 * SET requires ENGINE_ID and SCHED_POLICY. FREQUENCY_FOR_ARR and
 * AVG_FACTOR_FOR_ARR are optional; omitted or zero values select scheduler
 * defaults. These optional keys are accepted only with EQUAL_SHARE or
 * FIXED_SHARE, including when their values are zero. Nonzero values must
 * satisfy the applicable SCHED_CAPS frequency/average limits. Frequency is
 * Hz and averaging factor is dimensionless. SET requires permission to
 * change scheduler state and returns no payload.
 *
 * GET requires only ENGINE_ID. Its response contains SCHED_POLICY,
 * ARR_ENABLED, TARGET_TIMESLICE_NS, AVG_FACTOR_FOR_ARR and ACTIVE_VGPU_COUNT.
 * SCHED_POLICY uses GMCAPI_PVMRL_SCHED_POLICY; ARR_ENABLED uses
 * GMCAPI_PVMRL_ARR_MODE. TARGET_TIMESLICE_NS is nanoseconds. Best Effort
 * returns DEFAULT with zero timeslice/average; timeslice/average are also
 * zero when no vGPUs are active. ACTIVE_VGPU_COUNT reports the active count
 * for the selected PF, including under Best Effort. GET returns exactly
 * five NVKV words (40 bytes); reserve at least that output capacity.
 * FREQUENCY_FOR_ARR is not returned by GET. ARR_ENABLED, TARGET_TIMESLICE_NS
 * and ACTIVE_VGPU_COUNT are response-only fields.
 */
#define NVGMC_PVMRL_SCHED_STATE_ENGINE_ID            0x0001
#define NVGMC_PVMRL_SCHED_STATE_SCHED_POLICY         0x0002
#define NVGMC_PVMRL_SCHED_STATE_FREQUENCY_FOR_ARR    0x0003
#define NVGMC_PVMRL_SCHED_STATE_AVG_FACTOR_FOR_ARR   0x0004
#define NVGMC_PVMRL_SCHED_STATE_ARR_ENABLED          0x0005
#define NVGMC_PVMRL_SCHED_STATE_TARGET_TIMESLICE_NS  0x0006
#define NVGMC_PVMRL_SCHED_STATE_ACTIVE_VGPU_COUNT    0x0007

#define NVGMC_PVMRL_SCHED_STATE_RESPONSE_KV_COUNT     5U

/*
 * SCHED_CAPS requires only ENGINE_ID, a scalar U32 at index zero using the
 * GMC engine encoding. All other CAPS keys below are response-only;
 * ENGINE_ID itself is not returned in the CAPS response.
 *
 * All response fields are scalar U32 values at index zero. FLAGS combines
 * GMCAPI_PVMRL_SCHED_CAP_FLAGS bits to report supported policies and ARR
 * support. An unset assigned bit means that capability is unsupported.
 * These flags describe support independently of the current policy or ARR
 * mode. Future capability bits can share this field without adding a new
 * NVKV key per boolean. Key 0x0002 is reserved and must not be reused.
 *
 * MIN/MAX_TIMESLICE_NS are nanoseconds, MIN/MAX_FREQUENCY_FOR_ARR are Hz,
 * and MIN/MAX_AVG_FACTOR_FOR_ARR are dimensionless. Bounds are inclusive;
 * ARR frequency/average limits apply when ARR_SUPPORTED is set. Limit
 * fields carry their numeric values rather than feature-bit masks.
 *
 * These fields describe supported capabilities rather than current state.
 * The response uses seven NVKV words (56 bytes): FLAGS and six numeric
 * limit fields. Reserve at least that output capacity.
 */
#define NVGMC_PVMRL_SCHED_CAPS_ENGINE_ID              NVGMC_PVMRL_SCHED_STATE_ENGINE_ID
#define NVGMC_PVMRL_SCHED_CAPS_FLAGS                  0x0003
#define NVGMC_PVMRL_SCHED_CAPS_MAX_TIMESLICE_NS       0x0004
#define NVGMC_PVMRL_SCHED_CAPS_MIN_TIMESLICE_NS       0x0005
#define NVGMC_PVMRL_SCHED_CAPS_MAX_FREQUENCY_FOR_ARR  0x0006
#define NVGMC_PVMRL_SCHED_CAPS_MIN_FREQUENCY_FOR_ARR  0x0007
#define NVGMC_PVMRL_SCHED_CAPS_MAX_AVG_FACTOR_FOR_ARR 0x0008
#define NVGMC_PVMRL_SCHED_CAPS_MIN_AVG_FACTOR_FOR_ARR 0x0009

#define NVGMC_PVMRL_SCHED_CAPS_RESPONSE_KV_COUNT       7U

/*
 * SCHED_LOG requires only ENGINE_ID, a scalar U32 at index zero using the
 * GMC engine encoding. Other LOG keys below are response-only. Best Effort
 * has no scheduler log. A successful read consumes up to
 * NVGMC_PVMRL_SCHED_LOG_MAX_ENTRIES oldest unread records from the shared
 * scheduler circular buffer. Empty reads succeed with COUNT == 0.
 *
 * ENGINE_ID, COUNT, SCHED_POLICY, ARR_ENABLED, AVG_FACTOR_FOR_ARR and
 * TARGET_TIMESLICE_NS are scalar U32 metadata at index zero. ENGINE_ID
 * echoes the requested GMC engine ID; SCHED_POLICY uses
 * GMCAPI_PVMRL_SCHED_POLICY and ARR_ENABLED uses GMCAPI_PVMRL_ARR_MODE.
 * All times are nanoseconds and averaging factor is dimensionless.
 *
 * Entries use their zero-based record number as the NVKV index. TIMESTAMP_NS,
 * TIME_RUN_TOTAL_NS, CUMULATIVE_PREEMPTION_TIME_NS and CUMULATIVE_IDLE_TIME_NS
 * are consecutive U64 values. TIME_RUN_TOTAL_NS carries a signed 64-bit
 * two's-complement relative runtime; the other times are unsigned. TIME_RUN_NS,
 * SWRL_ID, TARGET_TIME_SLICE_NS and WEIGHT are consecutive U32 values. WEIGHT
 * and the eight U64 COUNTERS are opaque diagnostic values for display.
 *
 * Each record uses five words for the four U64 fields, three words for
 * the four U32 fields and nine words for the eight-counter U64 array.
 * Six metadata words plus seventeen words per record occupy at most
 * NVGMC_PVMRL_SCHED_LOG_MAX_RESPONSE_SIZE bytes: 13648 bytes for 100 records.
 * Reserve that full capacity even for an empty read, before records can be
 * consumed. The actual response is (6 + 17 * COUNT) * sizeof(NvU64) bytes;
 * COUNT == 0 returns only the six metadata words (48 bytes).
 */
#define NVGMC_PVMRL_SCHED_LOG_ENGINE_ID                      NVGMC_PVMRL_SCHED_STATE_ENGINE_ID
#define NVGMC_PVMRL_SCHED_LOG_COUNT                          0x0002
#define NVGMC_PVMRL_SCHED_LOG_SCHED_POLICY                   0x0003
#define NVGMC_PVMRL_SCHED_LOG_ARR_ENABLED                    0x0004
#define NVGMC_PVMRL_SCHED_LOG_AVG_FACTOR_FOR_ARR             0x0005
#define NVGMC_PVMRL_SCHED_LOG_TARGET_TIMESLICE_NS            0x0006
#define NVGMC_PVMRL_SCHED_LOG_TIMESTAMP_NS                   0x0010
#define NVGMC_PVMRL_SCHED_LOG_TIME_RUN_TOTAL_NS              0x0011
#define NVGMC_PVMRL_SCHED_LOG_CUMULATIVE_PREEMPTION_TIME_NS  0x0012
#define NVGMC_PVMRL_SCHED_LOG_CUMULATIVE_IDLE_TIME_NS        0x0013
#define NVGMC_PVMRL_SCHED_LOG_TIME_RUN_NS                    0x0014
#define NVGMC_PVMRL_SCHED_LOG_SWRL_ID                        0x0015
#define NVGMC_PVMRL_SCHED_LOG_TARGET_TIME_SLICE_NS           0x0016
#define NVGMC_PVMRL_SCHED_LOG_WEIGHT                         0x0017
#define NVGMC_PVMRL_SCHED_LOG_COUNTERS                       0x0018
#define NVGMC_PVMRL_SCHED_LOG_MAX_ENTRIES                    100U
#define NVGMC_PVMRL_SCHED_LOG_COUNTER_COUNT                  8U
#define NVGMC_PVMRL_SCHED_LOG_HEADER_KV_COUNT                6U
#define NVGMC_PVMRL_SCHED_LOG_ENTRY_KV_COUNT \
    (5U + 3U + 1U + NVGMC_PVMRL_SCHED_LOG_COUNTER_COUNT)
#define NVGMC_PVMRL_SCHED_LOG_MAX_RESPONSE_SIZE \
    ((NVGMC_PVMRL_SCHED_LOG_HEADER_KV_COUNT + \
      NVGMC_PVMRL_SCHED_LOG_MAX_ENTRIES * \
      NVGMC_PVMRL_SCHED_LOG_ENTRY_KV_COUNT) * sizeof(NvU64))

#endif /* GMCAPI_PVMRL_H */
