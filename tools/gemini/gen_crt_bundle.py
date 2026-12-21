#!/usr/bin/env python3
"""Builds the root certificate bundle the Gemini link trusts.

Arduino-ESP32 2.0.17 ships ESP-IDF's bundle code but no bundle, so the board
carries its own: boards/touch_lcd_154/certs/x509_crt_bundle.bin, embedded with
board_build.embed_files and handed to arduino_esp_crt_bundle_set().

Input: a PEM list of root certificates, by default Mozilla's list as packaged
by the Python "certifi" module (the roots a browser trusts for web sites).
Output: ESP-IDF 4.4's bundle format (components/mbedtls/esp_crt_bundle/
gen_crt_bundle.py): a big-endian 16-bit count, then for each root its
subject name and public key (SubjectPublicKeyInfo) in DER, each preceded by
its 16-bit length, sorted by subject so the board can binary-search it.

The subject is copied byte for byte out of the certificate, not re-encoded,
because the board compares it with the raw issuer field of the server's
certificates.

    python tools/gemini/gen_crt_bundle.py [--pem cacert.pem] [--out PATH]
"""
import argparse
import base64
import hashlib
import pathlib
import re
import struct
import sys

DEFAULT_OUT = pathlib.Path(__file__).resolve().parents[2] / "boards" / "touch_lcd_154" / "certs" / "x509_crt_bundle.bin"


def der_element(data, offset):
    """(tag, header length, content length) of the DER element at offset."""
    tag = data[offset]
    length = data[offset + 1]
    header = 2
    if length & 0x80:
        count = length & 0x7F
        if count == 0 or count > 4:
            raise ValueError("unsupported DER length")
        length = int.from_bytes(data[offset + 2:offset + 2 + count], "big")
        header += count
    return tag, header, length


def subject_and_key(der):
    """Raw DER of the subject Name and of the SubjectPublicKeyInfo."""
    tag, header, _ = der_element(der, 0)  # Certificate
    if tag != 0x30:
        raise ValueError("not a certificate")
    offset = header
    tag, header, _ = der_element(der, offset)  # TBSCertificate
    if tag != 0x30:
        raise ValueError("no TBSCertificate")
    offset += header
    fields = []
    for _ in range(7):
        tag, header, length = der_element(der, offset)
        fields.append((tag, der[offset:offset + header + length]))
        offset += header + length
    if fields[0][0] == 0xA0:  # explicit version
        fields = fields[1:]
    # serialNumber, signature, issuer, validity, subject, subjectPublicKeyInfo
    subject, key = fields[4], fields[5]
    if subject[0] != 0x30 or key[0] != 0x30:
        raise ValueError("unexpected TBSCertificate layout")
    return subject[1], key[1]


def read_pem(text):
    blocks = re.findall(r"-----BEGIN CERTIFICATE-----(.*?)-----END CERTIFICATE-----", text, re.S)
    return [base64.b64decode("".join(block.split())) for block in blocks]


def cross_check(certificates):
    """Compares the parser with the cryptography package, when it is installed."""
    try:
        from cryptography import x509
        from cryptography.hazmat.primitives import serialization
    except ImportError:
        return "cryptography not installed: skipped"
    import warnings
    for der in certificates:
        subject, key = subject_and_key(der)
        with warnings.catch_warnings():
            warnings.simplefilter("ignore")  # old roots with a non-positive serial number
            cert = x509.load_der_x509_certificate(der)
        expected_key = cert.public_key().public_bytes(serialization.Encoding.DER,
                                                      serialization.PublicFormat.SubjectPublicKeyInfo)
        if key != expected_key or subject != cert.subject.public_bytes():
            raise ValueError("parser disagrees with cryptography for " + cert.subject.rfc4514_string())
    return "matches cryptography"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--pem", help="PEM list of roots (default: certifi's cacert.pem)")
    parser.add_argument("--out", default=str(DEFAULT_OUT), help="bundle to write")
    args = parser.parse_args()

    source = args.pem
    label = source
    if not source:
        import certifi
        source = certifi.where()
        label = f"certifi {certifi.__version__}"
    certificates = read_pem(pathlib.Path(source).read_text(encoding="utf-8"))
    if not certificates:
        sys.exit("no certificates found")

    entries = sorted(subject_and_key(der) for der in certificates)
    bundle = bytearray(struct.pack(">H", len(entries)))
    for subject, key in entries:
        bundle += struct.pack(">HH", len(subject), len(key)) + subject + key

    out = pathlib.Path(args.out)
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_bytes(bytes(bundle))
    print(f"{len(entries)} roots from {label}; {len(bundle)} bytes; "
          f"sha256 {hashlib.sha256(bundle).hexdigest()}; {cross_check(certificates)}")
    print(f"written to {out}")


if __name__ == "__main__":
    main()
