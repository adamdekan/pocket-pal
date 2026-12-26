"""One command: a private CA, the gateway's certificate, a device token and the files for the card."""
import datetime as dt
import hashlib
import ipaddress
import json
import os
import secrets
import shutil
from pathlib import Path

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.x509.oid import ExtendedKeyUsageOID, NameOID


def _private(path: Path, data: bytes):
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(data)


def _key_pem(k) -> bytes:
    return k.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8, serialization.NoEncryption())


def _name(cn: str) -> x509.Name:
    return x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])


def _cert(subject, issuer, key, sign, days, exts) -> bytes:
    now = dt.datetime.now(dt.timezone.utc)
    b = (x509.CertificateBuilder().subject_name(subject).issuer_name(issuer).public_key(key.public_key())
         .serial_number(x509.random_serial_number())
         .not_valid_before(now - dt.timedelta(days=1)).not_valid_after(now + dt.timedelta(days=days)))
    for e, critical in exts:
        b = b.add_extension(e, critical)
    return b.sign(sign, hashes.SHA256()).public_bytes(serialization.Encoding.PEM)


def run(home: Path, host: str, port: int, new_token: bool):
    for d in (home, home / "tls", home / "secrets"):
        d.mkdir(parents=True, exist_ok=True)
        os.chmod(d, 0o700)
    tls = home / "tls"
    ca_name = _name("Pocket Pal home CA")
    if not (tls / "ca.key").exists():  # kept: the device trusts it
        k = ec.generate_private_key(ec.SECP256R1())
        _private(tls / "ca.key", _key_pem(k))
        (tls / "ca.pem").write_bytes(_cert(ca_name, ca_name, k, k, 3650, [
            (x509.BasicConstraints(True, 0), True),
            (x509.KeyUsage(False, False, False, False, False, True, True, False, False), True)]))
    ca = serialization.load_pem_private_key((tls / "ca.key").read_bytes(), None)
    try:
        san = x509.IPAddress(ipaddress.ip_address(host))
    except ValueError:
        san = x509.DNSName(host)
    leaf = ec.generate_private_key(ec.SECP256R1())
    _private(tls / "gateway.key", _key_pem(leaf))
    (tls / "gateway.pem").write_bytes(_cert(_name(host), ca_name, leaf, ca, 397, [
        (x509.BasicConstraints(False, None), True), (x509.SubjectAlternativeName([san]), False),
        (x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), False)]))

    card = home / "sdcard" / "pal"
    (card / "routine").mkdir(parents=True, exist_ok=True)
    (home / "sdcard" / "music").mkdir(exist_ok=True)
    (home / "sdcard" / "stories").mkdir(exist_ok=True)
    conf = card / "config.json"
    old = json.loads(conf.read_text()) if conf.exists() else {}
    token = secrets.token_urlsafe(32) if new_token or "token" not in old else old["token"]
    _private(conf, json.dumps({"url": f"https://{host}:{port}", "token": token,
                               "max_volume": old.get("max_volume", 80),
                               "bedtime": old.get("bedtime", "20:00"), "wake": old.get("wake", "06:30"),
                               "zone": old.get("zone", "CET-1CEST,M3.5.0,M10.5.0/3")}, indent=2).encode())
    _private(home / "device_token.sha256", hashlib.sha256(token.encode()).hexdigest().encode())
    shutil.copy(tls / "ca.pem", card / "ca.pem")

    s = home / "settings.json"
    own = json.loads(s.read_text()) if s.exists() else {}
    own.setdefault("listen", {})["port"] = port
    s.write_text(json.dumps(own, indent=2) + "\n")
    print(f"Ready for https://{host}:{port}\nCopy what is in {home / 'sdcard'} to the root of the microSD card.\n"
          "The card holds the device token: treat it like a door key. A lost card: run setup again with --new-token.")
