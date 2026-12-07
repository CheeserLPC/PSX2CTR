#!/usr/bin/env python3
"""
PSX2CTR OTA Release Manifest Signing & Verification Tool (RFC 8032 Ed25519).

Zero third-party dependencies (uses Python stdlib hashlib/os/json only).

Subcommands:
  keygen       Generate a new Ed25519 keypair (seed + public key)
  sign-runner  Create and sign a Runner release manifest (manifest.json + manifest.sig)
  sign-hooks   Create and sign a per-game hooks.p2c manifest (manifest.json + manifest.sig)
  verify       Verify manifest.json against manifest.sig and a public key
  selftest     Verify Ed25519 implementation against official RFC 8032 test vectors
"""

import argparse
import hashlib
import json
import os
import secrets
import sys
from pathlib import Path
from typing import Optional, Tuple

# ============================================================================
# Pure-Python RFC 8032 Ed25519 (Ed25519ph=False, pure Ed25519)
# ============================================================================

_P = (1 << 255) - 19
_L = (1 << 252) + 27742317777372353535851937790883648493
_D = (-121665 * pow(121666, _P - 2, _P)) % _P
_I = pow(2, (_P - 1) // 4, _P)


def _sha512(data: bytes) -> bytes:
    return hashlib.sha512(data).digest()


def _xrecover(y: int) -> int:
    xx = (y * y - 1) * pow(_D * y * y + 1, _P - 2, _P) % _P
    x = pow(xx, (_P + 3) // 8, _P)
    if (x * x - xx) % _P != 0:
        x = (x * _I) % _P
    if x % 2 != 0:
        x = _P - x
    return x


_BY = (4 * pow(5, _P - 2, _P)) % _P
_BX = _xrecover(_BY)
_B = (_BX, _BY, 1, (_BX * _BY) % _P)
_IDENT = (0, 1, 1, 0)


def _point_add(P1: Tuple[int, int, int, int], P2: Tuple[int, int, int, int]) -> Tuple[int, int, int, int]:
    X1, Y1, Z1, T1 = P1
    X2, Y2, Z2, T2 = P2
    A = ((Y1 - X1) * (Y2 - X2)) % _P
    B = ((Y1 + X1) * (Y2 + X2)) % _P
    C = (2 * T1 * T2 * _D) % _P
    D = (2 * Z1 * Z2) % _P
    E = (B - A) % _P
    F = (D - C) % _P
    G = (D + C) % _P
    H = (B + A) % _P
    return ((E * F) % _P, (G * H) % _P, (F * G) % _P, (E * H) % _P)


def _point_double(P1: Tuple[int, int, int, int]) -> Tuple[int, int, int, int]:
    X1, Y1, Z1, _ = P1
    A = (X1 * X1) % _P
    B = (Y1 * Y1) % _P
    C = (2 * Z1 * Z1) % _P
    H = (A + B) % _P
    E = (H - ((X1 + Y1) * (X1 + Y1)) % _P) % _P
    G = (A - B) % _P
    F = (C + G) % _P
    return ((E * F) % _P, (G * H) % _P, (F * G) % _P, (E * H) % _P)


def _scalar_mult(s: int, P: Tuple[int, int, int, int]) -> Tuple[int, int, int, int]:
    Q = _IDENT
    while s > 0:
        if s & 1:
            Q = _point_add(Q, P)
        P = _point_double(P)
        s >>= 1
    return Q


def _point_compress(P: Tuple[int, int, int, int]) -> bytes:
    X, Y, Z, _ = P
    zi = pow(Z, _P - 2, _P)
    x = (X * zi) % _P
    y = (Y * zi) % _P
    return (y | ((x & 1) << 255)).to_bytes(32, "little")


def _point_decompress(s: bytes) -> Optional[Tuple[int, int, int, int]]:
    if len(s) != 32:
        return None
    y = int.from_bytes(s, "little")
    sign = y >> 255
    y &= (1 << 255) - 1
    if y >= _P:
        return None
    u = (y * y - 1) % _P
    v = (_D * y * y + 1) % _P
    # x = u * v^3 * (u * v^7)^((p-5)/8) mod p
    v3 = (v * v * v) % _P
    v7 = (v3 * v3 * v) % _P
    x = (u * v3 * pow((u * v7) % _P, (_P - 5) // 8, _P)) % _P
    vx2 = (v * x * x) % _P
    if vx2 == u:
        pass
    elif vx2 == (-u) % _P:
        x = (x * _I) % _P
    else:
        return None
    if x == 0 and sign == 1:
        return None
    if (x & 1) != sign:
        x = _P - x
    return (x, y, 1, (x * y) % _P)


def _clamp_scalar(h: bytes) -> int:
    a = bytearray(h[:32])
    a[0] &= 248
    a[31] &= 63
    a[31] |= 64
    return int.from_bytes(a, "little")


def ed25519_public_key(seed: bytes) -> bytes:
    if len(seed) != 32:
        raise ValueError("Ed25519 private seed must be exactly 32 bytes")
    h = _sha512(seed)
    a = _clamp_scalar(h)
    return _point_compress(_scalar_mult(a, _B))


def ed25519_sign(seed: bytes, msg: bytes) -> bytes:
    if len(seed) != 32:
        raise ValueError("Ed25519 private seed must be exactly 32 bytes")
    h = _sha512(seed)
    a = _clamp_scalar(h)
    prefix = h[32:64]
    pub = _point_compress(_scalar_mult(a, _B))
    r = int.from_bytes(_sha512(prefix + msg), "little") % _L
    R = _point_compress(_scalar_mult(r, _B))
    k = int.from_bytes(_sha512(R + pub + msg), "little") % _L
    S = (r + k * a) % _L
    return R + S.to_bytes(32, "little")


def ed25519_verify(pub: bytes, msg: bytes, sig: bytes) -> bool:
    if len(pub) != 32 or len(sig) != 64:
        return False
    A = _point_decompress(pub)
    if A is None:
        return False
    R_bytes = sig[:32]
    R = _point_decompress(R_bytes)
    if R is None:
        return False
    S = int.from_bytes(sig[32:], "little")
    if S >= _L:
        return False
    k = int.from_bytes(_sha512(R_bytes + pub + msg), "little") % _L
    # Check [S]B == R + [k]A
    lhs = _point_compress(_scalar_mult(S, _B))
    rhs = _point_compress(_point_add(R, _scalar_mult(k, A)))
    return lhs == rhs


# ============================================================================
# Helpers
# ============================================================================

def sha256_file(path: Path) -> Tuple[str, int]:
    h = hashlib.sha256()
    size = 0
    with path.open("rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
            size += len(chunk)
    return h.hexdigest(), size


def load_key_bytes(spec: str, expected_len: int = 32) -> bytes:
    """Load 32-byte hex key from 'env:VAR_NAME', a file path, or raw hex string."""
    raw_str = ""
    if spec.startswith("env:"):
        var_name = spec[4:]
        raw_str = os.environ.get(var_name, "").strip()
        if not raw_str:
            raise ValueError(f"Environment variable {var_name!r} is empty or unset")
    else:
        p = Path(spec)
        if p.exists() and p.is_file():
            raw_str = p.read_text(encoding="utf-8").strip()
        else:
            raw_str = spec.strip()
    try:
        data = bytes.fromhex(raw_str)
    except ValueError as e:
        raise ValueError(f"Invalid hex key ({spec}): {e}") from e
    if len(data) != expected_len:
        raise ValueError(f"Expected {expected_len} bytes, got {len(data)} from {spec}")
    return data


def format_c_pubkey_array(pub: bytes) -> str:
    rows = []
    for i in range(0, 32, 8):
        chunk = ", ".join(f"0x{b:02X}u" for b in pub[i : i + 8])
        rows.append(f"    {chunk},")
    return "{\n" + "\n".join(rows) + "\n}"


def write_signed_manifest(manifest: dict, seed: bytes, out_dir: Path, name: str) -> Tuple[Path, Path]:
    out_dir.mkdir(parents=True, exist_ok=True)
    # Deterministic UTF-8 JSON (compact indentation, trailing newline)
    manifest_bytes = (json.dumps(manifest, indent=2, ensure_ascii=True) + "\n").encode("utf-8")
    sig_bytes = ed25519_sign(seed, manifest_bytes)
    pub = ed25519_public_key(seed)
    assert ed25519_verify(pub, manifest_bytes, sig_bytes), "Internal self-verify failed!"

    m_path = out_dir / f"{name}.json"
    s_path = out_dir / f"{name}.sig"
    m_path.write_bytes(manifest_bytes)
    s_path.write_bytes(sig_bytes)
    return m_path, s_path


# ============================================================================
# CLI Subcommands
# ============================================================================

def cmd_keygen(args: argparse.Namespace) -> int:
    seed = secrets.token_bytes(32)
    pub = ed25519_public_key(seed)

    priv_path = Path(args.out_priv)
    pub_path = Path(args.out_pub)
    priv_path.parent.mkdir(parents=True, exist_ok=True)
    pub_path.parent.mkdir(parents=True, exist_ok=True)

    priv_path.write_text(seed.hex() + "\n", encoding="utf-8")
    pub_path.write_text(pub.hex() + "\n", encoding="utf-8")

    print(f"Private seed written to: {priv_path}  (KEEP SECRET! Add to GitHub Secrets as OTA_SIGNING_KEY)")
    print(f"Public key written to  : {pub_path}")
    print(f"Public key hex         : {pub.hex()}")
    print(f"Makefile override      : OTA_DEV_PUBKEY={pub.hex()}")
    if args.c_header:
        hdr = Path(args.c_header)
        hdr.parent.mkdir(parents=True, exist_ok=True)
        hdr.write_text(
            "/* Auto-generated by tools/ota_sign.py keygen */\n"
            f"#define PAL_OTA_PUBKEY_HEX \"{pub.hex()}\"\n"
            f"static const uint8_t kOtaPubKey[32] = {format_c_pubkey_array(pub)};\n",
            encoding="utf-8",
        )
        print(f"C header written to    : {hdr}")
    return 0


def cmd_sign_runner(args: argparse.Namespace) -> int:
    seed = load_key_bytes(args.key, 32)
    sha_3dsx, size_3dsx = sha256_file(Path(args.file_3dsx))
    sha_cia, size_cia = sha256_file(Path(args.file_cia))

    manifest = {
        "kind": "runner",
        "version": args.version.lstrip("v"),
        "abi_major": int(args.abi_major),
        "abi_minor": int(args.abi_minor),
        "runner_3dsx": {
            "url": args.url_3dsx,
            "sha256": sha_3dsx,
            "size": size_3dsx,
        },
        "runner_cia": {
            "url": args.url_cia,
            "sha256": sha_cia,
            "size": size_cia,
        },
        "notes": args.notes or "",
    }

    m_path, s_path = write_signed_manifest(manifest, seed, Path(args.out_dir), args.name)
    print(f"Signed Runner manifest v{manifest['version']} (ABI {manifest['abi_major']}.{manifest['abi_minor']}):")
    print(f"  manifest : {m_path} ({m_path.stat().st_size} bytes)")
    print(f"  signature: {s_path} ({s_path.stat().st_size} bytes)")
    print(f"  3dsx     : {size_3dsx} bytes  sha256={sha_3dsx[:16]}...")
    print(f"  cia      : {size_cia} bytes  sha256={sha_cia[:16]}...")
    return 0


def cmd_sign_hooks(args: argparse.Namespace) -> int:
    seed = load_key_bytes(args.key, 32)
    sha_hooks, size_hooks = sha256_file(Path(args.hooks))

    manifest = {
        "kind": "hooks",
        "game_id": args.game_id,
        "version": args.version.lstrip("v"),
        "abi_major": int(args.abi_major),
        "min_runner_version": args.min_runner.lstrip("v"),
        "hooks_p2c": {
            "url": args.hooks_url,
            "sha256": sha_hooks,
            "size": size_hooks,
        },
        "notes": args.notes or "",
    }

    m_path, s_path = write_signed_manifest(manifest, seed, Path(args.out_dir), args.name)
    print(f"Signed Hooks manifest '{args.game_id}' v{manifest['version']} (ABI {manifest['abi_major']}):")
    print(f"  manifest : {m_path} ({m_path.stat().st_size} bytes)")
    print(f"  signature: {s_path} ({s_path.stat().st_size} bytes)")
    print(f"  hooks.p2c: {size_hooks} bytes  sha256={sha_hooks[:16]}...")
    return 0


def cmd_verify(args: argparse.Namespace) -> int:
    pub = load_key_bytes(args.pub, 32)
    m_path = Path(args.manifest)
    s_path = Path(args.sig) if args.sig else m_path.with_suffix(".sig")

    m_bytes = m_path.read_bytes()
    s_bytes = s_path.read_bytes()

    if not ed25519_verify(pub, m_bytes, s_bytes):
        print(f"FAIL: Ed25519 signature verification failed for {m_path}", file=sys.stderr)
        return 1

    data = json.loads(m_bytes.decode("utf-8"))
    print(f"PASS: Ed25519 signature valid for {m_path} (kind={data.get('kind')}, version={data.get('version')})")

    if args.check_files:
        base = Path(args.check_files)
        for field, default_name in (("runner_3dsx", "runner.3dsx"), ("runner_cia", "runner.cia"), ("hooks_p2c", "hooks.p2c")):
            if field in data and isinstance(data[field], dict):
                entry = data[field]
                fname = Path(entry["url"]).name or default_name
                fpath = base / fname
                if not fpath.exists():
                    print(f"FAIL: Expected artifact missing: {fpath}", file=sys.stderr)
                    return 1
                actual_sha, actual_size = sha256_file(fpath)
                if actual_sha.lower() != entry["sha256"].lower() or actual_size != int(entry["size"]):
                    print(f"FAIL: Artifact mismatch for {fpath}", file=sys.stderr)
                    return 1
                print(f"PASS: {fname} ({actual_size} bytes, sha256={actual_sha[:16]}...)")
    return 0


def cmd_selftest(_args: argparse.Namespace) -> int:
    # RFC 8032 Section 7.1 Test Vectors 1, 2, 3
    vectors = [
        (
            "9d61b19deffd5a60ba844af492ec2cc44449c5697b326919703bac031cae7f60",
            "d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a",
            "",
            "e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
            "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b",
        ),
        (
            "4ccd089b28ff96da9db6c346ec114e0f5b8a319f35aba624da8cf6ed4fb8a6fb",
            "3d4017c3e843895a92b70aa74d1b7ebc9c982ccf2ec4968cc0cd55f12af4660c",
            "72",
            "92a009a9f0d4cab8720e820b5f642540a2b27b5416503f8fb3762223ebdb69da"
            "085ac1e43e15996e458f3613d0f11d8c387b2eaeb4302aeeb00d291612bb0c00",
        ),
        (
            "c5aa8df43f9f837bedb7442f31dcb7b166d38535076f094b85ce3a2e0b4458f7",
            "fc51cd8e6218a1a38da47ed00230f0580816ed13ba3303ac5deb911548908025",
            "af82",
            "6291d657deec24024827e69c3abe01a30ce548a284743a445e3680d7db5ac3ac"
            "18ff9b538d16f290ae67f760984dc6594a7c15e9716ed28dc027beceea1ec40a",
        ),
    ]
    for i, (sk_hex, pk_hex, msg_hex, sig_hex) in enumerate(vectors, 1):
        sk = bytes.fromhex(sk_hex)
        pk_exp = bytes.fromhex(pk_hex)
        msg = bytes.fromhex(msg_hex)
        sig_exp = bytes.fromhex(sig_hex)

        pk_got = ed25519_public_key(sk)
        assert pk_got == pk_exp, f"Vector {i} pubkey mismatch"
        sig_got = ed25519_sign(sk, msg)
        assert sig_got == sig_exp, f"Vector {i} signature mismatch"
        assert ed25519_verify(pk_exp, msg, sig_exp), f"Vector {i} verify failed"
        # Tamper 1 bit of sig -> must fail
        bad_sig = bytearray(sig_exp)
        bad_sig[0] ^= 0x01
        assert not ed25519_verify(pk_exp, msg, bytes(bad_sig)), f"Vector {i} tampered sig accepted!"
        # Tamper msg -> must fail
        assert not ed25519_verify(pk_exp, msg + b"\x00", sig_exp), f"Vector {i} tampered msg accepted!"

    print("PASS: All 3 RFC 8032 Ed25519 test vectors + tamper checks succeeded.")
    return 0


def main() -> int:
    p = argparse.ArgumentParser(description="PSX2CTR OTA Release Manifest Signing Tool")
    sub = p.add_subparsers(dest="cmd", required=True)

    p_kg = sub.add_parser("keygen", help="Generate Ed25519 keypair")
    p_kg.add_argument("--out-priv", required=True, help="Output private seed file (64 hex chars)")
    p_kg.add_argument("--out-pub", required=True, help="Output public key file (64 hex chars)")
    p_kg.add_argument("--c-header", default=None, help="Optional C header snippet with public key")
    p_kg.set_defaults(func=cmd_keygen)

    p_sr = sub.add_parser("sign-runner", help="Create & sign Runner manifest")
    p_sr.add_argument("--key", required=True, help="Private seed path, hex string, or env:VAR")
    p_sr.add_argument("--version", required=True, help="Runner semver (e.g. 1.0.0)")
    p_sr.add_argument("--abi-major", type=int, default=1)
    p_sr.add_argument("--abi-minor", type=int, default=0)
    p_sr.add_argument("--3dsx", dest="file_3dsx", required=True, help="Path to runner.3dsx")
    p_sr.add_argument("--3dsx-url", dest="url_3dsx", required=True, help="Download URL for runner.3dsx")
    p_sr.add_argument("--cia", dest="file_cia", required=True, help="Path to runner.cia")
    p_sr.add_argument("--cia-url", dest="url_cia", required=True, help="Download URL for runner.cia")
    p_sr.add_argument("--notes", default="", help="Short release notes")
    p_sr.add_argument("--out-dir", required=True, help="Output directory")
    p_sr.add_argument("--name", default="manifest", help="Output base name (default: manifest)")
    p_sr.set_defaults(func=cmd_sign_runner)

    p_sh = sub.add_parser("sign-hooks", help="Create & sign per-game hooks.p2c manifest")
    p_sh.add_argument("--key", required=True, help="Private seed path, hex string, or env:VAR")
    p_sh.add_argument("--game-id", required=True, help="Game ID (e.g. spyro)")
    p_sh.add_argument("--version", required=True, help="Hooks semver (e.g. 1.0.1)")
    p_sh.add_argument("--abi-major", type=int, default=1)
    p_sh.add_argument("--min-runner", default="1.0.0", help="Minimum Runner semver")
    p_sh.add_argument("--hooks", required=True, help="Path to hooks.p2c")
    p_sh.add_argument("--hooks-url", required=True, help="Download URL for hooks.p2c")
    p_sh.add_argument("--notes", default="", help="Short release notes")
    p_sh.add_argument("--out-dir", required=True, help="Output directory")
    p_sh.add_argument("--name", default="manifest", help="Output base name (default: manifest)")
    p_sh.set_defaults(func=cmd_sign_hooks)

    p_vf = sub.add_parser("verify", help="Verify manifest.json + manifest.sig")
    p_vf.add_argument("--pub", required=True, help="Public key path, hex string, or env:VAR")
    p_vf.add_argument("--manifest", required=True, help="Path to manifest.json")
    p_vf.add_argument("--sig", default=None, help="Path to manifest.sig (default: <manifest>.sig)")
    p_vf.add_argument("--check-files", default=None, help="Optional dir containing artifacts to SHA-256 check")
    p_vf.set_defaults(func=cmd_verify)

    p_st = sub.add_parser("selftest", help="Run RFC 8032 Ed25519 self-test")
    p_st.set_defaults(func=cmd_selftest)

    args = p.parse_args()
    return args.func(args)


if __name__ == "__main__":
    sys.exit(main())
