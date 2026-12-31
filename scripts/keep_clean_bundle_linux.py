#!/usr/bin/env python3
"""Leave only what the Linux colmap needs in its folder, and check what is left.

The same job as keep_clean_bundle.py does on Windows. This script
  1. asks the loader (ldd) which libraries colmap wants and puts exactly those
     into lib/, but not the ones every Linux has and not the driver's own,
  2. stops with an error when a part we may not hand on is still there, by file
     name or inside the files,
  3. starts colmap from the finished folder, with nothing else to lean on,
  4. collects the license texts into licenses/ and writes LIBRARIES.txt.

Usage: python3 scripts/keep_clean_bundle_linux.py --root build/install/colmap \
           --lib-dir DIR ... --vcpkg-share DIR --license-file NAME=PATH ...
"""
import argparse
import glob
import os
import re
import shutil
import subprocess
import sys

# Loaded by name while running, so ldd does not mention them: cublasLt compiles
# small programs with it.
KEEP = [r"libnvrtc\.so\.\d+", r"libnvrtc-builtins\.so\.\d+\.\d+"]

# GPL, AGPL or non-commercial, or only there because of such a part.
FORBIDDEN_FILES = (
    r"lib(cholmod|spqr|umfpack|klu|btf|ldl|cxsparse|rbio|paru|amd|camd|colamd|ccolamd|"
    r"suitesparse|graphblas|lagraph|spex|gmp|gmpxx|mpfr|freeimage|glew|siftgpu|qt[56])"
)

# Text that is only in the program when that part was compiled in. The names with
# a number in front are how the compiler writes the names of classes and functions.
FORBIDDEN_TEXT = {
    b"7SiftGPU": "SiftGPU",
    b"12SiftMatchGPU": "SiftGPU",
    b"N4CGAL": "CGAL",
    b"SiftGPU Usage": "SiftGPU",
    b"LSD Error": "LSD",
    b"cholmod_": "CHOLMOD",
    # Not the bare name: without SPQR Ceres still has an empty function called
    # ComputeCovarianceValuesUsingSuiteSparseQR. These are SPQR's own functions, and
    # what Ceres says after calling it.
    b"13SuiteSparseQR": "SPQR",
    b"SuiteSparseQR_": "SPQR",
    b"SuiteSparseQR returned": "SPQR",
}

# Every Linux with glibc has these; libgomp1 may have to be installed. libcuda
# comes with the graphics driver.
SYSTEM = re.compile(
    r"^(linux-vdso|ld-linux|lib(c|m|dl|rt|pthread|util|resolv|stdc\+\+|gcc_s|gomp|cuda|nvidia-ml)\.so)"
)
NVIDIA = re.compile(r"^lib(cu|nv)")


def wanted(path, lib_dirs):
    """What the loader finds for a program: {name: path, or None if not found}."""
    env = {"PATH": os.environ.get("PATH", ""), "LC_ALL": "C"}
    if lib_dirs:
        env["LD_LIBRARY_PATH"] = ":".join(lib_dirs)
    out = subprocess.run(["ldd", path], capture_output=True, text=True, env=env, check=True)
    found = {}
    for line in out.stdout.splitlines():
        m = re.match(r"\s*(\S+) => (not found|/\S+)", line)
        if m:
            found[os.path.basename(m.group(1))] = None if m.group(2) == "not found" else m.group(2)
    return found


def newest(path, prefix):
    """The newest version of a system library that a file asks for."""
    with open(path, "rb") as f:
        versions = re.findall(prefix + rb"_(\d+(?:\.\d+)+)\0", f.read())
    return max((tuple(map(int, v.split(b"."))) for v in versions), default=())


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--root", required=True)
    ap.add_argument("--lib-dir", action="append", default=[])
    ap.add_argument("--vcpkg-share", required=True)
    ap.add_argument("--license-file", action="append", default=[], metavar="NAME=PATH")
    args = ap.parse_args()

    root = os.path.abspath(args.root)
    exe, lib = os.path.join(root, "bin", "colmap"), os.path.join(root, "lib")
    lib_dirs = [os.path.abspath(d) for d in [lib, *args.lib_dir] if os.path.isdir(d)]
    errors = []

    # 1. What is needed, under the name it is asked for. Links become files.
    found = {n: p for n, p in wanted(exe, lib_dirs).items() if not SYSTEM.match(n)}
    for keep in KEEP:
        names = [os.path.join(d, n) for d in lib_dirs for n in os.listdir(d) if re.fullmatch(keep, n)]
        if names:
            found[os.path.basename(names[0])] = names[0]
        else:
            errors.append(f"{keep} not found")
    new = lib + ".new"
    shutil.rmtree(new, ignore_errors=True)
    os.makedirs(new)
    for name, path in sorted(found.items()):
        if path is None:
            errors.append(f"{name} is missing")
        else:
            shutil.copy2(os.path.realpath(path), os.path.join(new, name))
    # What is only for building against COLMAP is not needed to run it.
    for name in ("lib", "include", "share"):
        shutil.rmtree(os.path.join(root, name), ignore_errors=True)
    os.rename(new, lib)
    # RPATH, not RUNPATH: it holds for the libraries of the libraries as well, so
    # NVIDIA's files stay as they are.
    subprocess.run(["patchelf", "--force-rpath", "--set-rpath", "$ORIGIN/../lib", exe], check=True)

    def outside():
        inside = os.path.realpath(lib)
        return {n: p for n, p in wanted(exe, []).items() if not SYSTEM.match(n)
                and (p is None or os.path.dirname(os.path.realpath(p)) != inside)}

    # A library that looks for its own ones elsewhere first: colmap asks for them itself.
    for name in outside():
        subprocess.run(["patchelf", "--add-needed", name, exe], check=True)

    # 2. What must not be there, and what must.
    files = [exe] + [os.path.join(lib, n) for n in sorted(os.listdir(lib))]
    for path in files:
        name = os.path.basename(path)
        if re.match(FORBIDDEN_FILES, name, re.I):
            errors.append(f"{name} may not be handed on")
        if NVIDIA.match(name):
            continue
        with open(path, "rb") as f:
            data = f.read()
        for needle, part in FORBIDDEN_TEXT.items():
            if needle in data:
                errors.append(f"{name} contains {part} ({needle.decode()})")
        if path == exe:
            for want in (b"Creating cusift GPU feature extractor", b"Creating cusift GEMM feature matcher"):
                if want not in data:
                    errors.append(f"colmap was built without cusift ({want.decode()})")
            # These messages are only compiled in when that step always refuses the card.
            for refusal in (b"Cannot use GPU feature extraction without", b"Cannot use GPU feature matching without"):
                if refusal in data:
                    errors.append(f"colmap refuses the graphics card ({refusal.decode()})")
    for want in ("libcudss.so", "libcudart.so", "libcublas.so", "libcusparse.so", "libcusolver.so"):
        if not any(os.path.basename(p).startswith(want) for p in files):
            errors.append(f"{want} is not used: the graphics card would not solve")

    # 3. Does it start on its own?
    for name, path in outside().items():
        errors.append(f"{name} would come from {path}, not from the bundle")
    for command, want in ((["version"], "COLMAP"), (["feature_extractor", "--help"], "FeatureExtraction.type"),
                          (["sequential_matcher", "--help"], "FeatureMatching.type")):
        run = subprocess.run([exe, *command], capture_output=True, text=True, env={"HOME": "/tmp"})
        if run.returncode != 0 or want not in run.stdout + run.stderr:
            errors.append(f"colmap {' '.join(command)} fails: {(run.stdout + run.stderr)[-400:]}")
        elif command == ["version"]:
            print((run.stdout + run.stderr).strip())

    lines = [f"{os.path.basename(p)}\t{os.path.getsize(p)}" for p in files]
    print("\n".join(lines))
    for prefix in (b"GLIBC", b"GLIBCXX"):
        top = max(newest(p, prefix) for p in files)
        print(f"needs {prefix.decode()} {'.'.join(map(str, top))} or newer")

    # 4. License texts.
    licenses = os.path.join(root, "licenses")
    os.makedirs(licenses, exist_ok=True)
    with open(os.path.join(licenses, "LIBRARIES.txt"), "w", encoding="utf-8") as f:
        f.write("file\tbytes\n" + "\n".join(lines) + "\n")
    for path in sorted(glob.glob(os.path.join(args.vcpkg_share, "*", "copyright"))):
        port = os.path.basename(os.path.dirname(path))
        shutil.copyfile(path, os.path.join(licenses, port + ".txt"))
    for item in args.license_file:
        name, _, pattern = item.partition("=")
        texts = sorted(glob.glob(pattern))
        if texts:
            shutil.copyfile(texts[0], os.path.join(licenses, name + ".txt"))
        else:
            errors.append(f"no license text for {name} at {pattern}")

    for error in errors:
        print("ERROR: " + error)
    if errors:
        sys.exit(1)
    print("Clean: nothing we may not hand on, everything needed is there")


if __name__ == "__main__":
    main()
