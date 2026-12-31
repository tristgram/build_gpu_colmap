#!/usr/bin/env python3
"""Leave only what colmap.exe needs in its folder, and check what is left.

The build steps copy every DLL vcpkg made next to colmap.exe, wanted or not.
This script
  1. follows the import tables from colmap.exe and removes every DLL that nothing
     asks for (except the few that are loaded by name while running),
  2. stops with an error when a part we may not hand on is still there, by file
     name or inside colmap.exe,
  3. collects the license texts into licenses/ and writes DLLS.txt.

Usage: python scripts/keep_clean_bundle.py --bin build/install/colmap/bin \
           [--licenses build/install/colmap/licenses --vcpkg-share DIR \
            --license-file NAME=PATH ...] [--dry-run]
"""
import argparse
import glob
import os
import re
import shutil
import struct
import sys

# Loaded by name while running, so no import table mentions them.
KEEP = [
    r"nvrtc64_\d+_\d+\.dll",  # cublasLt compiles small programs with it
    r"nvrtc-builtins64_\d+\.dll",
]

# GPL, AGPL or non-commercial, or only there because of such a part.
FORBIDDEN_FILES = [
    r"(lib)?(cholmod|spqr|umfpack|klu|klu_cholmod|btf|ldl|cxsparse|rbio|paru)\.dll",
    r"(amd|camd|colamd|ccolamd|suitesparse.*|graphblas|lagraphx?|spex.*)\.dll",
    r"(lib)?(gmp|gmpxx|mpfr)-?\d*\.dll",
    r"freeimage(plus)?\.dll",
    r"glew32\.dll",
    r"siftgpu.*\.dll",
    r"qt[56].*\.dll",
]

# Text that is only in colmap.exe when that part was compiled in.
FORBIDDEN_TEXT = {
    b"SiftGPU Usage": "SiftGPU",
    b"AVSiftGPU@@": "SiftGPU",
    b"@CGAL@@": "CGAL",
    b"LSD Error": "LSD",
    b"cholmod_": "CHOLMOD",
    b"SuiteSparseQR": "SPQR",
}

# Part of Windows, or of the Visual C++ runtime that setup brings along.
SYSTEM = re.compile(
    r"^(api-ms-|ext-ms-|kernel32|user32|gdi32|advapi32|shell32|ole32|oleaut32|"
    r"ws2_32|crypt32|bcrypt|bcryptprimitives|ntdll|secur32|normaliz|wldap32|"
    r"iphlpapi|dbghelp|setupapi|cfgmgr32|version|psapi|winmm|shlwapi|opengl32|"
    r"d3d12|d3d11|dxgi|dxcore|userenv|rpcrt4|comdlg32|msvcp|vcruntime|vcomp|"
    r"concrt|ucrtbase|msvcrt|nvcuda|nvml)",
    re.I,
)


def imports(path):
    """Names in the import and delay import tables of a 64 bit PE file."""
    with open(path, "rb") as f:
        data = f.read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[:2] != b"MZ" or data[pe : pe + 4] != b"PE\0\0":
        raise ValueError(f"{path} is not a program file")
    num_sections, optional_size = struct.unpack_from("<H12xH", data, pe + 6)
    optional = pe + 24
    if struct.unpack_from("<H", data, optional)[0] != 0x20B:
        raise ValueError(f"{path} is not a 64 bit file")
    sections = []
    for i in range(num_sections):
        o = optional + optional_size + 40 * i
        size, rva, raw_size, raw = struct.unpack_from("<4I", data, o + 8)
        sections.append((rva, max(size, raw_size), raw))

    def offset(rva):
        for start, size, raw in sections:
            if start <= rva < start + size:
                return rva - start + raw
        raise ValueError(f"{path}: address outside every section")

    def text(rva):
        o = offset(rva)
        return data[o : data.index(b"\0", o)].decode("latin-1")

    names = []
    # (number of the table, size of an entry, place of the name in it)
    for table, entry_size, name_at in ((1, 20, 12), (13, 32, 4)):
        rva = struct.unpack_from("<I", data, optional + 112 + 8 * table)[0]
        if not rva:
            continue
        o = offset(rva)
        while True:
            name_rva = struct.unpack_from("<I", data, o + name_at)[0]
            if not name_rva:
                break
            names.append(text(name_rva))
            o += entry_size
    return names


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bin", required=True)
    ap.add_argument("--exe", default="colmap.exe")
    ap.add_argument("--licenses")
    ap.add_argument("--vcpkg-share")
    ap.add_argument("--license-file", action="append", default=[], metavar="NAME=PATH")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args()

    errors = []
    files = {
        n.lower(): os.path.join(args.bin, n)
        for n in os.listdir(args.bin)
        if n.lower().endswith((".dll", ".exe"))
    }
    exe = args.exe.lower()
    if exe not in files:
        sys.exit(f"ERROR: {args.exe} is not in {args.bin}")

    # 1. What is needed.
    needed, missing = {}, {}
    queue = [exe] + [n for n in files if any(re.fullmatch(k, n) for k in KEEP)]
    for name in queue:
        needed[name] = [args.exe if name == exe else "loaded while running"]
    needed[exe] = []
    while queue:
        name = queue.pop(0)
        for dll in imports(files[name]):
            key = dll.lower()
            if key in files:
                if key not in needed:
                    needed[key] = []
                    queue.append(key)
                needed[key].append(os.path.basename(files[name]))
            elif not SYSTEM.match(key):
                missing.setdefault(key, []).append(name)
    for key, users in missing.items():
        errors.append(f"{key} is missing, asked for by {', '.join(users)}")

    unused = sorted(set(files) - set(needed))
    print(f"needed: {len(needed)} files, not needed: {len(unused)}")
    for name in unused:
        print(f"  {'would remove' if args.dry_run else 'removing'} {name}")
        if not args.dry_run:
            os.remove(files[name])

    # 2. What must not be there.
    for name in sorted(needed):
        if any(re.fullmatch(p, name) for p in FORBIDDEN_FILES):
            errors.append(f"{name} may not be handed on, used by {', '.join(needed[name])}")
    with open(files[exe], "rb") as f:
        exe_data = f.read()
    for needle, part in FORBIDDEN_TEXT.items():
        if needle in exe_data:
            errors.append(f"{args.exe} contains {part} ({needle.decode()})")
    # The graphics card must be able to find and match picture features.
    for want in (b"Creating cusift GPU feature extractor", b"Creating cusift GEMM feature matcher"):
        if want not in exe_data:
            errors.append(f"{args.exe} was built without cusift ({want.decode()})")
    # These messages are only compiled in when that step always refuses the card.
    for refusal in (b"Cannot use GPU feature extraction without", b"Cannot use GPU feature matching without"):
        if refusal in exe_data:
            errors.append(f"{args.exe} refuses the graphics card ({refusal.decode()})")
    for want in ("cudss64_", "cudart64_", "cublas64_", "cusparse64_", "cusolver64_"):
        if not any(n.startswith(want) for n in needed):
            errors.append(f"{want}*.dll is not used: the graphics card would not solve")

    lines = [
        f"{os.path.basename(files[n])}\t{os.path.getsize(files[n])}\t{', '.join(needed[n])}"
        for n in sorted(needed)
    ]
    print("\n".join(lines))

    # 3. License texts.
    if args.licenses and not args.dry_run:
        os.makedirs(args.licenses, exist_ok=True)
        with open(os.path.join(args.licenses, "DLLS.txt"), "w", encoding="utf-8") as f:
            f.write("file\tbytes\tasked for by\n" + "\n".join(lines) + "\n")
        if args.vcpkg_share:
            for path in sorted(glob.glob(os.path.join(args.vcpkg_share, "*", "copyright"))):
                port = os.path.basename(os.path.dirname(path))
                shutil.copyfile(path, os.path.join(args.licenses, port + ".txt"))
            # The Fortran runtime's own texts (GCC, its runtime exception, LGPL) lie
            # in a folder of their own; "copyright" there is only MinGW's.
            gcc = os.path.join(args.vcpkg_share, "vcpkg-gfortran", "licenses")
            if os.path.isdir(gcc):
                shutil.copytree(
                    gcc, os.path.join(args.licenses, "gcc-runtime"), dirs_exist_ok=True
                )
            elif any(n.startswith(("libgfortran", "libquadmath")) for n in needed):
                errors.append(f"no license texts for the Fortran runtime at {gcc}")
        for item in args.license_file:
            name, _, pattern = item.partition("=")
            found = sorted(glob.glob(pattern, recursive=True))
            if not found:
                errors.append(f"no license text for {name} at {pattern}")
                continue
            shutil.copyfile(found[0], os.path.join(args.licenses, name + ".txt"))

    for error in errors:
        print("ERROR: " + error)
    if errors:
        sys.exit(1)
    print("Clean: nothing we may not hand on, everything needed is there")


if __name__ == "__main__":
    main()
