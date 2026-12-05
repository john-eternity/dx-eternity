#!/usr/bin/env python3
"""Release signing helper for the DevilutionX: Eternity launcher.   (pip install cryptography)

  --keygen [--key private.key]
        Create a local raw 32-byte Ed25519 private key (refuses to overwrite) and print the
        `kReleasePublicKey[32]` array to paste into src/public_key.hpp. NEVER commit the key.

  --dir STAGING_DIR --key private.key --version 1.2.3 --notes patchnotes.txt [--out .]
        Hash every file in STAGING_DIR, write manifest.json (URLs:
        https://github.com/john-diablo/dx-eternity-releases/releases/download/v<ver>/<file>)
        and manifest.json.sig (raw 64-byte Ed25519 signature over the exact manifest bytes).

Upload manifest.json, manifest.json.sig and all staged files to the GitHub release tagged v<ver>.
Sub-folder files use flat asset names ('/' -> '__'); the manifest keeps the real relative path.
STAGING_DIR/launcher.exe (override: --launcher-name) becomes the manifest's "launcher" entry.
"""
import argparse, hashlib, json, os, sys, urllib.parse

from cryptography.hazmat.primitives import serialization as ser
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey

REPO = "john-diablo/dx-eternity-releases"
PROTECTED = {"diabdat.mpq", "hellfire.mpq", "diablo.ini", "launcher.ini", "hfmonk.mpq", "hfmusic.mpq",
             "hfvoice.mpq", "hfbard.mpq", "hfbarb.mpq", "spawn.mpq", "manifest.json", "manifest.json.sig"}
PROTECTED_EXT = (".sv", ".hsv", ".ini", ".tmp", ".old")


def pub_bytes(priv):
    return priv.public_key().public_bytes(ser.Encoding.Raw, ser.PublicFormat.Raw)


def load_key(path):
    raw = open(path, "rb").read()
    if len(raw) != 32:
        sys.exit(f"{path}: expected a raw 32-byte private key, got {len(raw)} bytes")
    return Ed25519PrivateKey.from_private_bytes(raw)


def cmd_keygen(a):
    path = a.key or "private.key"
    if os.path.exists(path):
        sys.exit(f"refusing to overwrite existing {path}")
    k = Ed25519PrivateKey.generate()
    seed = k.private_bytes(ser.Encoding.Raw, ser.PrivateFormat.Raw, ser.NoEncryption())
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_BINARY", 0), 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(seed)
    pub = pub_bytes(k)
    print(f"Wrote {path} (32 raw bytes). Keep it SECRET and backed up; never commit it.\n")
    print("Paste into src/public_key.hpp:\n")
    rows = [", ".join(f"0x{b:02x}" for b in pub[i:i + 16]) for i in (0, 16)]
    print("constexpr uint8_t kReleasePublicKey[32] = {\n    " + ",\n    ".join(rows) + "};")


def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def cmd_build(a):
    for need in ("key", "version", "notes"):
        if not getattr(a, need):
            sys.exit(f"--{need} is required with --dir")
    root = os.path.abspath(a.dir)
    if not os.path.isdir(root):
        sys.exit(f"staging dir not found: {root}")
    ver = a.version.lstrip("v")
    base = f"https://github.com/{REPO}/releases/download/v{ver}"
    notes = open(a.notes, encoding="utf-8").read().replace("\r\n", "\n")
    key = load_key(a.key)

    files, launcher = [], None
    for dp, _, names in os.walk(root):
        for n in names:
            full = os.path.join(dp, n)
            rel = os.path.relpath(full, root).replace(os.sep, "/")
            low = rel.lower()
            if any(ord(c) < 0x20 or ord(c) > 0x7e or c in '<>:"|?*\\' for c in rel):
                sys.exit(f"unsupported character in path: {rel}")
            if low == a.launcher_name.lower():
                launcher = {"size": os.path.getsize(full), "sha256": sha256_file(full),
                            "url": f"{base}/{urllib.parse.quote(rel)}"}
                continue
            if low.rsplit("/", 1)[-1] in PROTECTED or low.endswith(PROTECTED_EXT):
                print(f"skipping protected/ignored file: {rel}")
                continue
            files.append({"path": rel, "size": os.path.getsize(full), "sha256": sha256_file(full),
                          "url": f"{base}/{urllib.parse.quote(rel.replace('/', '__'))}"})
    if not files and not launcher:
        sys.exit("staging dir contains no publishable files")
    files.sort(key=lambda f: f["path"].lower())
    m = {"schema": 1, "version": ver, "patchnotes": notes, "files": files}
    if launcher:
        m["launcher"] = launcher
    data = json.dumps(m, indent=2, ensure_ascii=True).encode("utf-8")
    sig = key.sign(data)
    assert len(sig) == 64
    os.makedirs(a.out, exist_ok=True)
    with open(os.path.join(a.out, "manifest.json"), "wb") as f:
        f.write(data)
    with open(os.path.join(a.out, "manifest.json.sig"), "wb") as f:
        f.write(sig)
    print(f"Wrote manifest.json ({len(files)} files, launcher={'yes' if launcher else 'no'}) and manifest.json.sig (64 bytes) to {a.out}")
    print("Public key for this signature:", pub_bytes(key).hex())


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--keygen", action="store_true")
    p.add_argument("--dir")
    p.add_argument("--key")
    p.add_argument("--version")
    p.add_argument("--notes")
    p.add_argument("--out", default=".")
    p.add_argument("--launcher-name", default="launcher.exe")
    a = p.parse_args()
    if a.keygen:
        cmd_keygen(a)
    elif a.dir:
        cmd_build(a)
    else:
        p.error("use --keygen or --dir ...")


if __name__ == "__main__":
    main()
