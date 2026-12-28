# TrafficMonitorSensors helper

Native helper for isolated, demand-driven collection. The host owns the
sampling schedule and metric subscriptions. The helper owns one collection thread and one
blocking input thread; an idle helper waits for input, parent exit, or its idle deadline.

## Safety and providers

- Default sources: PDH, Win32 memory APIs, CPU powrprof, and read-only registry/PnP
  configuration. Unrequested PDH groups close immediately. Failed groups retry no more
  frequently than once per five seconds; first rate queries use one shared 220 ms warm-up.
- No NVML, NVAPI, DXGI/D3D device creation, LHM, PawnIO, kernel/MSR access, driver installation,
  process launch other than this helper, or automatic elevation is performed by collectors.
- `--hwinfo-shared-memory` is a separate, default-off opt-in. It reads an EXISTING local
  HWiNFO mapping only for requested CPU/GPU or drive temperatures and power metrics. It never
  starts, configures, installs, or enables shared memory in HWiNFO.
- These API choices do not prove hardware power-state behavior. AC/DC/S0 and independent
  observation of dGPU sleep/wake/return-to-sleep remain real-hardware acceptance work.

## Build and validation

Requires VS 2022 C++ Build Tools/v143 and a Windows SDK. No MFC/ATL is needed for the helper.

```powershell
pwsh -NoProfile -File TrafficMonitor/Sensors/build_helper.ps1
pwsh -NoProfile -File tests/sensors/run_native_validation.ps1
```

The helper is built under `Bin/x64/Release/`. Deploy it beside `TrafficMonitor.exe`.
The validation wrapper uses its own absolute TEMP/TMP under the output directory and saves
build/test logs. It uses embedded compiler debug information to avoid PDB-server conflicts.
It runs JSON, client crash/timeout/recovery, real helper service with synthetic collectors,
HWiNFO synthetic mapping, GPU aggregation, deterministic PDH status/disk identity, real PDH
lifecycle, and CPU/memory-only helper smoke tests. No real GPU query is part of this suite.
A restricted-token PDH failure must be reported as an environment failure, not silently skipped.

## CLI and protocol

```text
TrafficMonitorSensors.exe --list
TrafficMonitorSensors.exe --once --queries memory.used_percent
TrafficMonitorSensors.exe [--parent-pid PID] [--idle-timeout-ms N]
                           [--request-timeout-ms N] [--queries a,b]
                           [--hwinfo-shared-memory]
```

`--once` without `--queries` returns the catalog with unrestricted GPU load and VRAM rows
marked `query_not_allowed`. Use an explicit list only if all-adapter access is intended.
The HWiNFO source requires its own flag. `--queries` is an allowlist in serve mode.
`--request-timeout-ms` is 100..30000
(default 3000); `--idle-timeout-ms 0` disables idle exit (client default 60000).

Stdin/stdout use JSON lines, protocol version 1:

```json
{"id":1,"queries":["cpu.load_percent","memory.used_mb"],"timeout_ms":3000}
{"id":2,"cmd":"shutdown"}
```

Responses retain `id`, `status`, `ok`, `timestamp`, and `results`. Each result retains
`metric`, `valid`, `value`, `unit`, `provider`, `status`, `reason`, and `timestamp`.
Only `valid=true` is numeric data. Invalid data must never display as zero. An HWiNFO item
can have `status="stale"`; unavailable items explain missing data or permissions.
Unknown queries and allowlist denials return per-item errors without failing other metrics.
Request lines and buffered input are bounded. Stdout is protocol only; stderr is diagnostic.
Exit codes: 0 EOF/shutdown/parent exit/idle exit, 2 bad arguments, 3 collection timeout.

The persistent collection worker owns jobs/results on the heap. Timeout waits use a condition
variable, not millisecond polling. A timed-out helper emits its response and exits immediately;
no detached collector can access a vanished stack frame. Blocking pipe input is signalled by
an event and shutdown cancellation has a bounded fallback to helper-process exit.

## Metric semantics

The legacy `_mb` names are retained for compatibility. Their unit is now explicitly `MiB`
(1,048,576 bytes), including RAM metrics.

| Metrics | Source and scope |
|---|---|
| `cpu.load_percent` | PDH total processor utility, fallback processor time |
| `cpu.frequency_mhz` | PDH processor performance multiplied by powrprof nominal maximum |
| `gpu.active_load_percent` | Protected mode. AC only, one present PCI display adapter in reported D0 driving a physical output. Engine counters are filtered by its active adapter LUID. No VRAM or vendor API access. |
| `gpu.load_percent` | Explicit all-adapter query. Process samples add only when adapter LUID, physical GPU and engine index match. |
| `gpu.vram_used_mb` | Sum of dedicated usage once per physical PDH adapter; `_Total` is excluded from double counting |
| `gpu.vram_total_mb` | Sum of dedicated capacity for present physical PnP display devnodes, from their own installed driver registry keys; old orphan class keys are excluded |
| `memory.used_percent/used_mb/total_mb/committed_mb` | Win32 physical/committed memory |
| `disk.usage_percent/read_bytes_per_sec/write_bytes_per_sec` | PDH PhysicalDisk(_Total) |
| `thermal.acpi_zone_max_c` | Hottest PDH ACPI thermal zone, not CPU package temperature |
| `cpu.temperature_c` | Hottest explicitly published HWiNFO CPU package/Tctl/die-average value, opt-in only |
| `cpu.power_w` | Sum of explicitly published HWiNFO CPU package power, opt-in only |
| `gpu.temperature_c` | Hottest explicitly published HWiNFO GPU core temperature, opt-in only |
| `gpu.power_w` | Sum of explicitly published HWiNFO whole-board power, opt-in only; ASIC-only readings are excluded |
| `disk.temperature_c` | Highest shared drive temperature, opt-in only. No direct SMART queries |

GPU totals are whole-machine figures, not the capacity of a selected GPU. If any present
physical display device lacks a valid capacity, the total is unavailable rather than a partial
sum presented as complete. Capacity registry enumeration is cached for 30 seconds and resets
on `ReleaseAll`. GPU engine usage is not a sum across GPUs or across multiple same-type engines.
HWiNFO scope is the set of published package/board readings; it does not assert that every
physical device publishes a sensor. Valid HWiNFO results retain this scope in `reason`.

## HWiNFO passive shared memory

The independent reader supports public SM2 layout versions 1/2 and revisions 0/1, including
the version-2 element strides. It follows declared section offsets and validates signature,
version/revision, sizes/counts, bounded/non-overlapping ranges, strings, sensor indices, finite
values, expected units, and conservative plausible temperature/power ranges. Unsupported or
ambiguous data is unavailable. It opens `Global\HWiNFO_SENS_SM2` with `FILE_MAP_READ` and uses
the existing `Global\HWiNFO_SM2_MUTEX` only to copy a consistent bounded snapshot (20 ms wait).
No mapping/mutex is created by production code. Current-token permission failures are reported;
there is no elevated retry.

The public format has a GLOBAL publisher `poll_time`, not a timestamp/validity bit for each
reading. The reader rejects old/future timestamps (age allowance is 5..15 seconds based on the
published polling interval) and preserves the original publisher timestamp. It cannot prove
that an individual finite reading changed during the latest poll. It is monitoring data, not
a thermal safety interlock. Sensor labels outside the conservative canonical set are unavailable.

Official sources checked for this implementation:

- [Public client access since HWiNFO 7](https://www.hwinfo.com/forum/threads/shared-memory-support.18/)
- [SM2 layout and revision](https://www.hwinfo.com/forum/threads/shared-memory-interface-v2.1032/)
- [Version-2 UTF-8 extension](https://www.hwinfo.com/forum/threads/shared-memory-interface-v2-extension-to-support-utf-8-strings.8462/)
- [HWiNFO editions and shared-memory runtime limit](https://www.hwinfo.com/licenses/)

No HWiNFO binary, SDK, or vendor source is bundled. Users supply their own already-running,
appropriately licensed HWiNFO and enable publishing themselves. The non-Pro 64-bit edition's
shared memory has a 12-hour runtime limit; the reader neither bypasses it nor re-enables it.
Actual HWiNFO publication/permission/version behavior has not been tested on this machine;
normal/error/stale paths are verified with isolated synthetic mappings.

## Host integration

Include `SensorWorkerClient.h`/`.cpp` without MFC precompiled headers. Before `Start` configure
`SetHwinfoSharedMemoryEnabled(bool)` (default false), query allowlist, timeouts, and backoff.
Changing a helper argument while running requires Stop/Start; `Start` is otherwise idempotent.

On the owner's scheduled sampling tick, request only subscribed metrics when no request is
pending; drain ready responses with `Poll`. The 100 ms taskbar paint timer is not a sampling
schedule. Metric values carry original provider timestamps. The client reader parses stdout
on its own thread. Unexpected exit fails pending requests and enters restart backoff.

A client timeout retires its handles/reader to a supervised background reaper, invalidates
old-generation responses, returns timeout results promptly, and prevents restart until cleanup
finishes. Stop/destruction joins outstanding cleanup. `Stop` itself is synchronous and should
run in the host's shutdown/background lifecycle path. `Request` writes a small pipe message;
callers should keep one request in flight rather than fill the pipe with an unbounded queue.
Do not destroy the client concurrently with calls from another owner.

The native PDH containers likewise expose `Release()` (CPU usage: `ReleasePdhQuery()`). Their
reads never sleep/retry; warm-up or invalid PDH status returns false for the host's next tick.
The host must release them after its acquisition thread stops, and when a provider loses all
subscribers. Disk name/value lookup shares a short snapshot and matches later values by disk
identity, so hotplug/reordered counter arrays cannot silently switch the displayed disk.
