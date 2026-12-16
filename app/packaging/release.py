"""Package the three native MoPDF builds using Inno Setup 7 and Python 3.10+."""
import argparse
import hashlib
import re
import struct
import subprocess
import zipfile
from pathlib import Path

APP = Path(__file__).resolve().parents[1]
ARCHES = {
    "x64": ("mopdf", 0x8664, "-64"),
    "x86": ("mopdf-x86", 0x014C, ""),
    "arm64": ("mopdf-arm64", 0xAA64, "-arm64"),
}


def check_reader(path, machine, version):
    data = path.read_bytes()
    offset, = struct.unpack_from("<I", data, 0x3C)
    signature, code = struct.unpack_from("<4sH", data, offset)
    if data[:2] != b"MZ" or signature != b"PE\0\0" or code != machine:
        raise ValueError(f"Unexpected PE architecture in {path}")
    if version.encode("utf-16le") not in data:
        raise ValueError(f"Wrong version in {path}")
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--iscc", default="ISCC.exe", help="Path to the Inno Setup compiler")
    parser.add_argument("--out", type=Path, default=APP / "out" / "release")
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    header = (APP / "src/Version.h").read_text(encoding="utf-8-sig")
    version = re.search(r"^#define CURR_VERSION (\d+\.\d+\.\d+)\s*$", header, re.M)[1]
    packages = []
    for arch, (folder, machine, suffix) in ARCHES.items():
        exe = APP / "out" / folder / "MoPDF.exe"
        digest = check_reader(exe, machine, version)
        name = f"MoPDF-{version}{suffix}"
        print(f"Packaging {name} ({arch})", flush=True)
        subprocess.run([args.iscc, "/Qp", f"/O{out}", f"/DTargetCPU={arch}",
                        f"/DAppSemver={version}", f"/DPackageName={name}", f"/DReaderExe={exe}",
                        str(APP / "packaging/MoPDF.iss")],
                       creationflags=subprocess.CREATE_NO_WINDOW, check=True)
        installer = out / f"{name}-install.exe"
        if not installer.is_file() or installer.stat().st_size == 0:
            raise ValueError(f"Missing {installer}")
        portable = out / f"{name}.zip"
        with zipfile.ZipFile(portable, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
            archive.write(exe, exe.name)
        with zipfile.ZipFile(portable) as archive:
            if archive.namelist() != [exe.name] or hashlib.sha256(archive.read(exe.name)).hexdigest() != digest:
                raise ValueError(f"Invalid portable archive {portable}")
        packages.extend([installer, portable])
    checksums = "".join(f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.name}\n" for p in packages)
    (out / "SHA256SUMS.txt").write_text(checksums, encoding="ascii", newline="\n")
    print(checksums)


if __name__ == "__main__":
    main()
