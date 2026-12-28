"""Helper boundary checks for the 1.87.2 release on an eligible AC machine."""
from pathlib import Path
import argparse
import hashlib
import json
import subprocess
import sys


def run(exe, *options, request=None):
    data = b"" if request is None else (json.dumps(request) + "\n" + '{"cmd":"shutdown","id":2}\n').encode()
    child = subprocess.run([str(exe), *options], input=data, timeout=10,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE, creationflags=subprocess.CREATE_NO_WINDOW)
    if child.returncode:
        raise RuntimeError(f"sensor worker exit {child.returncode}")
    return [json.loads(line) for line in child.stdout.splitlines()]


def deny(result, metrics):
    for name in metrics:
        item = result[name]
        assert item["valid"] is False and item["status"] == "query_not_allowed", name


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("runtime", type=Path)
    args = parser.parse_args()
    path = args.runtime.resolve(strict=True)
    exe = path / "TrafficMonitorSensors.exe"
    digest = hashlib.sha256(exe.read_bytes()).hexdigest()
    hashes = (path/"SHA256SUMS.txt").read_text(encoding="utf8").splitlines()
    assert digest+"  "+exe.name in hashes
    print("Sensor helper", digest)
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]/"qa"))
    from live_power import AdapterStatus, active_display_routes, power
    with AdapterStatus() as nodes:
        present = [status for name,status in nodes.sample().items() if name.startswith("NVIDIA-")]
    if power() != "AC" or present != ["D0"] or ("NVIDIA", "NVIDIA") not in active_display_routes():
        raise SystemExit("SKIP live helper diagnostic outside verified AC/NVIDIA output conditions")
    all_gpu = ["gpu.load_percent", "gpu.vram_used_mb", "gpu.vram_total_mb"]
    active = "gpu.active_load_percent"
    catalog = run(exe, "--list")[0]
    assert active in {i["name"] for i in catalog["metrics"]}
    response = run(exe, "--once")[0]
    assert response["ok"]
    result = {i["metric"]: i for i in response["results"]}
    deny(result, all_gpu)
    assert not result["gpu.temperature_c"]["valid"] and not result["gpu.power_w"]["valid"]
    assert result[active]["provider"] == "pdh-active" and result[active]["valid"]
    assert 0 <= result[active]["value"] <= 100
    print("PASS --once returns protected GPU load, denies unrestricted load and both VRAM requests")
    blocked = all_gpu+["gpu.temperature_c", "gpu.power_w", "memory.used_mb"]
    packet = {"id": 1, "cmd":"query", "queries":[active,*blocked]}
    responses = run(exe, "--queries", active, request=packet)
    assert len(responses)==2 and responses[1]["shutdown"] and responses[0]["ok"]
    result = {i["metric"]: i for i in responses[0]["results"]}
    assert result[active]["valid"] and result[active]["unit"]=="%" and 0 <= result[active]["value"] <= 100
    deny(result, blocked)
    print("PASS serve mode limits a mixed request to the one allowed metric and closes normally")


if __name__ == "__main__":
    main()
