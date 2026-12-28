"""Builds dist/legendary_tracker-<version>.pkmod. pip install ziglang==0.17.1, then: python build.py [windows-x64 linux-x64 linux-arm64 macos-arm64]
Without names it builds for all of them, from any system. --zig <zig> uses that compiler instead of the ziglang package."""

import argparse, hashlib, os, re, subprocess, sys, zipfile
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
at = lambda *p: os.path.join(HERE, *p)
TARGETS = {
    "windows-x64": ("x86_64-windows-gnu", "mod.dll"),
    "linux-x64": ("x86_64-linux-gnu.2.28", "mod.so"),
    "linux-arm64": ("aarch64-linux-gnu.2.28", "mod.so"),
    "macos-arm64": ("aarch64-macos.11.0", "mod.dylib"),
}


def library(zig, name):
    target, file = TARGETS[name]
    out = at("build", name, file)
    os.makedirs(os.path.dirname(out), exist_ok=True)
    subprocess.run(
        [
            *zig,
            "cc",
            "-target",
            target,
            "-shared",
            "-O2",
            "-s",
            "-std=c11",
            "-ffp-contract=off",
            "-fvisibility=hidden",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I",
            at("sdk", "include"),
            *(at("src", f) for f in ("mod.c", "report.c", "islands.c", "arm.c", "simd.c")),
            *([] if "windows" in name else ["-lm"]),
            "-o",
            out,
        ],
        check=True,
    )
    return out


if __name__ == "__main__":
    p = argparse.ArgumentParser()
    p.add_argument("platforms", nargs="*", default=list(TARGETS))
    p.add_argument("--zig")
    a = p.parse_args()
    zig = [a.zig] if a.zig else [sys.executable, "-m", "ziglang"]
    with ThreadPoolExecutor() as ex:
        built = dict(zip(a.platforms, ex.map(lambda n: library(zig, n), a.platforms)))
    toml = open(at("mod.toml"), encoding="utf-8").read()
    version = re.search(r'^version = "(.+)"', toml, re.M)[1]
    toml = re.sub(
        r"^platforms = .*$",
        "platforms = [%s]" % ", ".join('"%s"' % n for n in built),
        toml,
        flags=re.M,
    )
    os.makedirs(at("dist"), exist_ok=True)
    out = at("dist", "legendary_tracker-%s.pkmod" % version)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("mod.toml", toml)
        z.write(at("README.md"), "README.md")
        z.write(at("LICENSE"), "LICENSE")
        for n, f in built.items():
            z.write(f, "bin/%s/%s" % (n, os.path.basename(f)))
    print(out, os.path.getsize(out), hashlib.sha256(open(out, "rb").read()).hexdigest())
