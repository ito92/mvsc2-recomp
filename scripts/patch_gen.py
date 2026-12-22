#!/usr/bin/env python3
"""Apply scripts/patch_gen.ps1's post-regen patches on hosts without PowerShell (macOS, Linux).

patch_gen.ps1 stays the one list of patches: this reads its Edit-Sub blocks (function, marker, one or more
Sub1 regex/replacement pairs) and applies them the same way, to src/recomp/gen/recomp_*.c. Idempotent like the
original: a function whose file already holds the marker is skipped. Every anchor must match exactly once.

    python3 scripts/patch_gen.py [--dpc-guard] [--hoplat]
"""
import argparse
import glob
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
PS1 = os.path.join(HERE, "patch_gen.ps1")
GEN = os.path.join(HERE, "..", "src", "recomp", "gen")


def ps_string(src, i):
    """Parse a PowerShell single-quoted string at src[i]; return (value, next index)."""
    assert src[i] == "'", src[i:i + 40]
    out = []
    i += 1
    while True:
        c = src[i]
        if c == "'":
            if src[i + 1:i + 2] == "'":
                out.append("'")
                i += 2
                continue
            return "".join(out), i + 1
        out.append(c)
        i += 1


def skip_ws(src, i):
    while src[i] in " \t\r\n":
        i += 1
    return i


def ps_expr(src, i):
    """A single-quoted string, or ( 'a' + "`n" + 'b' ... ). Returns (value, next index)."""
    i = skip_ws(src, i)
    if src[i] == "'":
        return ps_string(src, i)
    assert src[i] == "(", src[i:i + 40]
    i += 1
    parts = []
    while True:
        i = skip_ws(src, i)
        if src[i] == ")":
            return "".join(parts), i + 1
        if src[i] == "+":
            i += 1
            continue
        if src[i] == "'":
            s, i = ps_string(src, i)
            parts.append(s)
        elif src.startswith('"`n"', i):
            parts.append("\n")
            i += 4
        else:
            raise SyntaxError("unexpected token in replacement: " + src[i:i + 40])


def dotnet_replacement(rep):
    """.NET replacement ($1, $$) -> function for re.sub."""
    tokens = re.split(r"(\$\$|\$\d+)", rep)

    def fn(m):
        out = []
        for t in tokens:
            if t == "$$":
                out.append("$")
            elif re.fullmatch(r"\$\d+", t):
                out.append(m.group(int(t[1:])) or "")
            else:
                out.append(t)
        return "".join(out)
    return fn


def parse_blocks(src):
    """[(flag or None, name, marker, [(regex, replacement, what), ...]), ...]"""
    flags = [(m.start(), m.group(1)) for m in re.finditer(r"^if \(\$(\w+)\) \{", src, re.M)]
    blocks = []
    for m in re.finditer(r"^Edit-Sub '([^']+)' '([^']+)' \{", src, re.M):
        start = m.end()
        end = src.index("\n}", start)
        body = src[start:end]
        subs = []
        for s in re.finditer(r"Sub1 \$c ", body):
            j = s.end()
            regex, j = ps_string(body, skip_ws(body, j))
            rep, j = ps_expr(body, j)
            what, j = ps_string(body, skip_ws(body, j))
            subs.append((regex, rep, what))
        if not subs:
            raise SyntaxError(f"Edit-Sub {m.group(1)}: no Sub1")
        flag = None
        for pos, name in flags:
            if pos < m.start():
                flag = name
        blocks.append((flag, m.group(1), m.group(2), subs))
    return blocks


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dpc-guard", action="store_true")
    ap.add_argument("--hoplat", action="store_true")
    a = ap.parse_args()
    enabled = {None, *(["DpcGuard"] if a.dpc_guard else []), *(["Hoplat"] if a.hoplat else [])}

    src = open(PS1, encoding="utf-8").read()
    files = sorted(glob.glob(os.path.join(GEN, "recomp_*.c")))
    if not files:
        sys.exit("no generated code in " + GEN)
    cache = {}

    def file_for(name):
        pat = f"void {name}(void)"
        hits = []
        for f in files:
            if f not in cache:
                with open(f, encoding="utf-8", newline="") as h:
                    cache[f] = h.read()
            if pat in cache[f]:
                hits.append(f)
        return hits

    for flag, name, marker, subs in parse_blocks(src):
        if flag not in enabled:
            continue
        hits = file_for(name)
        if not hits:
            sys.exit(f"FATAL: {name} not found in generated code")
        f = hits[0]
        c = cache[f]
        if marker in c:
            print(f"{name} : already patched ({marker})")
            continue
        for regex, rep, what in subs:
            n = len(re.findall(regex, c))
            if n != 1:
                sys.exit(f"FATAL: anchor '{what}' matched {n} times, expected 1")
            c = re.sub(regex, dotnet_replacement(rep), c)
        cache[f] = c
        with open(f, "w", encoding="utf-8", newline="") as h:
            h.write(c)
        print(f"{name} : patched in {os.path.basename(f)}")

    for marker in ("mvc2_cancel_completed", "recomp_kick_fast", "mvc2_kick_put"):
        if not any(marker in cache.get(f, "") or marker in open(f, encoding="utf-8").read() for f in files):
            sys.exit(f"FATAL: generated code is not patched ({marker} missing)")


if __name__ == "__main__":
    main()
