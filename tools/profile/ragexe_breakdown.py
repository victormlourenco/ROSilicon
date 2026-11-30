#!/usr/bin/env python3
"""Where Ragexe's main thread spends its time, from an x87sidecar sample profile.

    X87_SAMPLE=/tmp/ro.prof ...   ->  /tmp/ro.prof.<pid>
    tools/profile/ragexe_breakdown.py /tmp/ro.prof.<pid> [--top N]

Splits the latched thread's samples into:
  - guest code, by module, and for PE images by section (so Ragexe's own
    .text is told apart from Themida's .themida/.boot VM sections),
  - host-only samples (Rosetta's runtime: translating, invalidating, or
    blocked in a syscall), by the sampler's reason and by syscall number,
  - inclusive: how often a Themida section is anywhere on the guest stack.
"""
import argparse
import collections
import os
import struct
import sys


def read_profile(path):
    sections = collections.defaultdict(list)
    header = {}
    current = None
    with open(path, errors="replace") as fh:
        for raw in fh:
            line = raw.rstrip("\n")
            if not line or line.startswith("#"):
                continue
            if line.startswith("[") and line.endswith("]"):
                current = line[1:-1]
                continue
            if line.startswith("end_window"):
                continue
            if current is None:
                key, _, value = line.partition(" ")
                header[key] = value
            else:
                sections[current].append(line)
    return header, sections


def pe_sections(path):
    """[(name, rva, vsize)] from a PE file's section table, or [] if unreadable."""
    try:
        with open(path, "rb") as fh:
            data = fh.read(4096)
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            return []
        count = struct.unpack_from("<H", data, pe + 6)[0]
        opt_size = struct.unpack_from("<H", data, pe + 20)[0]
        table = pe + 24 + opt_size
        out = []
        for i in range(count):
            entry = table + 40 * i
            name = data[entry:entry + 8].rstrip(b"\0").decode(errors="replace") or f"#{i}"
            vsize, rva = struct.unpack_from("<II", data, entry + 8)
            out.append((name, rva, vsize))
        return out
    except (OSError, struct.error):
        return []


MACH_TRAPS = {-31: "mach_msg", -47: "mach_msg2", -36: "semaphore_wait",
              -38: "semaphore_timedwait", -59: "swtch_pri", -60: "swtch",
              -61: "thread_switch"}


def syscall_names():
    """BSD syscall numbers from the SDK's sys/syscall.h, plus the Mach traps
    Wine and msync wait in. Empty if the SDK is not there."""
    names = dict(MACH_TRAPS)
    for sdk in ("/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk",
                "/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk"):
        try:
            with open(os.path.join(sdk, "usr/include/sys/syscall.h")) as fh:
                for line in fh:
                    f = line.split()
                    if len(f) == 3 and f[0] == "#define" and f[1].startswith("SYS_") and f[2].isdigit():
                        names.setdefault(int(f[2]), f[1][4:])
            break
        except OSError:
            continue
    return names


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("profile")
    ap.add_argument("--top", type=int, default=25)
    args = ap.parse_args()

    header, sec = read_profile(args.profile)

    latched = None
    for line in sec["threads"]:
        f = line.split()
        if len(f) >= 5 and f[4] == "yes":
            latched = int(f[0], 16)
    if latched is None:
        sys.exit("no latched thread in this profile")

    modules = []
    for line in sec["modules"]:
        f = line.split(maxsplit=4)
        base, size = int(f[0], 16), int(f[1], 16)
        path = f[4] if len(f) > 4 else "?"
        secs = pe_sections(path) if f[2] == "pe" else []
        modules.append((base, size, os.path.basename(path), secs))
    modules.sort()

    def locate(pc):
        for base, size, name, secs in modules:
            if base <= pc < base + size:
                rva = pc - base
                where = "headers"
                for sname, srva, svsize in secs:
                    if srva <= rva < srva + max(svsize, 1):
                        where = sname or "?"
                        break
                return name, where if secs else "", rva
        return "<unmapped>", "", pc

    guest = collections.Counter()
    by_pc = collections.Counter()
    for line in sec["leaves"]:
        tid, pc, n = line.split()
        if int(tid, 16) != latched:
            continue
        pc, n = int(pc, 16), int(n)
        name, where, rva = locate(pc)
        guest[(name, where)] += n
        by_pc[(name, where, pc)] += n

    host = collections.Counter()
    host_pcs = collections.Counter()
    for line in sec["host_leaves"]:
        f = line.split(maxsplit=3)
        if int(f[0], 16) != latched:
            continue
        host[f[3] if len(f) > 3 else "?"] += int(f[2])
        host_pcs[int(f[1], 16)] += int(f[2])
    runtime_base = int(header.get("runtime_base", "0"), 16)

    syscalls = collections.Counter()
    for line in sec["host_syscalls"]:
        tid, _pc, svc, n = line.split()
        if int(tid, 16) == latched:
            syscalls[int(svc)] += int(n)

    themida_on_stack = 0
    stack_total = 0
    for line in sec["stacks"]:
        f = line.split()
        if int(f[0], 16) != latched:
            continue
        n = int(f[-1])
        stack_total += n
        frames = [int(x, 16) for x in f[1].split(";")] if len(f) > 2 else []
        if any(locate(pc)[1] in (".themida", ".boot") for pc in frames):
            themida_on_stack += n

    total_guest = sum(guest.values())
    total_host = sum(host.values())
    total = total_guest + total_host
    if total == 0:
        sys.exit("no samples for the latched thread")

    pct = lambda n: f"{100.0 * n / total:5.1f}%"
    print(f"pid {header.get('pid')}  profiled {header.get('profiled_s')} s at "
          f"{header.get('effective_hz')} Hz  thread 0x{latched:x}  samples {total}")
    print(f"\nguest code {pct(total_guest)}   host only (Rosetta runtime / syscalls) {pct(total_host)}")

    print("\n-- guest, by module/section --")
    for (name, where), n in guest.most_common():
        print(f"  {pct(n)}  {name} {where}")

    print("\n-- host only, by reason --")
    for reason, n in host.most_common():
        print(f"  {pct(n)}  {reason}")
    if syscalls:
        print("\n-- host only, blocked in syscall --")
        names = syscall_names()
        for svc, n in syscalls.most_common(10):
            print(f"  {pct(n)}  {names.get(svc, svc)}")

    blocked = sum(syscalls.values())
    print(f"\nhost, blocked in a syscall {pct(blocked)}   host, working (translating, "
          f"invalidating, dispatch) {pct(total_host - blocked)}")
    print(f"\n-- top host pcs (runtime offsets from runtime_base 0x{runtime_base:x}) --")
    for pc, n in host_pcs.most_common(12):
        off = pc - runtime_base
        label = f"runtime+0x{off:x}" if runtime_base and 0 <= off < 0x10000000 else f"0x{pc:x}"
        print(f"  {pct(n)}  {label}")

    if stack_total:
        print(f"\nThemida section anywhere on the stack: {100.0 * themida_on_stack / stack_total:.1f}% of stacks")

    print(f"\n-- top {args.top} guest pcs --")
    for (name, where, pc), n in by_pc.most_common(args.top):
        print(f"  {pct(n)}  0x{pc:08x}  {name} {where}")


if __name__ == "__main__":
    main()
