#!/usr/bin/env python3
"""
Automated test suite for PSX2CTR Phase 3 OTA signing & verification.
Tests:
  1. ota_sign.py RFC 8032 self-test
  2. keygen -> sign-runner -> sign-hooks -> verify (valid passes)
  3. Tampered manifest JSON rejected
  4. Tampered artifact binary SHA-256 rejected
  5. Wrong Ed25519 public key rejected
  6. C Ed25519 + pal_ota_verify.c test harness (if a host C compiler is available)
"""

import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

TESTS_DIR = Path(__file__).resolve().parent
SDK_DIR = TESTS_DIR.parent
TOOLS_DIR = SDK_DIR / "tools"
OTA_SIGN = TOOLS_DIR / "ota_sign.py"


def run(cmd: list[str], expect_ok: bool = True) -> subprocess.CompletedProcess:
    proc = subprocess.run(cmd, capture_output=True, text=True)
    if expect_ok and proc.returncode != 0:
        raise AssertionError(f"Command failed ({proc.returncode}): {cmd}\nSTDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}")
    if not expect_ok and proc.returncode == 0:
        raise AssertionError(f"Command unexpectedly succeeded: {cmd}\nSTDOUT:\n{proc.stdout}")
    return proc


def main() -> int:
    py = sys.executable

    print("[1/6] RFC 8032 Ed25519 selftest...")
    run([py, str(OTA_SIGN), "selftest"])

    with tempfile.TemporaryDirectory() as td:
        tmp = Path(td)
        priv = tmp / "priv.key"
        pub = tmp / "pub.key"
        priv2 = tmp / "priv2.key"
        pub2 = tmp / "pub2.key"

        print("[2/6] keygen + sign-runner + sign-hooks + verify...")
        run([py, str(OTA_SIGN), "keygen", "--out-priv", str(priv), "--out-pub", str(pub)])
        run([py, str(OTA_SIGN), "keygen", "--out-priv", str(priv2), "--out-pub", str(pub2)])

        # Dummy artifacts
        f_3dsx = tmp / "runner.3dsx"
        f_cia = tmp / "runner.cia"
        f_hooks = tmp / "hooks.p2c"
        f_3dsx.write_bytes(b"3DSX_MOCK_BINARY_" * 256)
        f_cia.write_bytes(b"CIA_MOCK_BINARY_" * 256)
        f_hooks.write_bytes(b"P2CF_MOCK_HOOKS_" * 128)

        r_out = tmp / "runner_rel"
        h_out = tmp / "hooks_rel"
        run([
            py, str(OTA_SIGN), "sign-runner",
            "--key", str(priv),
            "--version", "1.2.0",
            "--abi-major", "1",
            "--abi-minor", "0",
            "--3dsx", str(f_3dsx),
            "--3dsx-url", "https://example.invalid/runner.3dsx",
            "--cia", str(f_cia),
            "--cia-url", "https://example.invalid/runner.cia",
            "--notes", "Automated test release",
            "--out-dir", str(r_out),
        ])
        run([
            py, str(OTA_SIGN), "sign-hooks",
            "--key", str(priv),
            "--game-id", "spyro",
            "--version", "1.0.1",
            "--abi-major", "1",
            "--min-runner", "1.0.0",
            "--hooks", str(f_hooks),
            "--hooks-url", "https://example.invalid/hooks.p2c",
            "--notes", "Spyro test hooks",
            "--out-dir", str(h_out),
        ])

        # Valid verify (with artifact SHA-256 check)
        run([py, str(OTA_SIGN), "verify", "--pub", str(pub), "--manifest", str(r_out / "manifest.json"), "--check-files", str(tmp)])
        run([py, str(OTA_SIGN), "verify", "--pub", str(pub), "--manifest", str(h_out / "manifest.json"), "--check-files", str(tmp)])

        print("[3/6] Tampered manifest JSON must be rejected...")
        tampered = tmp / "tampered.json"
        raw = (r_out / "manifest.json").read_bytes()
        tampered.write_bytes(raw.replace(b"1.2.0", b"1.2.9"))
        run([py, str(OTA_SIGN), "verify", "--pub", str(pub), "--manifest", str(tampered), "--sig", str(r_out / "manifest.sig")], expect_ok=False)

        print("[4/6] Wrong public key must be rejected...")
        run([py, str(OTA_SIGN), "verify", "--pub", str(pub2), "--manifest", str(r_out / "manifest.json")], expect_ok=False)

        print("[5/6] Tampered binary SHA-256 must be rejected...")
        f_hooks_orig = f_hooks.read_bytes()
        f_hooks.write_bytes(f_hooks_orig[:-1] + bytes([f_hooks_orig[-1] ^ 0xFF]))
        run([py, str(OTA_SIGN), "verify", "--pub", str(pub), "--manifest", str(h_out / "manifest.json"), "--check-files", str(tmp)], expect_ok=False)
        f_hooks.write_bytes(f_hooks_orig)

        print("[6/6] C Ed25519 + pal_ota_verify.c host test...")
        cc = shutil.which("gcc") or shutil.which("clang") or shutil.which("cc")
        if cc:
            c_bin = tmp / ("test_ota_c.exe" if sys.platform == "win32" else "test_ota_c")
            loader_dir = SDK_DIR / "platform" / "3ds" / "loader"
            run([
                cc, "-O2", "-Wall", "-Wextra",
                f"-I{loader_dir}",
                str(TESTS_DIR / "test_ota_c.c"),
                str(loader_dir / "pal_ed25519.c"),
                str(loader_dir / "pal_ota_verify.c"),
                "-o", str(c_bin),
            ])
            proc = run([
                str(c_bin),
                pub.read_text(encoding="utf-8").strip(),
                str(r_out / "manifest.json"),
                str(r_out / "manifest.sig"),
                str(h_out / "manifest.json"),
                str(h_out / "manifest.sig"),
            ])
            print(proc.stdout.strip())
        else:
            print("  (No host C compiler in PATH; skipping host C compile — verify via 3DS ARMv6K test)")

    print("ALL OTA TESTS PASSED!")
    return 0


if __name__ == "__main__":
    sys.exit(main())
