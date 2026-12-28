# Sensor test results

For 1.87.1 see the [release verification record](../../evidence/review-1.87.1/验收记录.md) and [current QA entry points](../qa/README.md). The section below records an earlier build.

Environment: Windows, Visual Studio 2022 Build Tools (v143 toolset), x64, PowerShell 7.
Recorded 2026-12-23 (Asia/Shanghai). Raw build/test logs are written under the ignored
`artifacts/build/tests` and `artifacts/b-collector-build-lite.log` directories, not committed.

## Test run

Command (from the repository root, branch `feat/collector-demand`):

```powershell
pwsh -NoProfile -File tests/sensors/run_tests.ps1
```

Result: `ALL TESTS PASSED`, exit code 0.

| Test | Result |
|---|---|
| `json_test` — 5 JSON parser/writer cases | pass (exit 0) |
| `client_test` — 8 worker-client cases against `fake_sensor_worker.exe` | pass (exit 0) |
| `pdh_lazy_test` — 4 real `PdhQuery.cpp` lazy-lifecycle cases | pass (exit 0) |
| helper `--list` | pass (exit 0, 18 metrics) |
| helper `--once --queries cpu.load_percent,memory.used_percent` | pass (exit 0) |
| helper serve mode: query ids 1, 2 + shutdown id 3 | pass (exit 0, three responses) |

The PDH test compiles the production `TrafficMonitor/PdhHardwareQuery/PdhQuery.cpp`
against a minimal `stdafx.h` stub and reports C4828 encoding warnings because the
original file is GBK-encoded; this does not affect the result. The production build defines
the required code page settings.

## Full Lite solution build

Command: MSBuild `TrafficMonitor_Lite.sln` with `Configuration=Release (lite)`, `Platform=x64`
and the ATL/MFC toolchain paths from `artifacts/Build-Baseline.ps1` (same as the baseline).

Result: `MSBUILD_EXIT=0`, output
`Bin\x64\Release (lite)\TrafficMonitor.exe`. This build included the PDH lazy-query
refactor and the `SensorWorkerClient` handle fix.

## Helper probes on this machine

`TrafficMonitorSensors.exe --once` with all 18 metrics returned exit code 0:

| Metric | Effect |
|---|---|
| `cpu.load_percent` | available, 23.2 % in this sample |
| `cpu.frequency_mhz` | available, 2902.0 MHz |
| `cpu.temperature_c` | unavailable by design (needs LibreHardwareMonitor or driver) |
| `cpu.power_w` | unavailable by design (needs MSR/RAPL or vendor driver) |
| `gpu.load_percent` | available, 31.2 % |
| `gpu.vram_used_mb` | available, 4899.1 MB |
| `gpu.vram_total_mb` | available, 8188 MB (registry) |
| `gpu.temperature_c` | unavailable by design (needs NVML/NVAPI/D3D/LHM) |
| `gpu.power_w` | unavailable by design (needs NVML/NVAPI/D3D/LHM) |
| `memory.used_percent` | available, 80 % |
| `memory.used_mb` | available, 26155.8 MB |
| `memory.total_mb` | available, 32524.7 MB |
| `memory.committed_mb` | available, 48963.3 MB |
| `disk.usage_percent` | available, 0.69 % |
| `disk.read_bytes_per_sec` | available, 0 B/s in this sample |
| `disk.write_bytes_per_sec` | available, 416976.9 B/s |
| `disk.temperature_c` | unavailable by design (needs privileged SMART) |
| `thermal.acpi_zone_max_c` | unavailable on this machine: `PDH warm-up failed: PdhCollectQueryData failed 0x800007D5` (`PDH_NO_DATA`) |

Helper build script check:

```powershell
pwsh -NoProfile -File TrafficMonitor/Sensors/build_helper.ps1
```

Result: exit 0, `Bin\x64\Release\TrafficMonitorSensors.exe` (Release|x64).

## Not verified in this slice

- No end-to-end GUI run was performed in this branch; the host wiring and UI are owned by the
  root integration branch. The client API was tested with the fake worker and the real helper
  via command-line tests only.
- Metrics that need the unavailable providers above were checked only for their rejected
  status, not for real values.
- The helper and host were not tested from an installed MSI/ZIP layout; the helper path
  resolution must be wired by the host and copied by packaging.
