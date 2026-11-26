# Raw PVMRL FWCTL input tests

These internal tests construct exactly the bytes submitted to FWCTL:

```text
Nova FWCTL header: command_id U32, reserved U32 (8 bytes)
PVMRL payload:     raw NVKV U64 words, immediately after that header
```

BDF selects the PF endpoint locally. No DBDF, target type, PARAM_ID or
additional wrapper is sent to GSP. The four commands are SET_SCHED_STATE
0x50001, GET_SCHED_STATE 0x50002, GET_SCHED_CAPS 0x50003 and GET_SCHED_LOG
0x50004. All require a GR0 ENGINE_ID word; SET also requires SCHED_POLICY.

## Offline validation

Run these commands from `vgpu-tools/fwctl/`:

```sh
make test
make test-pvmrl-inputs-sanitize
python3 tests/test_pvmrl_inputs.py --list
```

Mocked ioctl tests verify command IDs, raw request bytes, direct GMC policy encoding,
active-vGPU preflight, ARR validation, response decoding, log consumption
capacity, display/polling, allocation errors and malformed replies. The
Python self-tests verify the raw matrix, baseline gates, response checking
and health/log monitor. They do not execute GSP firmware.

## Test files and coverage

| File | Purpose |
|---|---|
| `test_pvmrl_set_sched_state.c` | SET CLI parsing, active-vGPU protection, policy capability bits, ARR validation, NVKV encoding and failure handling. |
| `test_pvmrl_get.c` | GET CAPS/STATE request and response schemas, policy/capability decoding, output and malformed replies. |
| `test_pvmrl_sched_log.c` | LOG decoding and display, up to 100 entries per read, ten reads per cycle, polling, signals and error handling. Verifies LOG precedes STATE, LOG supplies the displayed policy and STATE supplies the active-vGPU count; includes Best Effort fallback and UNKNOWN/OTHER behavior. |
| `test_pvmrl_transport.c` | All four command IDs, raw NVKV framing, input/output buffer validation and response headers/lengths at a mocked ioctl boundary. |
| `test_pvmrl_probe.c` | Raw-probe buffer lengths/capacities, truncated copies, ioctl errors and allocation failures without firmware execution. |
| `test_pvmrl_inputs.py` | Raw negative/boundary input matrix, offline runner self-tests and optional live execution with health/log monitoring and JSON results. |
| `pvmrl_rpc_probe.c` | Utility that submits caller-supplied request bytes through FWCTL, bypassing normal CLI payload validation, and reports errno, response length and response bytes. |
| `.gitignore` | Excludes generated PVMRL test/probe binaries and Python cache files. |

`make test` builds all test executables and runs the mocked C tests plus the
Python self-tests. It also builds the raw probe but does not send live requests.
`make test-pvmrl-inputs` runs the probe unit tests and Python self-tests;
`make test-pvmrl-inputs-sanitize` runs the probe unit tests with ASan/UBSan.
The sanitizer target does not run the entire test suite under sanitizers.

## Optional live validation

Build the raw probe before running the live matrix:

```sh
make tests/pvmrl-rpc-probe
sudo python3 tests/test_pvmrl_inputs.py --run -b 0000:9b:00.0 \
    --report /tmp/pvmrl-input-results.json
```

The running Nova driver and GSP must implement the direct PVMRL ABI.
The runner first verifies known-good STATE and CAPS replies. It sends no
malformed requests if that baseline fails. It never intentionally submits
a valid scheduler SET. `--include-log` adds consuming log queries.

Coverage includes missing/duplicate/unknown/indexed/wrongly typed keys,
GR1 and other unsupported engines, invalid policies and ARR ranges,
truncated/count-overflow NVKV opcodes, obsolete-envelope rejection,
non-word-sized/trailing inputs, alternate valid scalar encodings,
FWCTL header/reserved fields and short userspace output buffers.

After each case it checks GET_STATE, verifies the policy is unchanged,
and checks new syslog watchdog/HALT/fatal events. It stops on an unexpected
result, timeout or health/event failure. The JSON report includes request
bytes, ioctl errno, actual length and health/log evidence.

FWCTL copies only the available userspace buffer prefix and reports the
full response length. Userspace output capacity does not directly control
GSP's fixed response budget. Nonzero GSP status currently maps to EIO;
that alone does not identify the exact error or prove GSP handled the
request. EPERM, ENOTTY and ENODEV stop the run as access/setup failures.

Exit codes: 0 = passed; 1 = unexpected result or health/event failure;
2 = setup/baseline blocked. Offline tests and a finite live matrix cannot
prove firmware crash safety. No automatic reset or VM operation is done.
