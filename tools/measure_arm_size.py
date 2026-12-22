#!/usr/bin/env python3
"""Compile the recompiled game for ARM and add up its size by group.

Run through tools/measure_arm_size.sh, which explains the configurations.
"""
import collections
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
GENERATED = ROOT / "generated"
NMR = ROOT / "lib/N64ModernRuntime"
DEFAULT_CONFIGS = ["O2-gpr64", "Os-gpr64"]

ARCH = ["-march=armv6k", "-mtune=mpcore", "-mfloat-abi=hard", "-mfpu=vfp", "-mtp=soft",
        "-mword-relocations", "-ffunction-sections", "-fdata-sections",
        "-fno-strict-aliasing", "-D__3DS__", "-DARM11", "-w", "-g0"]

# The same test as rt64-3ds's include/rt64_3ds_preempt.h.
PREEMPT_TRACE_H = """
#define TRACE_ENTRY() __asm__ volatile("ldr ip, [%0, #-32]\\n\\tcmp ip, #0\\n\\tbeq 1f\\n\\t" \\
    "push {r0, lr}\\n\\tmov r0, %0\\n\\tbl rt64_3ds_preempt_stub\\n\\tpop {r0, lr}\\n1:" \\
    : : "r"(rdram) : "ip", "cc", "memory");
#define TRACE_RETURN()
"""


def function_groups():
    """Map each recompiled function to resident, native overlay or slot B."""
    groups = {}
    group = None
    for line in open(GENERATED / "funcs/recomp_overlays.inl"):
        m = re.match(r"static FuncEntry section_\d+_(\w+)_funcs\[\]", line)
        if m:
            section = m.group(1)
            if section in ("boot", "main", "ovl03"):
                group = "resident"
            elif section.endswith("_b"):
                group = "slot B copies"
            else:
                group = "overlays"
            continue
        m = re.search(r"\.func = (\w+)", line)
        if m and group:
            groups[m.group(1)] = group
    return groups


def main():
    prefix, out = sys.argv[1], Path(sys.argv[2])
    configs = sys.argv[3:] or DEFAULT_CONFIGS
    groups = function_groups()
    # Reruns of an unchanged configuration come from the cache.
    ccache = [shutil.which("ccache")] if shutil.which("ccache") else []
    includes = [f"-I{p}" for p in (
        GENERATED / "funcs", NMR / "librecomp/include", NMR / "ultramodern/include",
        NMR / "thirdparty", NMR / "thirdparty/concurrentqueue", ROOT / "src/include",
        os.environ.get("DEVKITPRO", "/opt/devkitpro") + "/libctru/include")]

    def compile_one(job):
        source, obj, flags = job
        cc = prefix + ("g++" if source.suffix == ".cpp" else "gcc")
        std = ["-std=gnu++20", "-include", str(ROOT / "src/include/re2_rsp.h")] \
            if source.suffix == ".cpp" else ["-std=gnu17", "-Wno-error=implicit-function-declaration",
                                             "-include", str(ROOT / "src/include/re2_host.h")]
        r = subprocess.run([*ccache, cc, *ARCH, *flags, *std, "-c", str(source), "-o", str(obj)],
                           capture_output=True, text=True)
        if r.returncode != 0:
            sys.exit(f"{source.name}: {r.stderr[:2000]}")
        return obj

    columns = ["resident", "overlays", "slot B copies", "RSP microcode"]
    print(f"{'KiB':18}" + "".join(f"{c:>15}" for c in columns) + f"{'total':>10}")
    for config in configs:
        parts = config.split("-")
        d = out / config
        (d / "include").mkdir(parents=True, exist_ok=True)
        flags = ["-" + parts[0], f"-I{d / 'include'}", f"-I{out / 'include'}", *includes]
        if "gpr32" in parts:
            flags.append("-DRECOMP_GPR32=1")
        trace = d / "include/trace.h"
        trace.write_text(PREEMPT_TRACE_H if "preempt" in parts
                         else "#define TRACE_ENTRY()\n#define TRACE_RETURN()\n")
        funcs = sorted((GENERATED / "funcs").glob("funcs_*.c"))
        rsp = sorted((GENERATED / "rsp").glob("*.cpp"))
        # Largest first, so that no big file is left running alone at the end.
        sources = sorted(funcs + rsp, key=lambda s: s.stat().st_size, reverse=True)
        jobs = [(s, d / (s.stem + ".o"), flags) for s in sources]
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
            objects = list(pool.map(compile_one, jobs))

        sizes = collections.Counter()
        unknown = set()
        for (source, obj, _) in jobs:
            listing = subprocess.run([prefix + "size", "-A", str(obj)],
                                     capture_output=True, text=True, check=True).stdout
            for m in re.finditer(r"^(\.(?:text|rodata|data|bss|ARM)\S*)\s+(\d+)", listing, re.M):
                name, size = m.group(1), int(m.group(2))
                if size == 0:
                    continue
                if source.suffix == ".cpp":
                    sizes["RSP microcode"] += size
                    continue
                func = re.sub(r"^\.(text|rodata|data|bss)\.?", "", name)
                func = re.sub(r"\.(str\d.*|cst\d+|constprop.*|part.*|isra.*)$", "", func)
                if func not in groups:
                    unknown.add(name)
                sizes[groups.get(func, "resident")] += size
        total = sum(sizes.values())
        print(f"{config:18}" + "".join(f"{sizes[c] / 1024:15.0f}" for c in columns)
              + f"{total / 1024:10.0f}", flush=True)
        if unknown:
            print(f"  ({len(unknown)} sections without a function name counted as resident,"
                  f" e.g. {sorted(unknown)[0]})")
    print("function table (8 bytes per entry): "
          f"{sum(1 for l in open(GENERATED / 'funcs/recomp_overlays.inl') if '.func = ' in l) * 8 / 1024:.0f} KiB")


if __name__ == "__main__":
    main()
