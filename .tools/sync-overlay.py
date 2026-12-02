#!/usr/bin/env python3
"""Sync DX:Eternity overlay directories (Source/, 3rdParty/stb/) into work_cache/devilutionx/
without perturbing mtimes of unchanged files so Ninja incremental builds stay fast."""

import os
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DST_ROOT = ROOT / "work_cache" / "devilutionx"
OVERLAY_DIRS = [
    ("Source", "Source"),
    (os.path.join("3rdParty", "stb"), os.path.join("3rdParty", "stb")),
    (os.path.join("Packaging", "windows"), os.path.join("Packaging", "windows")),
]


def sync_dir(src_rel: str, dst_rel: str) -> tuple[int, int]:
    src_base = ROOT / src_rel
    dst_base = DST_ROOT / dst_rel
    if not src_base.is_dir():
        return (0, 0)
    updated = 0
    total = 0
    for dirpath, _, filenames in os.walk(src_base):
        rel_dir = Path(dirpath).relative_to(src_base)
        target_dir = dst_base / rel_dir
        target_dir.mkdir(parents=True, exist_ok=True)
        for fname in filenames:
            src_file = Path(dirpath) / fname
            dst_file = target_dir / fname
            total += 1
            src_bytes = src_file.read_bytes()
            if dst_file.is_file():
                try:
                    if dst_file.read_bytes() == src_bytes:
                        continue
                except OSError:
                    pass
            shutil.copy2(src_file, dst_file)
            updated += 1
    return (updated, total)


def verify_parity(src_rel: str, dst_rel: str) -> list[str]:
    src_base = ROOT / src_rel
    dst_base = DST_ROOT / dst_rel
    diffs: list[str] = []
    if not src_base.is_dir():
        return diffs
    for dirpath, _, filenames in os.walk(src_base):
        rel_dir = Path(dirpath).relative_to(src_base)
        for fname in filenames:
            src_file = Path(dirpath) / fname
            dst_file = dst_base / rel_dir / fname
            if not dst_file.is_file():
                diffs.append(f"MISSING: {dst_rel}/{rel_dir}/{fname}")
            elif src_file.read_bytes() != dst_file.read_bytes():
                diffs.append(f"DIFF: {dst_rel}/{rel_dir}/{fname}")
    return diffs


def main() -> int:
    if not DST_ROOT.is_dir():
        print(f"ERROR: Base DevilutionX tree not found at {DST_ROOT}", file=sys.stderr)
        return 1

    check_only = "--check" in sys.argv
    if not check_only:
        total_updated = 0
        total_files = 0
        for s, d in OVERLAY_DIRS:
            u, t = sync_dir(s, d)
            total_updated += u
            total_files += t
        print(f"[overlay] synced {total_updated}/{total_files} changed files into {DST_ROOT}")

    all_diffs: list[str] = []
    for s, d in OVERLAY_DIRS:
        all_diffs.extend(verify_parity(s, d))

    if all_diffs:
        print("PARITY FAILED:", file=sys.stderr)
        for line in all_diffs:
            print(f"  {line}", file=sys.stderr)
        return 1

    print("[overlay] PARITY OK (0 diffs)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
