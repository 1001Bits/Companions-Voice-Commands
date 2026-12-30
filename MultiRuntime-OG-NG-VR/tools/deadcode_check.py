#!/usr/bin/env python3
"""Report functions declared in the plugin's headers that nothing ever calls.

Why this exists: `IsRecruitedCompanion()` was written as a safety gate, exported
in CompanionCall.h, and never called from anywhere. Nothing flagged it, so
`DoFollow` recruited any companion the listener named — including story-locked
ones — until it was found by hand. A zero-call-site safety function is invisible
in review precisely because the code reads as though the check exists.

The check is deliberately simple: every public function here is invoked through
its namespace (`CompanionCall::Run`, `PluginLifetime::Active`, ...), so counting
qualified references across the .cpp files is enough to spot an orphan.

Usage:
    python tools/deadcode_check.py [--src DIR]

Exit status is 1 when something is unused, so it can gate a build or CI step:
    cmake --build build --target deadcode
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

# Entry points called by the loader or the engine, never by our own code.
ALLOWLIST = {
    "F4SEPlugin_Query",
    "F4SEPlugin_Load",
    "F4SEPlugin_Version",
    "DllMain",
}

NAMESPACE_RE = re.compile(r"^\s*namespace\s+([A-Za-z_][A-Za-z0-9_]*)\s*$")
# A declaration line: ends in ");", has a parameter list, isn't a definition.
DECL_RE = re.compile(
    r"^\s+(?:[A-Za-z_][\w:<>,*&\s]*?)\s[*&]?\s*([A-Za-z_]\w*)\s*\([^;{]*\)\s*(?:const\s*)?;\s*$"
)


def declarations(header: Path) -> list[tuple[str, str, int]]:
    """Yield (namespace, function, line_no) for each function declared in a header."""
    out: list[tuple[str, str, int]] = []
    namespace = ""
    for n, raw in enumerate(header.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
        line = raw.split("//", 1)[0]
        if not line.strip():
            continue
        m = NAMESPACE_RE.match(line)
        if m:
            namespace = m.group(1)
            continue
        m = DECL_RE.match(line)
        if m and namespace:
            name = m.group(1)
            if name not in ALLOWLIST:
                out.append((namespace, name, n))
    return out


def is_used(ns: str, fn: str, bodies: dict[Path, str]) -> bool:
    """True if `fn` is called anywhere — qualified, or unqualified inside its own namespace.

    Callers outside the namespace always write `NS::fn`. Inside the namespace's
    own translation unit the call is unqualified, and the definition itself also
    matches, so there it takes two or more occurrences to count as used.
    """
    qualified = f"{ns}::{fn}"
    if any(qualified in text for text in bodies.values()):
        return True
    call_re = re.compile(rf"\b{re.escape(fn)}\s*\(")
    for text in bodies.values():
        if f"namespace {ns}" not in text:
            continue
        if len(call_re.findall(text)) >= 2:   # definition + at least one call
            return True
    return False


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default=str(Path(__file__).resolve().parent.parent / "src"),
                    help="directory holding the plugin's .h/.cpp files")
    args = ap.parse_args()

    src = Path(args.src)
    if not src.is_dir():
        print(f"deadcode: no such directory: {src}", file=sys.stderr)
        return 2

    bodies = {p: p.read_text(encoding="utf-8", errors="replace") for p in sorted(src.glob("*.cpp"))}

    unused: list[tuple[str, str, Path, int]] = []
    checked = 0
    for header in sorted(src.glob("*.h")):
        for ns, fn, line in declarations(header):
            checked += 1
            if is_used(ns, fn, bodies):
                continue
            unused.append((ns, fn, header, line))

    if not unused:
        print(f"deadcode: OK — {checked} declared function(s), all referenced")
        return 0

    print(f"deadcode: {len(unused)} of {checked} declared function(s) have no call site\n")
    for ns, fn, header, line in unused:
        print(f"  {header.name}:{line}  {ns}::{fn}")
    print("\nRemove them, or wire them up if they were meant to guard something.")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
