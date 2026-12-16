"""Resolve OpenFGBL build settings and generate the public key table and manifest."""

import hashlib
import os
from pathlib import Path
import shlex
import sys
from tempfile import NamedTemporaryFile


SWITCHES = (
    "REQUIRE_OTA0006_SIGNATURE",
    "REQUIRE_APCX_SIGNATURES",
    "DISALLOW_OTA0005_FGBL",
    "DISALLOW_OTA0006_FGBL",
)


def local_config():
    path = Path("config.local")
    settings = {}
    if not path.exists() and not path.is_symlink():
        return settings
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip() or line.lstrip().startswith("#"):
            continue
        name, sep, value = line.partition("=")
        name = name.strip()
        if not sep or name not in ("PUBLIC_KEYS", *SWITCHES):
            raise ValueError(f"{path}:{number}: expected a known setting NAME = value")
        if name in settings:
            raise ValueError(f"{path}:{number}: duplicate setting {name}")
        values = shlex.split(value, comments=True)
        if name == "PUBLIC_KEYS":
            settings[name] = [] if values == [""] else values
        elif len(values) == 1 and values[0] in ("0", "1"):
            settings[name] = values[0]
        else:
            raise ValueError(f"{path}:{number}: {name} must be 0 or 1")
    return settings


def configuration():
    settings = local_config()
    # GNU make exports command-line assignments over inherited environment values.
    if "PUBLIC_KEYS" in os.environ:
        settings["PUBLIC_KEYS"] = shlex.split(os.environ["PUBLIC_KEYS"])
    if "PUBLIC_KEYS" in settings:
        paths = [Path(name) for name in settings["PUBLIC_KEYS"]]
    else:
        defaults = (Path("keys/resmed.pem"), Path("keys/owner.pem"))
        paths = [path for path in defaults if path.exists() or path.is_symlink()]

    switches = {}
    for name in SWITCHES:
        value = os.environ.get(name, settings.get(name, "0"))
        if value not in ("0", "1"):
            raise ValueError(f"{name} must be 0 or 1")
        switches[name] = int(value)
    if len(paths) > 2:
        raise ValueError("PUBLIC_KEYS accepts at most two public keys")
    if not paths and (switches["REQUIRE_OTA0006_SIGNATURE"] or switches["REQUIRE_APCX_SIGNATURES"]):
        raise ValueError("signature verification requires at least one public key")
    keys = [read_key(path) for path in paths]
    if len(set(keys)) != len(keys):
        raise ValueError("duplicate public key")
    return paths, keys, switches


def read_key(path):
    try:
        from cryptography.exceptions import UnsupportedAlgorithm
        from cryptography.hazmat.primitives import serialization
        from cryptography.hazmat.primitives.asymmetric import rsa
    except ImportError as exc:
        raise SystemExit("Building with public keys requires Python cryptography") from exc

    pem = path.read_bytes().strip()
    if pem.count(b"-----BEGIN ") != 1 or not pem.startswith(
            (b"-----BEGIN PUBLIC KEY-----", b"-----BEGIN RSA PUBLIC KEY-----")):
        raise ValueError(f"{path}: expected a single public key in PEM format")
    try:
        key = serialization.load_pem_public_key(pem)
    except (ValueError, UnsupportedAlgorithm) as exc:
        raise ValueError(f"{path}: invalid public key") from exc
    if not isinstance(key, rsa.RSAPublicKey) or key.key_size != 4096:
        raise ValueError(f"{path}: expected an RSA-4096 public key")
    numbers = key.public_numbers()
    if numbers.e.bit_length() > 24 or numbers.e < 3 or numbers.e % 2 == 0:
        raise ValueError(f"{path}: expected an odd RSA exponent fitting in three bytes")
    modulus = numbers.n.to_bytes(512, "big")
    exponent = numbers.e.to_bytes(3, "big")
    return modulus, exponent, hashlib.sha256(modulus + exponent).digest()


def c_array(data):
    return "{" + ", ".join(f"0x{byte:02x}" for byte in data) + "}"


def show_config(paths, keys, switches):
    print("PUBLIC_KEYS =", shlex.join(str(path) for path in paths))
    for name, value in switches.items():
        print(f"{name} = {value}")
    primary = 0
    for index, (_, _, digest) in enumerate(keys):
        skf = int.from_bytes(digest[:4], "little")
        if index == 0:
            primary = skf
        print(f"[{index}] SKF 0x{skf:08x}  SHA-256 {digest.hex()}")
    print(f"_SKF = 0x{primary:08x}")


def generate(keys, switches):
    policy = " | ".join(f"OPENFGBL_{name}" for name, enabled in switches.items() if enabled) or "0"
    lines = ['#include "openfgbl/public_keys.h"', '#include "openfgbl/version.h"', '',
             f'#define POLICY ({policy})', '',
             '__attribute__((section(".manifest"), used))',
             'const OpenFgblManifest openfgbl_manifest = {',
             '    OPENFGBL_NAME, OPENFGBL_MAJOR, OPENFGBL_MINOR, OPENFGBL_PATCH, POLICY',
             '};', '',
             'const OpenFgblPublicKeys openfgbl_public_keys = {', f'    .count = {len(keys)},',
             '    .policy = POLICY,']
    for index, (modulus, exponent, digest) in enumerate(keys):
        lines.extend([f"    .keys[{index}] = {{",
                      f"        .modulus = {c_array(modulus)},",
                      f"        .exponent = {c_array(exponent)},",
                      f"        .sha256 = {c_array(digest)},",
                      "    },"])
    return ("\n".join(lines) + "\n};\n").encode("ascii")


def main():
    paths, keys, switches = configuration()
    if sys.argv[1] == "--show":
        show_config(paths, keys, switches)
        return
    target = Path(sys.argv[1])
    contents = generate(keys, switches)
    # Keep the timestamp when the key list and policy are unchanged.
    if target.exists() and target.read_bytes() == contents:
        return
    with NamedTemporaryFile(dir=target.parent, delete=False) as tmp:
        tmp.write(contents)
    os.replace(tmp.name, target)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError) as exc:
        raise SystemExit(str(exc)) from exc
