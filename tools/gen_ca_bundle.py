"""Regenerate SpoolDial/ca_bundle.h from the Mozilla root store (via certifi).
pip install certifi cryptography; python tools/gen_ca_bundle.py"""
import certifi, struct
from cryptography import x509
from cryptography.hazmat.primitives.serialization import Encoding, PublicFormat
items = sorted((c.subject.public_bytes(), c.public_key().public_bytes(Encoding.DER, PublicFormat.SubjectPublicKeyInfo))
               for c in x509.load_pem_x509_certificates(open(certifi.where(), "rb").read()))
b = struct.pack(">H", len(items)) + b"".join(struct.pack(">HH", len(n), len(k)) + n + k for n, k in items)
with open("SpoolDial/ca_bundle.h", "w") as f:
    f.write("// Mozilla root CA bundle (from certifi), in ESP-IDF esp_crt_bundle format. Used to check\n"
            "// GitHub's certificates when downloading firmware updates. Regenerate with tools/gen_ca_bundle.py.\n"
            "#pragma once\n#include <stdint.h>\nstatic const uint8_t CA_BUNDLE[] = {\n")
    for i in range(0, len(b), 20):
        f.write("  " + ",".join("0x%02x" % x for x in b[i:i + 20]) + ",\n")
    f.write("};\nstatic const unsigned CA_BUNDLE_LEN = %d;\n" % len(b))
print(len(items), "certificates,", len(b), "bytes")
