import pytest
from cryptography.exceptions import InvalidSignature, InvalidTag

import sbtool

FF = b"\xff" * 32


@pytest.fixture(scope="module")
def signer():
    return sbtool.new_signing_key()


def test_round_trip(signer):
    blob = sbtool.build_bundle(b"hello pi", FF, signer)
    assert b"hello pi" not in blob
    assert sbtool.open_bundle(blob, FF, signer.public_key()) == b"hello pi"


def test_kernel_keeps_cmdline(signer):
    blob = sbtool.build_bundle(b"K", FF, signer, "kernel", "root=/dev/mmcblk0p2 rw")
    assert sbtool.read_bundle(blob, FF, signer.public_key()) == ("kernel", "root=/dev/mmcblk0p2 rw", b"K")


@pytest.mark.parametrize("kind, line", [("exec", "quiet"), ("kernel", "a\nb"), ("kernel", "x" * 2049)])
def test_bad_cmdline_is_refused(signer, kind, line):
    with pytest.raises(sbtool.ToolError):
        sbtool.build_bundle(b"K", FF, signer, kind, line)


@pytest.mark.parametrize("offset", [5, 12, 40, -600, -1])
def test_any_changed_byte_is_rejected(signer, offset):
    blob = bytearray(sbtool.build_bundle(b"x" * 1000, FF, signer))
    blob[offset] ^= 1
    with pytest.raises((InvalidSignature, ValueError)):
        sbtool.open_bundle(bytes(blob), FF, signer.public_key())


def test_other_signer_is_rejected(signer):
    blob = sbtool.build_bundle(b"a", FF, sbtool.new_signing_key())
    with pytest.raises(InvalidSignature):
        sbtool.open_bundle(blob, FF, signer.public_key())


def test_wrong_aes_key_is_rejected(signer):
    blob = sbtool.build_bundle(b"a", FF, signer)
    with pytest.raises(InvalidTag):
        sbtool.open_bundle(blob, b"\x00" * 32, signer.public_key())


def test_nonce_is_fresh_each_build(signer):
    a = sbtool.build_bundle(b"a", FF, signer)
    b = sbtool.build_bundle(b"a", FF, signer)
    assert a[8:20] != b[8:20]


def test_cmdline_file_cli(tmp_path):
    home = tmp_path / "home"
    payload, line = tmp_path / "kernel8.img", tmp_path / "cmdline.txt"
    payload.write_bytes(b"K" * 10)
    line.write_bytes(b"root=PARTUUID=abc-02 rootwait\r\n")
    out = tmp_path / "p.sbb"
    assert sbtool.main(["--home", str(home), "init"]) == 0
    assert sbtool.main(["--home", str(home), "bundle", str(payload), "--type", "kernel",
                        "--cmdline-file", str(line), "-o", str(out)]) == 0
    signer = sbtool.load_signer(home / "sign.key")
    assert sbtool.read_bundle(out.read_bytes(), FF, signer.public_key())[1] == "root=PARTUUID=abc-02 rootwait"


def test_key_sources(tmp_path, monkeypatch):
    raw = tmp_path / "raw.key"
    raw.write_bytes(FF)
    text = tmp_path / "hex.key"
    text.write_text("ff" * 32 + "\n")
    monkeypatch.setenv("SB_TEST_KEY", "0x" + "FF" * 32)
    for source in (str(raw), str(text), "env:SB_TEST_KEY", "hex:" + "ff" * 32, "test-ff"):
        assert sbtool.load_aes_key(source) == FF


@pytest.mark.parametrize("source", ["hex:ff", "hex:" + "zz" * 32, "env:SB_NOPE", "no-such-file"])
def test_bad_key_source(source):
    with pytest.raises(sbtool.ToolError):
        sbtool.load_aes_key(source)


def test_init_and_bundle_cli(tmp_path, capsys):
    home = tmp_path / "home"
    payload = tmp_path / "app.bin"
    payload.write_bytes(b"\x7fELF" + b"1" * 100)
    out = tmp_path / "payload.sbb"
    assert sbtool.main(["--home", str(home), "init"]) == 0
    before = (home / "sign.key").read_bytes()
    assert sbtool.main(["--home", str(home), "init"]) == 0
    assert (home / "sign.key").read_bytes() == before, "init must never replace keys"
    assert sbtool.main(["--home", str(home), "bundle", str(payload), "-o", str(out)]) == 0
    assert sbtool.main(["--home", str(home), "verify", str(out)]) == 0
    assert "TEST KEY" in capsys.readouterr().out
    header = (home / "pico_secrets.h").read_text()
    assert "PICO_AES_KEY" in header and "0xff,0xff" in header
