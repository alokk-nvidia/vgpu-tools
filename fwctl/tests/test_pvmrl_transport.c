/* SPDX-License-Identifier: MIT */
/* Inspect all four PVMRL commands at a mocked ioctl boundary, without a GPU. */
#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "fwctl.h"
#include "fwctl_common.h"
#include "fwctl_pvmrl.h"
#include "nvkv.h"

#define TEST_FD 12345

static unsigned int calls, tests;
static NvU32 command, words;
static NvU64 request_kv[4];
static int fault;

int __wrap_ioctl(int fd, unsigned long request, ...)
{
        struct fwctl_rpc *rpc;
        struct fwctl_rpc_nova_core *in, *out;
        va_list ap;

        assert(fd == TEST_FD && request == FWCTL_RPC);
        va_start(ap, request);
        rpc = va_arg(ap, struct fwctl_rpc *);
        va_end(ap);
        calls++;
        assert(rpc->size == sizeof(*rpc) && rpc->scope == FWCTL_RPC_CONFIGURATION);
        assert(rpc->in % 16 == 0 && rpc->out % 16 == 0);
        in = (void *)(uintptr_t)rpc->in;
        out = (void *)(uintptr_t)rpc->out;
        assert(in->command_id == command && in->reserved == 0);
        /* These bytes prove there is no DBDF, target type or PARAM_ID envelope. */
        assert(rpc->in_len == sizeof(*in) + words * sizeof(NvU64));
        assert(memcmp(in + 1, request_kv, words * sizeof(NvU64)) == 0);
        if (fault == 1) {
                errno = EIO;
                return -1;
        }
        out->command_id = fault == 2 ? command ^ 1 : command;
        out->reserved = fault == 3;
        rpc->out_len = fault == 4 ? 7 : fault == 5 ? 17 : sizeof(*out);
        return 0;
}

static void send(int valid, const NvU64 *kv, NvU32 count,
                   void *out, size_t out_size, size_t *payload)
{
        unsigned int before = calls;
        assert((fwctl_pvmrl_rpc(TEST_FD, command, kv, count,
                                out, out_size, payload) == 0) == valid);
        if (valid)
                assert(calls == before + 1 && *payload == 0);
        tests++;
}

int main(void)
{
        const NvU32 commands[] = {
                FWCTL_CMD_NOVA_CORE_GMCAPI_PVMRL_SET_SCHED_STATE,
                FWCTL_CMD_NOVA_CORE_GMCAPI_PVMRL_GET_SCHED_STATE,
                FWCTL_CMD_NOVA_CORE_GMCAPI_PVMRL_GET_SCHED_CAPS,
                FWCTL_CMD_NOVA_CORE_GMCAPI_PVMRL_GET_SCHED_LOG,
        };
        _Alignas(16) struct fwctl_rpc_nova_core response;
        size_t payload;
        unsigned int i, n, before;

        _Static_assert(FWCTL_CMD_NOVA_CORE_GMCAPI_PVMRL_SET_SCHED_STATE == 0x50001, "SET ID");
        _Static_assert(FWCTL_CMD_NOVA_CORE_GMCAPI_PVMRL_GET_SCHED_STATE == 0x50002, "STATE ID");
        _Static_assert(FWCTL_CMD_NOVA_CORE_GMCAPI_PVMRL_GET_SCHED_CAPS == 0x50003, "CAPS ID");
        _Static_assert(FWCTL_CMD_NOVA_CORE_GMCAPI_PVMRL_GET_SCHED_LOG == 0x50004, "LOG ID");
        request_kv[0] = NVKV_KEY_IMM32(0, 1, 1);
        request_kv[1] = NVKV_KEY_IMM32(0, 2, GMCAPI_PVMRL_SCHED_POLICY_EQUAL_SHARE);
        request_kv[2] = NVKV_KEY_IMM32(0, 3, 480);
        request_kv[3] = NVKV_KEY_IMM32(0, 4, 33);
        for (i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
                command = commands[i];
                for (n = 1; n <= 4; n++) {
                        words = n;
                        fault = 0;
                        send(1, request_kv, words, &response, sizeof(response), &payload);
                        for (fault = 1; fault <= 5; fault++) {
                                payload = 999;
                                send(0, request_kv, words, &response, sizeof(response), &payload);
                                assert(payload == 0);
                        }
                }
                fault = 0;
                before = calls;
                send(0, NULL, 1, &response, sizeof(response), &payload);
                send(0, request_kv, 0, &response, sizeof(response), &payload);
                send(0, request_kv, 5, &response, sizeof(response), &payload);
                send(0, request_kv, 1, NULL, sizeof(response), &payload);
                send(0, request_kv, 1, &response, 7, &payload);
                send(0, request_kv, 1, &response, 9, &payload);
                send(0, request_kv, 1, &response, sizeof(response), NULL);
                send(0, request_kv, 1, &response, (size_t)UINT32_MAX + 1, &payload);
                assert(calls == before);
        }
        command = 0x50005;
        before = calls;
        send(0, request_kv, 1, &response, sizeof(response), &payload);
        assert(calls == before);
        printf("PASS: %u PVMRL raw-NVKV transport and response-validation cases\n", tests);
        return 0;
}
