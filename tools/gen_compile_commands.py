#!/usr/bin/env python3
"""Generate compile_commands.json for clangd and other LSP/static-analysis tools.

Usage:
  make compile_commands
  python tools/gen_compile_commands.py [--sdcc sdcc]
"""

import argparse
import json
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def sdcc_include_dirs(sdcc: str) -> list[str]:
    """Query SDCC for its mcs51 system include directories."""
    proc = subprocess.run(
        [sdcc, "-mmcs51", "--print-search-dirs"],
        check=True,
        capture_output=True,
        text=True,
    )
    dirs: list[str] = []
    in_includedir = False
    for raw in proc.stdout.splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.endswith(":") and not (len(line) == 2 and line[1] == ":"):
            in_includedir = line == "includedir:"
            continue
        if in_includedir:
            resolved = Path(line).resolve()
            if resolved.is_dir():
                posix = resolved.as_posix()
                if posix not in dirs:
                    dirs.append(posix)
    if not dirs:
        raise RuntimeError(f"Could not discover include directories from '{sdcc} --print-search-dirs'")
    return dirs


def build_entries(sdcc_incs: list[str], defines: list[str]) -> list[dict[str, object]]:
    """Build compile_commands.json entries for firmware, hwtest, and host tools."""
    root_str = ROOT.as_posix()
    fw_base = [
        "clang",
        "--target=avr",
        "-ffreestanding",
        "-std=c11",
        "-nostdinc",
        "-Isrc",
    ]
    fw_base.extend(f"-D{d}" for d in defines)
    for inc in sdcc_incs:
        fw_base.extend(["-isystem", inc])
    fw_base.extend(["-include", "tools/_clangd_sdcc.h"])

    entries: list[dict[str, object]] = []
    fw_files = sorted(
        [*ROOT.glob("src/*.c"), *ROOT.glob("src/hal/*.c"), *ROOT.glob("src/board/*.c"), *ROOT.glob("hwtest/*.c")],
        key=lambda p: p.relative_to(ROOT).as_posix(),
    )
    for path in fw_files:
        rel = path.relative_to(ROOT).as_posix()
        entries.append({
            "directory": root_str,
            "file": rel,
            "arguments": [*fw_base, "-c", rel],
        })

    host_file = ROOT / "tools" / "preview.c"
    if host_file.is_file():
        rel = host_file.relative_to(ROOT).as_posix()
        entries.append({
            "directory": root_str,
            "file": rel,
            "arguments": [
                "clang",
                "-std=c11",
                "-Wall",
                "-Isrc",
                "-D_CRT_SECURE_NO_WARNINGS",
                "-D__xdata=",
                "-D__data=",
                "-D__code=",
                "-D__at(x)=",
                *[f"-D{d}" for d in defines],
                "-c",
                rel,
            ],
        })
    return entries


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdcc", default="sdcc", help="Path or command name for SDCC")
    parser.add_argument("-D", "--define", action="append", default=[], dest="defines",
                        help="preprocessor define for the board profile (repeatable)")
    parser.add_argument("-o", "--output", default=str(ROOT / "compile_commands.json"))
    args = parser.parse_args()

    try:
        sdcc_incs = sdcc_include_dirs(args.sdcc)
    except (OSError, subprocess.CalledProcessError, RuntimeError) as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 1

    entries = build_entries(sdcc_incs, args.defines)
    out_path = Path(args.output)
    out_path.write_text(json.dumps(entries, indent=2) + "\n", encoding="utf-8")
    print(f"wrote {out_path.relative_to(ROOT).as_posix()} ({len(entries)} entries)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
