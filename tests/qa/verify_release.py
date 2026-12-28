"""Independently validate an exact ZIP, extract to a new directory and bind to one build."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import struct
import zipfile


def check(condition, label):
    if not condition:
        raise ValueError(label)


def verify(zip_path, destination, stamp):
    manifest = json.loads(stamp.read_text(encoding="utf-8-sig"))
    label = zip_path.stem
    version = re.fullmatch(r"TaskBarPlusPlus-([0-9]+\.[0-9]+\.[0-9]+(?:-[A-Za-z0-9.-]+)?)-x64", label)
    check(version, "package filename")
    digest = sha256(zip_path.read_bytes()).hexdigest()
    check(Path(str(zip_path) + ".sha256").read_text(encoding="ascii").strip() == f"{digest}  {zip_path.name}",
          "detached ZIP hash or filename")
    print("ZIP", digest, zip_path.stat().st_size, "bytes")
    exe = {"TrafficMonitor.exe", "TrafficMonitorSensors.exe", "PromptLibrary.exe"}
    expected = exe | {"default_config.ini", "global_cfg.ini", "README_TaskBarPlusPlus.md", "LICENSE",
                      "LICENSE_CN", "THIRD_PARTY_NOTICES.md", "VERSION.txt", "SHA256SUMS.txt"}
    check(set(manifest["binaries"]) == exe, "executable list")
    with zipfile.ZipFile(zip_path) as f:
        check(len(f.namelist()) == len(expected), "unexpected or duplicate entry")
        check(set(f.namelist()) == {f"{label}/{name}" for name in expected}, "package entry paths")
        check(sum(info.file_size for info in f.infolist()) <= 64 * 1024 * 1024, "unexpected uncompressed size")
        check(f.testzip() is None, "ZIP CRC")
        contents = {name: f.read(f"{label}/{name}") for name in expected}
    lines = contents["SHA256SUMS.txt"].decode("ascii").splitlines()
    hashes = {name: sha256(data).hexdigest() for name, data in contents.items() if name != "SHA256SUMS.txt"}
    check(sorted(lines) == sorted(f"{digest}  {name}" for name, digest in hashes.items()), "file hashes")
    info = contents["VERSION.txt"].decode("utf8").splitlines()
    check(info[0] == f"TaskBarPlusPlus {version[1]} (Windows 11 x64)", "package version")
    check(f"Source SHA256  {manifest['source']}" in info, "source stamp")
    for name in sorted(exe):
        check(manifest["binaries"][name].lower() == hashes[name], f"{name} differs from full build")
        data = contents[name]
        pe = struct.unpack_from("<I", data, 60)[0]
        check(data[:2] == b"MZ" and data[pe:pe+6] == b"PE\x00\x00\x64\x86", name + " is not x64 PE")
        print("x64", name, hashes[name])
    root = Path(__file__).resolve().parents[2]
    for name in ("LICENSE", "LICENSE_CN", "README_TaskBarPlusPlus.md", "THIRD_PARTY_NOTICES.md"):
        check(contents[name] == (root / name).read_bytes(), name + " not in sync")
    check(contents["default_config.ini"] == (root / "installer/default_config.ini").read_bytes(), "default config")
    out = destination / label
    out.mkdir(parents=True, exist_ok=False)
    for name, data in sorted(contents.items()):
        with (out / name).open("xb") as writer:
            writer.write(data)
        check((out / name).read_bytes() == data, "unpack " + name)
    print("PASS 11 entries, 10 internal digests, 3 matching x64 binaries, version, source stamp, licenses, docs and config")
    print("Ready", out)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("zip", type=Path)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--stamp", type=Path, default=Path("artifacts/release-build.json"))
    args = parser.parse_args()
    verify(args.zip, args.destination, args.stamp)
