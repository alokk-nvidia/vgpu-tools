<!--
SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
SPDX-License-Identifier: MIT

User-facing documentation for the vgpu-mgmt CLI: describes the subcommand
catalog, fwctl device discovery, and the wire-level RPC contract the tool
uses to drive nova-core GMCAPI from userspace.
-->

# fwctl nova-core GMCAPI tools — `vgpu-mgmt`

`vgpu-mgmt` is a single userspace CLI that wraps `fwctl_cmd` RPC opcodes
exposed by the Linux `fwctl` subsystem on top of NVIDIA's nova-core driver.
Each opcode is reached via a subcommand (see [Command catalog](#command-catalog)).

```
vgpu-mgmt <subcommand> [options]
```

GMCAPI subcommands require `-b <bdf>`, open the matching
`/dev/fwctl/fwctlN` character device, validate it is a nova-core endpoint,
and submit commands through `FWCTL_RPC`.

The kernel-side handler routes the request to the GSP-RM firmware over
MCTP/NVDM and returns the raw response.

Subcommand entry points live in their own translation units
(`nv_*.c`, exposing `cmd_*()` functions); device discovery, BDF parsing,
and the shared GSP preflight RPCs live in `fwctl_common.{c,h}`; the
top-level dispatcher lives in `vgpu-mgmt.c`.

## Transport layer (common to every command)

### Device discovery
1. `opendir("/dev/fwctl")`, iterate `fwctlN` entries.

2. `open(path, O_RDWR)` then `ioctl(fd, FWCTL_INFO, &info)` (`fwctl_info` is
   filled with `info.size = sizeof(info)`).

3. Require `info.out_device_type == FWCTL_DEVICE_TYPE_NOVA_CORE` (= 8)
   and match the device's PCI parent in sysfs to the PF selected by `-b`.
   Close nonmatching descriptors and continue.

Commands take `-b <bdf>` and use it to select the matching nova-core
fwctl device. If the BDF is a VF, its `physfn` is used for PF/fwctl matching.

### RPC submission

```c
struct fwctl_rpc rpc = {
    .size    = sizeof(rpc),
    .scope   = FWCTL_RPC_CONFIGURATION,    // every nova-core RPC uses this scope
    .in_len  = in_size,
    .out_len = out_size,
    .in      = (uint64_t)(uintptr_t)in_buf,
    .out     = (uint64_t)(uintptr_t)out_buf,
};
ioctl(fd, FWCTL_RPC, &rpc);
```

Heap-allocated RPC buffers use `posix_memalign` for 16-byte alignment.
The PVMRL commands also use `_Alignas(16)` for stack response buffers.
Request headers and padding are zero-initialised. The buffers are laid out as

```
in_buf  : struct fwctl_rpc_nova_core + command-specific IN payload
out_buf : struct fwctl_rpc_nova_core + command-specific OUT payload
```

### Header (`fwctl_rpc_nova_core`)

Matches `include/uapi/fwctl/nova-core.h` in the kernel uAPI; used for both
the IN and OUT buffers.

| Field        | Set to                          |
|--------------|---------------------------------|
| `command_id` | one of `FWCTL_CMD_NOVA_CORE_*`  |
| `reserved`   | 0                               |

The kernel handler wraps the request in the MCTP/NVDM transport layer
(NVDM type `0x26` = GMCAPI, NV vendor `0x10DE`, MCTP vendor-PCI `0x7E`) on
its own; userspace does not need to populate those fields.

A failing `FWCTL_RPC` ioctl (negative return) signals an error from the
kernel or firmware; tools convert that to `EXIT_FAILURE`. On success the
OUT payload follows the 8-byte header.

### Preflight helpers

Several subcommands run cheap GSP RPCs up-front so an obviously-bad input
fails with a specific message instead of an opaque `EIO` from the real
operation. The helpers live in `fwctl_common.c`:

| Helper | Underlying RPC | Used by |
|--------|----------------|---------|
| `vgpu_type_is_supported(fd, type_id)`   | `QUERY_SUPPORTED_VGPU_TYPES` | `assign`, `query-props` |
| `vgpu_type_is_creatable(fd, type_id)`   | `QUERY_CREATABLE_VGPU_TYPES` | `assign` |
| `vgpu_query_assigned_type(fd, dbdf, *)` | `QUERY_ASSIGNED_VF_VGPU_TYPE` | `assign` (refuses to clobber) |

`supported` is static (metadata uploaded). `creatable` is dynamic and,
in practice, narrower than "types with a free VF": once *any* VF on the
PF is bound, GSP locks the PF's placement plan and `creatable` shrinks
to the subset of supported types compatible with that plan. Examples on
a PF with 10 supported types and 4 VFs:

- 0 VFs bound → `creatable` = all 10 supported types.
- 1 VF bound to type `X` → `creatable` typically narrows to `{X}` (or
  the family of types co-resident with `X`); the other 9 supported
  types are now "supported but not currently creatable."
- vGPU mode off, no metadata, or wrong PCI device ID for the uploaded
  metadata → `creatable` empty even with 0 VFs bound.

Running both preflights lets `assign` give specific messages:
"not in the supported list" (wrong type ID / metadata wasn't loaded for
this PCI device) vs. "not in the creatable list" (valid type but not
co-resident with the active placement plan, or mode/metadata missing
entirely).

---

## Command catalog

### 1. `FWCTL_CMD_NOVA_CORE_GMCAPI_ADD_VGPU_TYPE` — command `0x00020001`
**Subcommand:** `vgpu-mgmt add-type`

| Direction | Layout |
|-----------|--------|
| **IN**    | request header + one GMC add-vGPU-type payload |
| **OUT**   | response header only (no payload) |

The subcommand reads `VGPUMETA` 1.0 files and checks their headers and CRC32.
It selects the group matching the opened device's full PCI selector, including
subsystem IDs, then uploads one opaque vGPU info record per GMC round with the
file's GSP build version. Only the first round sets `discardVgpuTypes`.

A version-1 `vgpu_type` group has a 32-byte header. Offsets are relative to
the start of the group. Header integers use little-endian encoding.

| Byte offset | Size | Field |
|---:|---:|---|
| `0–15` | 16 | Common group header |
| `16–23` | 8 | Vendor, device, subsystem vendor, and subsystem device IDs (2 bytes each) |
| `24` (`0x18`) | 4 | `record_size` in bytes |
| `28` (`0x1c`) | 4 | `record_count` |
| `32` onward | `record_size × record_count` | Contiguous vGPU profile records |

Record `i` starts at `group_start + 32 + i * record_size`.

**CLI:**
```
vgpu-mgmt add-type -b <dbdf> -f <metadata-file> -p <pci_device_id>
```

`-b`, `-f`, and `-p` are required.

**Flow:**
1. Open device.
2. Map the metadata file and validate the VGPUMETA header and CRC32.
3. Validate the file and locate the matching vGPU records before uploading.
4. Build and issue one aligned `FWCTL_RPC` request per vGPU info record.
5. Bail on the first ioctl failure.

### 2. `FWCTL_CMD_NOVA_CORE_GMCAPI_QUERY_SUPPORTED_VGPU_TYPES` — command `0x00020002`
**Subcommand:** `vgpu-mgmt list-supported`

| Direction | Layout |
|-----------|--------|
| **IN**    | request header only (no payload) |
| **OUT**   | response header + `NvU32 typeIds[]` |

The OUT array is sized `QUERY_VGPU_TYPES_MAX = 0x40` slots (= `MAX_VGPU_TYPES_PER_PGPU`).
Trailing zero entries indicate the end of the populated portion.
The tool stops printing at the first `typeId == 0`.

**CLI:** `vgpu-mgmt list-supported -b <dbdf>`

**Flow:**
1. Open device.
2. Allocate OUT buffer of
   `sizeof(*resp_hdr) + QUERY_VGPU_TYPES_MAX * sizeof(NvU32)`.
3. Issue `FWCTL_RPC` with `in_len = sizeof(req_hdr)`,
   `out_len = sizeof(*resp_hdr) + 0x40*4`.
4. On ioctl success, walk the array printing each type ID until a zero
   sentinel is hit.

### 3. `FWCTL_CMD_NOVA_CORE_GMCAPI_QUERY_CREATABLE_VGPU_TYPES` — command `0x00020003`
**Subcommand:** `vgpu-mgmt list-creatable`

Identical wire shape, OUT buffer sizing, and flow as command `0x00020002`.
The filtering performed by the firmware differs. "Supported" returns every
type the GPU can theoretically host; "creatable" returns those that are
*currently compatible with the PF's locked placement plan*. With zero
VFs bound the two lists match; once any VF is bound, the plan locks and
`creatable` narrows to the co-resident family of types. See the
[Preflight helpers](#preflight-helpers) section for examples.

**CLI:** `vgpu-mgmt list-creatable -b <dbdf>`

### 4. `FWCTL_CMD_NOVA_CORE_GMCAPI_ASSIGN_VGPU_TYPE` — command `0x00020004`
**Subcommand:** `vgpu-mgmt assign`

| Direction | Layout |
|-----------|--------|
| **IN**    | request header + `struct GmcapiAssignVgpuTypeInParams` |
| **OUT**   | response header only |

`GmcapiAssignVgpuTypeInParams`:
```c
NvU64 dbdf;          // VF identifier (domain<<32 | bus<<8 | device<<3 | function)
NvU32 vgpuTypeId;    // from QUERY_CREATABLE_VGPU_TYPES
NvU32 swizzId;       // reserved; pass 0 (MIG hook)
NvU16 placementId;   // optional placement hint, 16-bit
```

**CLI:**
```
vgpu-mgmt assign -b <dbdf> -t <type_id> [-s <swizz>] [-p <placement>]
```

`-b` accepts both `dddd:bb:dd.f` and `bb:dd.f` forms (domain defaults to 0)
via `parse_dbdf()` in `fwctl_common.c`.

**Flow:**
1. Parse and validate args (`got_dbdf && got_type` required;
   `placement_id` must fit in 16 bits).
2. Validate `-b` is an NVIDIA VF (`check_nvidia_vendor_dbdf`,
   `check_is_vf_dbdf`).
3. Open device.
4. Preflight chain — bail with a specific error if any fails:
   - `vgpu_type_is_supported(-t)` — rejects unknown type IDs.
   - `vgpu_type_is_creatable(-t)` — rejects supported-but-not-creatable
     types (most commonly: a different vGPU type is already bound to
     a sibling VF and the locked placement plan doesn't permit `-t`;
     also: vGPU mode off, or the metadata uploaded for this PF doesn't
     cover `-t`).
   - `vgpu_query_assigned_type(-b)` — refuses to clobber a VF that
     already has a type bound.
5. Build IN buffer, populate the params struct, zero-fill the rest.
6. Issue `FWCTL_RPC`. On success the firmware now considers the VF
   claimed by that vGPU type until DEASSIGN.

### 5. `FWCTL_CMD_NOVA_CORE_GMCAPI_DEASSIGN_VGPU_TYPE` — command `0x00020005`
**Subcommand:** `vgpu-mgmt deassign`

| Direction | Layout |
|-----------|--------|
| **IN**    | request header + `struct GmcapiDeassignVgpuTypeInParams` (`{ NvU64 dbdf; }`) |
| **OUT**   | response header only |

**CLI:** `vgpu-mgmt deassign -b <dbdf>`

**Flow:** symmetric to ASSIGN but with no type-id needed — the firmware
already tracks which vGPU type currently owns this VF and releases it.

### 6. `FWCTL_CMD_NOVA_CORE_GMCAPI_QUERY_VGPU_PROPERTIES` — command `0x00020006`
**Subcommand:** `vgpu-mgmt query-props`

| Direction | Layout |
|-----------|--------|
| **IN**    | request header + `struct GmcapiQueryVgpuPropertiesInParams` (`{ NvU32 vgpuTypeId; }`) |
| **OUT**   | response header + NVKV-encoded `NvU64[]` stream |

The OUT payload is a self-describing NVKV (key/value) stream.
Worst-case wire size: 39 NvU64 words = 312 bytes
(see `VGPUCONFIG_GMCAPI_QUERY_VGPU_NVKV_MAX_OUT_WORDS`).

**CLI:** `vgpu-mgmt query-props -b <dbdf> -t <type_id>`

**Flow:**
1. Parse `-b` and `-t`.
2. Open device.
3. Preflight: `vgpu_type_is_supported(-t)` — bail with "not in the
   supported list" if the type is unknown to GSP.
4. Allocate OUT buffer sized for the 39-word NVKV upper bound.
5. Build IN buf with `vgpuTypeId`.
6. Issue `FWCTL_RPC`.
7. On success, hand the NVKV stream to `nvkvDecode()` (from `nvkv.{h,c}`)
   with `vgpu_props_key_handler` as the callback. The handler uses
   `NVKV_CASE_VAR` / `NVKV_CASE_STRING8` to populate `nvidia_get_vgpu_properties`.
8. `print_vgpu_type()` walks the populated record. If the decoded
   `vgpuTypeId` is `0` (GSP returned an empty record despite the
   preflight letting the type through), an extra
   `(no properties returned -- GSP does not recognize this type)`
   line is appended.

### 7. `FWCTL_CMD_NOVA_CORE_GMCAPI_QUERY_ASSIGNED_VF_VGPU_TYPE` — command `0x00020007`
**Subcommand:** `vgpu-mgmt query-vf`

| Direction | Layout |
|-----------|--------|
| **IN**    | request header + `struct GmcapiQueryAssignedVfVgpuTypeInParams` (`{ NvU64 dbdf; }`) |
| **OUT**   | response header + `struct GmcapiQueryAssignedVfVgpuTypeOutParams` |

`GmcapiQueryAssignedVfVgpuTypeOutParams`:
```c
NvU32 vgpuTypeId;    // 0 if no vGPU type is assigned to this VF
NvU32 swizzId;       // reserved
NvU16 placementId;   // reserved
```

**CLI:** `vgpu-mgmt query-vf -b <dbdf>`

**Flow:**
1. Parse `-b`.
2. Open device.
3. Build IN buf with `dbdf`; build OUT buf sized for the OUT struct.
4. Issue `FWCTL_RPC`.
5. Cast `out_buf + sizeof(*resp_hdr)` to the OUT params and print
   `vgpuTypeId`. A returned `0` is printed as `(VF is unassigned)`
   on the line below.

### 8. `vgpu-mgmt query-vgpu-mode` / `set-vgpu-mode`

These two subcommands are *not* GMCAPI RPCs. They poke the FSP PRC
knob directly via an `mmap` of the PF's BAR0 (so they require a PF
dbdf, not a VF). Wiring:

| Subcommand | Action |
|------------|--------|
| `query-vgpu-mode -b <pf-dbdf>` | reads the current vGPU-mode PRC knob |
| `set-vgpu-mode   -b <pf-dbdf> -m <mode>` | writes a new value to the same knob |

The PF gate (`check_is_pf_dbdf`) is required because only the PF
exposes the FSP mailbox in BAR0; running these against a VF reads
invalid registers (typically faults).

---

### 9–12. PF PVMRL scheduler commands

| CLI command | GMCAPI command | ID |
|---|---|---|
| `pvmrl-set-sched-state` | `PVMRL_SET_SCHED_STATE` | `0x00050001` |
| `pvmrl-get-sched-state` | `PVMRL_GET_SCHED_STATE` | `0x00050002` |
| `pvmrl-get-sched-caps` | `PVMRL_GET_SCHED_CAPS` | `0x00050003` |
| `pvmrl-get-sched-log` | `PVMRL_GET_SCHED_LOG` | `0x00050004` |

These commands operate on a physical GPU in vGPU-host mode. The required
`-b` / `--bdf` selects that PF's Nova FWCTL endpoint in userspace; a VF BDF
is rejected. GSP obtains the PF from its request context. Every request is
exactly the standard eight-byte `fwctl_rpc_nova_core` header followed by
raw NVKV words. There is no BDF, target type, parameter ID or additional
scheduler header in the payload. The old `set-params` and `get-params`
commands and their `-P` selector have been removed.

All operations use engine GR0 (`ENGINE_ID = 1`) with an index-zero scalar
U32 NVKV key. Engine selection is not a CLI option. GET requests contain
only that word: eight payload bytes, sixteen bytes including the FWCTL
header. SET requires ENGINE_ID and SCHED_POLICY and can add two ARR keys.
Keys and reply layouts are defined in `include/gmcapi_pvmrl.h`.

#### Set scheduler state

```sh
./vgpu-mgmt pvmrl-set-sched-state -b 0000:9b:00.0 -p 1
./vgpu-mgmt pvmrl-set-sched-state -b 0000:9b:00.0 -p 2 -asf 480 -aavg 33
./vgpu-mgmt pvmrl-set-sched-state -b 0000:9b:00.0 -p 3
```

| Option | Meaning |
|---|---|
| `-b`, `--bdf` | Required PF BDF selecting the FWCTL device |
| `-p`, `--policy` | Required: 1 = Best Effort, 2 = Equal Share, 3 = Fixed Share |
| `-asf`, `--arr-frequency` | Optional ARR frequency in Hz; zero/omitted uses defaults |
| `-aavg`, `--arr-avg-factor` | Optional averaging factor; zero/omitted uses defaults |
| `-h`, `--help` | Show command help |

CLI policy values 1/2/3 are the GMC-defined Best Effort, Equal Share and
Fixed Share values and are encoded directly in the NVKV request. UNKNOWN (0)
and OTHER (4) are output-only and cannot be selected by SET. UNKNOWN reports
an unrecognized/unavailable policy; OTHER reports a known internal policy
outside the three configurable vGPU policies. FWCTL uses only the shared GMC
policy, ARR mode and engine definitions; GSP translates them to its internal
scheduler values.
Use matching FWCTL and GSP firmware builds with these policy assignments.
GR0 is encoded as `NVGMC_ENGINE_ID_DEF(GR, 0)` from
`include/gmcapi_engine_types.h`.

ARR options are accepted only with Equal Share or Fixed Share,
including when their explicit value is zero. Nonzero values are checked
against the GPU's SCHED_CAPS limits (currently 63–960 Hz and average 1–60).

After syntax and policy validation, the tool queries PVMRL_GET_SCHED_STATE.
An active vGPU blocks the update before ARR compatibility validation. If
there are no active vGPUs, PVMRL_GET_SCHED_CAPS validates the requested
policy and ARR limits before PVMRL_SET_SCHED_STATE is submitted. GSP also
checks state-change permission, including races with vGPU activation.

Successful output is `PVMRL_SET_SCHED_STATE: OK`. The SET reply has no
payload; query state to inspect effective settings. Failures return a
nonzero exit status and a diagnostic.

#### Get scheduler state

```sh
./vgpu-mgmt pvmrl-get-sched-state -b 0000:9b:00.0
```

The five-word / 40-byte reply reports the scheduler policy, ARR mode,
ARR average, target timeslice and active-vGPU count. Display follows
`nvidia-smi vgpu -ss`: active count and policy are always printed; average
and timeslice are printed for an active Equal Share or Fixed Share runlist.
No scheduling-frequency field is returned by this command.

```text
GPU 0000:9B:00.0
    Active vGPUs                    : 1
    Scheduler Policy                : Equal Share
    Average Factor                  : 33
    Time Slice(ns)                  : 2083333
```

#### Get scheduler capabilities

```sh
./vgpu-mgmt pvmrl-get-sched-caps -b 0000:9b:00.0
```

The seven-word / 56-byte reply supplies a capability bitmask for supported
policies and ARR support, plus numeric limits. The bitmask uses bit 0 for
ARR, bit 1 for Best Effort, bit 2 for Equal Share, and bit 3 for Fixed Share.
Numeric limits cover minimum/maximum timeslice, scheduling frequency, and
ARR averaging factor. Use matching FWCTL and GSP builds for this CAPS layout.
Unknown capability flag bits are ignored. The tool prints these capabilities
like `nvidia-smi vgpu -sc`.
CAPS and STATE print once and exit; they do not accept polling options.

#### Get scheduler log

```sh
./vgpu-mgmt pvmrl-get-sched-log -b 0000:9b:00.0
./vgpu-mgmt pvmrl-get-sched-log -b 0000:9b:00.0 --once
./vgpu-mgmt pvmrl-get-sched-log -b 0000:9b:00.0 -l 2
```

The log display follows `nvidia-smi vgpu -sl`. Each polling cycle makes ten
consuming reads of at most 100 records, for up to 1,000 entries per cycle.
It polls every second until interrupted; `-l` / `--loop` accepts 1–10 seconds,
and `--once` exits after one cycle. Log reads share the circular buffer with
other consumers, including production RM/NVML, whose per-call limit remains
200 entries. A read removes only the records it returns.

Each attempt sends GET_SCHED_LOG first. After a successful read, GET_SCHED_STATE
supplies the active-vGPU count; the displayed scheduler policy comes exclusively
from the LOG response. A different policy in STATE does not override it.
UNKNOWN displays returned entries only when the active-vGPU count is nonzero.
OTHER prints `Scheduler Policy   Other [not supported]` without ARR fields or
entry rows, regardless of the active-vGPU count.

If GET_SCHED_LOG fails with `EIO` or `EOPNOTSUPP`, the tool queries
STATE as a fallback. A confirmed Best Effort policy prints the unsupported-log
notice. Other ioctl failures, allocation failures and malformed replies remain
errors. Records already consumed by a successful LOG read are not restored if
the subsequent STATE query fails.

For Equal Share, Fixed Share and UNKNOWN, an inactive GPU still consumes
retained history and prints `GPU <BDF> has no active VM runlist.` without rows.
An empty log is successful with count zero. Displayed entries include software
runlist ID, weight, timestamp, cumulative runtime, previous-timeslice runtime,
target timeslice and cumulative preemption time; times are nanoseconds.

Each reply contains six metadata NVKV words plus seventeen words per entry,
including eight U64 diagnostic counters. The tool reserves 13,648 payload
bytes (13,656 with the FWCTL header) for the maximum 100-entry response,
within Nova's existing 16 KiB limit, and decodes only the actual returned
length. An empty reply contains 48 payload bytes. Malformed, duplicate,
missing, wrongly typed, truncated or mismatched responses fail decoding.

The running Nova driver must permit all four command IDs with the
configuration scope, and GSP firmware must implement this PVMRL ABI. These
IDs reuse the former parameter-command range with a different payload
format; update firmware and userspace together. Nova currently maps a
nonzero GSP status to `EIO`, so FWCTL cannot display the exact RM status.

---

## Build / run

```sh
cd vgpu-tools/fwctl
make                                    # builds the single vgpu-mgmt binary
./vgpu-mgmt                             # top-level usage / subcommand list
./vgpu-mgmt list-supported -b 0000:9b:00.0
./vgpu-mgmt query-props -b 0000:9b:00.0 -t 1
./vgpu-mgmt assign -h                   # subcommand-specific help
./vgpu-mgmt pvmrl-set-sched-state -h
./vgpu-mgmt pvmrl-get-sched-caps -h
```

`make clean` removes the `vgpu-mgmt` and test binaries. The Makefile is a one-shot
build: every `.c` is recompiled and linked in a single `gcc` invocation,
so no intermediate `.o` or `.d` files are produced.

## Files

| Area                  | Files |
|-----------------------|-------|
| Transport / wire      | `fwctl.h` (Linux UAPI, ioctls), `nvrm.h` (`fwctl_rpc_nova_core` header, opcodes) |
| GMCAPI types          | `nv_vgpu.h` (vGPU params/NVKV keys), `gmcapi_pvmrl.h` (PF PVMRL scheduler NVKV keys and schemas), and `gmcapi_engine_types.h` (stable GMC engine IDs); headers are under `include/` |
| vGPU metadata        | `vgpumeta.c`, `include/vgpumeta.h` (VGPUMETA 1.0 reader used by `add-type`) |
| NVKV (libraries fork) | `nvkv.h`, `nvkv.c`, `nvkv_stub_defs.h` (userspace stubs for kernel `portMem*`/`REF_*`/`NV_*` machinery) |
| Dispatcher            | `vgpu-mgmt.c` (top-level `main`, subcommand table) |
| Shared helpers        | `fwctl_common.{c,h}` — device discovery (`open_nova_core_fwctl_for_dbdf`), BDF parsing (`parse_dbdf`), PF/VF + vendor gates (`check_*_dbdf`), GSP preflights (`vgpu_query_assigned_type`, `vgpu_type_is_supported`, `vgpu_type_is_creatable`), `QUERY_VGPU_TYPES_MAX`, and the `cmd_*` declarations |
| PVMRL helpers | `nv_pvmrl.c`, `include/fwctl_pvmrl.h` — raw NVKV RPC submission, scheduler CAPS/STATE/LOG decoding and policy names |
| PVMRL subcommands | `nv_pvmrl_set_sched_state.c`, `nv_pvmrl_get.c` — SET validation/encoding and GET display/polling |
| Subcommand sources    | one `nv_*.c` per opcode, each exporting a `cmd_*` entry point |
| FSP PRC subcommands   | `nv_query_vgpu_mode.c`, `nv_set_vgpu_mode.c`, `prc_knob.{c,h}` — direct BAR0 mailbox path, not an RPC |
