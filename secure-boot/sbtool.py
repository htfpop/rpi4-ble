"""Build encrypted, signed bundles for the Pi secure boot loader.

Bundle layout (little-endian):
  0   "SBB1"
  4   version (1)
  5   type (1 = exec, 2 = kernel)
  6   u16 length of kernel command line
  8   12-byte AES-GCM nonce
  20  u64 length of ciphertext
  28  command line, ciphertext, 16-byte GCM tag, 512-byte RSA-4096 PSS signature
Bytes 0 up to the ciphertext are GCM additional data; the signature covers
everything before it.
"""
import argparse
import datetime
import os
import struct
import sys
from pathlib import Path

from cryptography import x509
from cryptography.exceptions import InvalidSignature, InvalidTag
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, padding, rsa
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
from cryptography.x509.oid import NameOID

MAGIC = b"SBB1"
HEADER = struct.Struct("<4sBBH12sQ")
TAG_LEN = 16
SIG_LEN = 512  # RSA-4096
TYPES = {"exec": 1, "kernel": 2}
TEST_KEY = b"\xff" * 32
MAX_PAYLOAD = 512 * 1024 * 1024
PSS = padding.PSS(mgf=padding.MGF1(hashes.SHA256()), salt_length=32)


class ToolError(Exception):
    """A problem the user can fix; printed without a traceback."""


def new_signing_key():
    return rsa.generate_private_key(public_exponent=65537, key_size=4096)


def build_bundle(payload, aes_key, signer, kind="exec", cmdline=""):
    line = cmdline.encode()
    if line and kind != "kernel":
        raise ToolError("--cmdline is only for --type kernel")
    if len(line) > 2048 or "\n" in cmdline:
        raise ToolError("the kernel command line must be one line of at most 2048 bytes")
    if len(payload) > MAX_PAYLOAD:
        raise ToolError("payload is larger than 512 MiB")
    nonce = os.urandom(12)
    head = HEADER.pack(MAGIC, 1, TYPES[kind], len(line), nonce, len(payload)) + line
    body = head + AESGCM(aes_key).encrypt(nonce, payload, head)
    return body + signer.sign(body, PSS, hashes.SHA256())


def open_bundle(blob, aes_key, public_key):
    """Like read_bundle, returning only the payload."""
    return read_bundle(blob, aes_key, public_key)[2]


def read_bundle(blob, aes_key, public_key):
    """Check the signature, then decrypt. Returns (type, cmdline, payload)."""
    if len(blob) < HEADER.size + TAG_LEN + SIG_LEN:
        raise ValueError("bundle is too short")
    body, signature = blob[:-SIG_LEN], blob[-SIG_LEN:]
    public_key.verify(signature, body, PSS, hashes.SHA256())
    magic, version, kind, line_len, nonce, length = HEADER.unpack_from(body)
    start = HEADER.size + line_len
    names = {number: name for name, number in TYPES.items()}
    if (magic, version) != (MAGIC, 1) or kind not in names or start + length + TAG_LEN != len(body):
        raise ValueError("not a version 1 bundle")
    payload = AESGCM(aes_key).decrypt(nonce, body[start:], body[:start])
    return names[kind], body[HEADER.size:start].decode(), payload


def load_aes_key(source):
    """A file (32 raw bytes or 64 hex digits), env:NAME, hex:DIGITS or test-ff."""
    if source == "test-ff":
        return TEST_KEY
    if source.startswith("env:"):
        text = os.environ.get(source[4:])
        if text is None:
            raise ToolError(f"environment variable {source[4:]} is not set")
    elif source.startswith("hex:"):
        text = source[4:]
    else:
        path = Path(source)
        if not path.is_file():
            raise ToolError(f"key file not found: {source}")
        data = path.read_bytes()
        if len(data) == 32:
            return data
        text = data.decode("ascii", "replace")
    text = text.strip().removeprefix("0x").removeprefix("0X")
    try:
        key = bytes.fromhex(text)
    except ValueError:
        key = b""
    if len(key) != 32:
        raise ToolError("the AES key must be 32 bytes (64 hex digits)")
    return key


def _private_pem(key):
    return key.private_bytes(serialization.Encoding.PEM,
                             serialization.PrivateFormat.PKCS8,
                             serialization.NoEncryption())


def _new_identity(name):
    key = ec.generate_private_key(ec.SECP256R1())
    subject = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, name)])
    cert = (x509.CertificateBuilder()
            .subject_name(subject).issuer_name(subject)
            .public_key(key.public_key())
            .serial_number(x509.random_serial_number())
            # Neither board has a clock at boot, so dates are not enforced.
            .not_valid_before(datetime.datetime(2000, 1, 1))
            .not_valid_after(datetime.datetime(2099, 1, 1))
            .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
            .sign(key, hashes.SHA256()))
    return _private_pem(key), cert.public_bytes(serialization.Encoding.PEM)


def _write_new(path, data):
    """Create a file only if it is missing, so keys are never replaced."""
    if not path.exists():
        path.write_bytes(data)
        print(f"created {path}")


def init_home(home):
    home.mkdir(parents=True, exist_ok=True)
    _write_new(home / "aes.key", b"ff" * 32 + b"\n")
    if not (home / "sign.key").exists():
        _write_new(home / "sign.key", _private_pem(new_signing_key()))
    signer = load_signer(home / "sign.key")
    (home / "sign.pub").write_bytes(signer.public_key().public_bytes(
        serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
    # U-Boot's mkimage wants a certificate next to the key.
    if not (home / "sign.crt").exists():
        name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "pi-secure-boot signer")])
        cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name)
                .public_key(signer.public_key())
                .serial_number(x509.random_serial_number())
                .not_valid_before(datetime.datetime(2000, 1, 1))
                .not_valid_after(datetime.datetime(2099, 1, 1))
                .sign(signer, hashes.SHA256()))
        _write_new(home / "sign.crt", cert.public_bytes(serialization.Encoding.PEM))
    for who in ("pico", "pi"):
        if not (home / f"{who}.key").exists():
            key, cert = _new_identity(f"{who}.pi-secure-boot")
            (home / f"{who}.key").write_bytes(key)
            (home / f"{who}.crt").write_bytes(cert)
            print(f"created {home / who}.key and .crt")
    _write_new(home / "wifi.conf",
               b"# 2.4 GHz network that both boards join\nSSID=\nPASSWORD=\nCOUNTRY=US\n")


def load_signer(path):
    if not Path(path).is_file():
        raise ToolError(f"signing key not found: {path} (run: sbtool init)")
    key = serialization.load_pem_private_key(Path(path).read_bytes(), password=None)
    if not isinstance(key, rsa.RSAPrivateKey) or key.key_size != 4096:
        raise ToolError("the signing key must be RSA-4096")
    return key


def read_wifi(path):
    values = {"SSID": "", "PASSWORD": "", "COUNTRY": "US"}
    for line in Path(path).read_text(encoding="utf-8-sig").splitlines():
        if "=" in line and not line.startswith("#"):
            name, value = line.split("=", 1)
            values[name.strip()] = value
    return values


def _c_bytes(name, data):
    rows = [",".join(f"0x{b:02x}" for b in data[i:i + 16]) for i in range(0, len(data), 16)]
    return f"static const unsigned char {name}[] = {{\n" + ",\n".join(rows) + "\n};\n"


def _c_string(text):
    return '"' + "".join(f"\\{b:03o}" for b in text.encode()) + '"'


def write_pico_header(home, aes_key):
    wifi = read_wifi(home / "wifi.conf")
    parts = ["/* Generated by sbtool. Holds secrets: do not share. */\n",
             f"#define WIFI_SSID {_c_string(wifi['SSID'])}\n",
             f"#define WIFI_PASSWORD {_c_string(wifi['PASSWORD'])}\n",
             _c_bytes("PICO_AES_KEY", aes_key)]
    # mbedTLS reads PEM only when the terminating NUL is counted.
    for name, file in (("PICO_CERT", "pico.crt"), ("PICO_KEY", "pico.key"), ("PI_CERT", "pi.crt")):
        parts.append(_c_bytes(name, (home / file).read_bytes() + b"\0"))
    (home / "pico_secrets.h").write_text("".join(parts))


def main(argv=None):
    parser = argparse.ArgumentParser(prog="sbtool", description=__doc__.splitlines()[0])
    parser.add_argument("--home", type=Path,
                        default=Path(os.environ.get("SB_HOME", Path.home() / ".pi-secure-boot")),
                        help="key folder (default: %(default)s)")
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("init", help="create keys that are missing; never replaces one")
    bundle = sub.add_parser("bundle", help="encrypt and sign a binary")
    bundle.add_argument("payload", type=Path)
    bundle.add_argument("-o", "--out", type=Path, default=Path("payload.sbb"))
    bundle.add_argument("--type", choices=TYPES, default="exec",
                        help="exec: run it as a program; kernel: boot it with kexec")
    bundle.add_argument("--cmdline", default="", help="kernel command line (type kernel)")
    bundle.add_argument("--cmdline-file", type=Path, help="read it from a file, e.g. the card's cmdline.txt")
    verify = sub.add_parser("verify", help="check a bundle's signature and key")
    verify.add_argument("bundle", type=Path)
    header = sub.add_parser("pico-header", help="rewrite pico_secrets.h")
    for command in (bundle, verify, header):
        command.add_argument("--key", help="AES key: file, env:NAME, hex:DIGITS or test-ff "
                                           "(default: aes.key in the key folder)")
    bundle.add_argument("--sign-key", type=Path, help="RSA-4096 private key (PEM)")
    args = parser.parse_args(argv)

    try:
        if args.command == "init":
            init_home(args.home)
            write_pico_header(args.home, load_aes_key(str(args.home / "aes.key")))
            return 0
        key = load_aes_key(args.key or str(args.home / "aes.key"))
        if key == TEST_KEY:
            print("WARNING: TEST KEY (all 0xFF). Anyone can decrypt this. Not for production.")
        if args.command == "pico-header":
            write_pico_header(args.home, key)
            print(f"wrote {args.home / 'pico_secrets.h'}")
        elif args.command == "bundle":
            if not args.payload.is_file():
                raise ToolError(f"payload not found: {args.payload}")
            signer = load_signer(args.sign_key or args.home / "sign.key")
            line = args.cmdline
            if args.cmdline_file:
                if not args.cmdline_file.is_file():
                    raise ToolError(f"file not found: {args.cmdline_file}")
                line = args.cmdline_file.read_text(encoding="utf-8-sig").strip()
            blob = build_bundle(args.payload.read_bytes(), key, signer, args.type, line)
            open_bundle(blob, key, signer.public_key())
            args.out.write_bytes(blob)
            print(f"wrote {args.out} ({len(blob)} bytes, type {args.type})")
        else:
            public = load_signer(args.home / "sign.key").public_key()
            kind, line, payload = read_bundle(args.bundle.read_bytes(), key, public)
            print(f"OK: signature and key match; type {kind}, {len(payload)} bytes {line}")
        return 0
    except ToolError as error:
        print(f"error: {error}", file=sys.stderr)
    except (InvalidSignature, InvalidTag, ValueError) as error:
        print(f"error: bundle rejected ({type(error).__name__})", file=sys.stderr)
    return 1


if __name__ == "__main__":
    sys.exit(main())
