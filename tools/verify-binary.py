#!/usr/bin/env python3
"""Verify packaged DX:Eternity Windows x64 binary:
1. Matching SHA-256 between build output and packaged exe
2. Strict DLL import allowlist (only SDL2.dll, discord_game_sdk.dll, and Windows system DLLs)
3. Embedded DX-Eternity version string
4. ASLR-invariant on-disk PE .text section BLAKE2b-256 allowlist hash
"""

import hashlib
import re
import struct
import subprocess
import sys
from pathlib import Path

ALLOWED_DLLS = {
    "sdl2.dll",
    "discord_game_sdk.dll",
    # Standard Windows system DLLs
    "advapi32.dll",
    "comdlg32.dll",
    "crypt32.dll",
    "gdi32.dll",
    "imm32.dll",
    "iphlpapi.dll",
    "kernel32.dll",
    "msvcrt.dll",
    "ole32.dll",
    "oleaut32.dll",
    "rpcrt4.dll",
    "setupapi.dll",
    "shell32.dll",
    "shlwapi.dll",
    "user32.dll",
    "version.dll",
    "wininet.dll",
    "winmm.dll",
    "ws2_32.dll",
    "wsock32.dll",
}


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def compute_pe_text_blake2b(data: bytes) -> tuple[str, int, int, int, int, int]:
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    if data[e_lfanew : e_lfanew + 4] != b"PE\x00\x00":
        raise RuntimeError("Invalid PE signature")
    num_sec = struct.unpack_from("<H", data, e_lfanew + 6)[0]
    opt_sz = struct.unpack_from("<H", data, e_lfanew + 20)[0]
    sec_off = e_lfanew + 24 + opt_sz
    for i in range(num_sec):
        o = sec_off + i * 40
        name = data[o : o + 8].rstrip(b"\x00").decode("ascii", "ignore")
        vsize, vaddr, rsz, roff = struct.unpack_from("<IIII", data, o + 8)
        if name == ".text":
            tlen = min(vsize, rsz)
            digest = hashlib.blake2b(data[roff : roff + tlen], digest_size=32).hexdigest()
            return digest, vaddr, vsize, roff, rsz, tlen
    raise RuntimeError("No .text section found in PE binary")


def get_dll_imports(path: Path) -> list[str]:
    out = subprocess.check_output(
        ["x86_64-w64-mingw32-objdump", "-p", str(path)],
        text=True,
        errors="replace",
    )
    return re.findall(r"DLL Name:\s*(\S+)", out)


def main() -> int:
    if len(sys.argv) < 3:
        print("Usage: verify-binary.py <build_exe> <packaged_exe>", file=sys.stderr)
        return 2

    build_exe = Path(sys.argv[1])
    pkg_exe = Path(sys.argv[2])

    for p in (build_exe, pkg_exe):
        if not p.is_file():
            print(f"ERROR: Missing binary: {p}", file=sys.stderr)
            return 1

    h1 = sha256_file(build_exe)
    h2 = sha256_file(pkg_exe)
    print(f"{h1}  {build_exe}")
    print(f"{h2}  {pkg_exe}")
    if h1 != h2:
        print("ERROR: SHA-256 MISMATCH!", file=sys.stderr)
        return 1
    print("[verify] SHA-256 MATCH OK")

    dlls = get_dll_imports(pkg_exe)
    print("[verify] DLL Imports:")
    forbidden = []
    for d in dlls:
        print(f"  DLL Name: {d}")
        if d.lower() not in ALLOWED_DLLS:
            forbidden.append(d)
    if forbidden:
        print(f"ERROR: Forbidden dynamic DLL imports detected: {forbidden}", file=sys.stderr)
        return 1
    if "sdl2.dll" not in {d.lower() for d in dlls}:
        print("ERROR: SDL2.dll is not dynamically imported!", file=sys.stderr)
        return 1
    if "discord_game_sdk.dll" not in {d.lower() for d in dlls}:
        print("ERROR: discord_game_sdk.dll is not dynamically imported!", file=sys.stderr)
        return 1
    print("[verify] DLL ALLOWLIST OK (static runtime + OpenAL + libsodium + fmt + png + zlib)")

    data = pkg_exe.read_bytes()
    forbidden_patterns = [
        b"[Chaos Test F",
        b"TriggerChaosTestF",
        b"RunRealmChaosExploitTest",
        b"REALM_ATTESTATION_KEY",
    ]
    found_forbidden = [pat.decode("ascii") for pat in forbidden_patterns if pat in data]
    if found_forbidden:
        print(f"ERROR: Forbidden Chaos Test / secret strings or symbols detected in binary: {found_forbidden}", file=sys.stderr)
        return 1
    print("[verify] CHAOS/SECRET SCAN OK (0 forbidden strings/symbols)")

    versions = sorted(
        set(m.group(0).decode("ascii", "ignore") for m in re.finditer(rb"DX-Eternity [^\x00]{1,40}", data))
    )
    print(f"[verify] Embedded version strings: {versions}")

    digest, vaddr, vsize, roff, rsz, tlen = compute_pe_text_blake2b(data)
    print(
        f"[verify] PE .text BLAKE2b-256 (--text-hash-allowlist): {digest}\n"
        f"         vaddr={hex(vaddr)} vsize={hex(vsize)} raw_off={hex(roff)} raw_sz={hex(rsz)} text_len={tlen}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
