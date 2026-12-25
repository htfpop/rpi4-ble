"""End-to-end check of the Pi loader against a stand-in Pico (runs in Linux).

    python3 mock_pico_e2e.py /path/to/sbloader

Needs python3-cryptography. Bundles are built with the same sbtool the PC uses.
"""
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
import sbtool  # noqa: E402

KEY = sbtool.TEST_KEY


def serve(listener, home, key, seen):
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(home / "pico.crt", home / "pico.key")
    context.load_verify_locations(home / "pi.crt")
    context.verify_mode = ssl.CERT_REQUIRED
    try:
        raw, _ = listener.accept()
        with context.wrap_socket(raw, server_side=True) as tls:
            seen.append(tls.recv(64))
            if seen[-1] == b"GET KEY\n":
                tls.sendall(key)
    except OSError:
        pass  # a handshake the test expects to fail, or nobody connected


def run(loader, home, blob, key=KEY):
    """Returns (process, output bytes or None, requests the server saw)."""
    bundle, out = home / "p.sbb", home / "plain"
    bundle.write_bytes(blob)
    out.unlink(missing_ok=True)
    seen = []
    with socket.create_server(("127.0.0.1", 8443)) as listener:
        listener.settimeout(5)
        server = threading.Thread(target=serve, args=(listener, home, key, seen))
        server.start()
        result = subprocess.run([loader, str(bundle), str(out)], capture_output=True, timeout=60,
                                env={"SB_DIR": str(home), "SB_PICO": "127.0.0.1"})
        server.join()
    return result, out.read_bytes() if out.exists() else None, seen


def main(loader):
    home = Path(tempfile.mkdtemp())
    sbtool.init_home(home)
    signer = sbtool.load_signer(home / "sign.key")
    payload = bytes(range(256)) * 40000
    good = sbtool.build_bundle(payload, KEY, signer)

    result, plain, _ = run(loader, home, good)
    assert result.returncode == 0 and plain == payload, result.stderr
    print("ok  good bundle decrypts")

    assert result.stdout == b"exec\n"
    blob = sbtool.build_bundle(b"k", KEY, signer, "kernel", "root=/dev/x rw")
    result, plain, _ = run(loader, home, blob)
    assert result.stdout == b"kernel root=/dev/x rw\n" and plain == b"k", result.stderr
    print("ok  kernel type keeps its command line")

    bad = bytearray(good)
    bad[100] ^= 1
    result, plain, seen = run(loader, home, bytes(bad))
    assert result.returncode != 0 and plain is None and not seen, result.stderr
    print("ok  tampered bundle is rejected before asking for the key")

    other = sbtool.build_bundle(payload, KEY, sbtool.new_signing_key())
    result, plain, seen = run(loader, home, other)
    assert result.returncode != 0 and plain is None and not seen
    print("ok  bundle from another signer is rejected")

    result, plain, _ = run(loader, home, good, key=b"\0" * 32)
    assert result.returncode != 0 and plain is None and b"wrong key" in result.stderr
    print("ok  wrong key writes nothing")

    real = (home / "pico.crt").read_bytes(), (home / "pico.key").read_bytes()
    fake_key, fake_cert = sbtool._new_identity("pico.pi-secure-boot")
    (home / "pico.key").write_bytes(fake_key)
    fake = home / "fake.crt"
    fake.write_bytes(fake_cert)

    # The impostor serves fake.crt while the loader still pins the real one.
    (home / "pico.crt").write_bytes(fake_cert)
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(home / "pico.crt", home / "pico.key")
    (home / "pico.crt").write_bytes(real[0])
    with socket.create_server(("127.0.0.1", 8443)) as listener:
        def impostor():
            try:
                context.wrap_socket(listener.accept()[0], server_side=True)
            except OSError:
                pass
        server = threading.Thread(target=impostor)
        server.start()
        (home / "p.sbb").write_bytes(good)
        result = subprocess.run([loader, str(home / "p.sbb"), str(home / "plain")],
                                capture_output=True, timeout=60,
                                env={"SB_DIR": str(home), "SB_PICO": "127.0.0.1"})
        server.join()
    assert result.returncode != 0 and b"handshake failed" in result.stderr, result.stderr
    print("ok  impostor key server is refused")
    (home / "pico.key").write_bytes(real[1])

    stranger_key, stranger_cert = sbtool._new_identity("pi.pi-secure-boot")
    real_cert = (home / "pi.crt").read_bytes()
    (home / "pi.key").write_bytes(stranger_key)
    (home / "pi.crt").write_bytes(stranger_cert)
    trusted = home / "trusted"
    trusted.mkdir()
    for name in ("pico.crt", "pico.key"):
        (trusted / name).write_bytes((home / name).read_bytes())
    (trusted / "pi.crt").write_bytes(real_cert)
    seen = []
    with socket.create_server(("127.0.0.1", 8443)) as listener:
        server = threading.Thread(target=serve, args=(listener, trusted, KEY, seen))
        server.start()
        result = subprocess.run([loader, str(home / "p.sbb"), str(home / "plain")],
                                capture_output=True, timeout=60,
                                env={"SB_DIR": str(home), "SB_PICO": "127.0.0.1"})
        server.join()
    assert result.returncode != 0 and not seen, result.stderr
    print("ok  a client without the Pi's key gets nothing")


if __name__ == "__main__":
    main(sys.argv[1])
