"""Produce a self-contained x64 Lite source snapshot from the reviewed working tree.
The complete original Git history stays in the development repository. The snapshot
contains the working files, not unrelated changes to the historical offline wiki.
"""
import argparse
from hashlib import sha256
import json
from pathlib import Path, PurePosixPath
import subprocess
from zipfile import ZipFile, ZIP_DEFLATED


def git(*args):
    return subprocess.check_output(["git", "-c", "core.quotepath=false", *args],cwd=repo)


def include_file(name):
    path = PurePosixPath(name)
    if path.is_absolute() or ".." in path.parts or "\\" in name:
        raise RuntimeError("unexpected input path")
    if path.suffix.lower() == ".user":
        return False
    if any(part.lower() in {"bin", "x64", "win32", "debug", "release", ".git", "build", "obj", "artifacts", ".vs"}
           for part in path.parts) or path.suffix.lower() in {
        ".exe", ".dll", ".sys", ".so", ".pdb", ".zip", ".vsix", ".sqlite", ".sqlite3", ".db", ".log", ".key", ".pyc"
    }:
        raise RuntimeError("unexpected build or personal file in source set")
    item=repo/name
    if not item.is_file() or not item.resolve(strict=True).is_relative_to(repo) or item.is_symlink():
        raise RuntimeError("unexpected path type")
    return True


def add_bytes(archive, name, contents):
    archive.writestr(folder+"/"+name, contents, compress_type=ZIP_DEFLATED, compresslevel=7)
    hashes[name]=sha256(contents).hexdigest()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--output", type=Path, default=Path("dist"))
    args=parser.parse_args()
    repo=Path(__file__).resolve().parents[2]
    if Path(git("rev-parse","--show-toplevel").decode().strip()).resolve() != repo:
        raise RuntimeError("Run in the original Git working tree")
    folder="TaskBarPlusPlus-1.87.2-source"
    outputs=args.output.resolve()
    outputs.mkdir(parents=True,exist_ok=True)
    dest=outputs/(folder+".zip")
    detached=dest.with_suffix(".zip.sha256")
    if dest.exists() or detached.exists():
        raise FileExistsError("Use a new output directory")
    required=[".gitattributes",".gitignore","LICENSE","LICENSE_CN","THIRD_PARTY_NOTICES.md",
              "README.md","README_TaskBarPlusPlus.md","UPSTREAM_PRS.md","installer/default_config.ini",
              "installer/global_cfg.ini","TrafficMonitor_Lite.sln","evidence/review-1.87.2/验收记录.md",
              "tests/qa/baseline-gpu.ini"]
    paths=git("ls-files","-coz","--exclude-standard","--","TrafficMonitor","PromptLibrary","PluginDemo",
              "include","scripts","tests","evidence/review-1.87.2","evidence/review-1.87.1").decode("utf8").split("\0")
    snapshot=sorted({name for name in paths+required if name and include_file(name)})
    stamp=json.loads((repo/"artifacts/release-build.json").read_text(encoding="utf-8-sig"))
    hashes={}
    with ZipFile(dest,"x") as archive:
        for name in snapshot:
            add_bytes(archive,name,(repo/name).read_bytes())
        origin=dict(version="1.87.2", target="Windows 11 x64 Release (lite)",
                    development_head=git("rev-parse","HEAD").decode().strip(),
                    base=git("rev-parse","fd222be").decode().strip(),
                    upstream=git("rev-parse","upstream/master").decode().strip(),
                    build_source_sha256=stamp["source"], release_binaries=stamp["binaries"])
        add_bytes(archive,"SOURCE.json",(json.dumps(origin,indent=2)+"\n").encode())
        checksum="".join(f"{h}  {name}\n" for name,h in sorted(hashes.items()))
        archive.writestr(folder+"/SOURCE-SHA256SUMS.txt",checksum.encode("utf8"))
    with ZipFile(dest) as z:
        if z.testzip() is not None or len(z.infolist())!=len(hashes)+1:
            raise RuntimeError("source CRC or entry count")
        for name,expected in hashes.items():
            data=z.read(folder+"/"+name)
            if sha256(data).hexdigest()!=expected or (name!="SOURCE.json" and data!=(repo/name).read_bytes()):
                raise RuntimeError("source drift or checksum mismatch on "+name)
        if z.read(folder+"/SOURCE-SHA256SUMS.txt").decode() != checksum:
            raise RuntimeError("source checksum file")
    signature=sha256(dest.read_bytes()).hexdigest()
    detached.write_text(f"{signature}  {dest.name}\n",encoding="ascii")
    print("PASS source",len(hashes),"digests",dest.stat().st_size,"bytes",signature)
