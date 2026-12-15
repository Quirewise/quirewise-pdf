#!/usr/bin/env python3
"""Generate small synthetic PDFs for the U01 permission matrix.

All files use the Standard security handler, V2/R3 (128-bit RC4), with a
deterministic file ID and content.  They are intentionally plain synthetic
documents, not copies of private samples.  Run from anywhere:

    python tools/make_encrypted_permission_fixtures.py

The generated files live under tests/fixtures/ and are committed so C and
consumer tests do not need an external PDF writer or Python at runtime.
"""

import hashlib
import pathlib


PADDING = bytes.fromhex(
    "28bf4e5e4e758a4164004e56fffa01082e2e00b6d0683e802f0ca9fe6453697a"
)
KEY_LEN = 16
REVISION = 3


def rc4(key: bytes, data: bytes) -> bytes:
    state = list(range(256))
    j = 0
    for i in range(256):
        j = (j + state[i] + key[i % len(key)]) & 0xFF
        state[i], state[j] = state[j], state[i]
    out = bytearray(len(data))
    i = j = 0
    for index, byte in enumerate(data):
        i = (i + 1) & 0xFF
        j = (j + state[i]) & 0xFF
        state[i], state[j] = state[j], state[i]
        out[index] = byte ^ state[(state[i] + state[j]) & 0xFF]
    return bytes(out)


def pad_password(password: bytes) -> bytes:
    return (password[:32] + PADDING)[:32]


def compute_owner_value(user: bytes, owner: bytes) -> bytes:
    if not owner:
        owner = user
    digest = hashlib.md5(pad_password(owner)).digest()
    for _ in range(50):
        digest = hashlib.md5(digest[:KEY_LEN]).digest()
    key = digest[:KEY_LEN]
    value = rc4(key, pad_password(user))
    for round_index in range(1, 20):
        value = rc4(bytes(byte ^ round_index for byte in key), value)
    return value


def compute_file_key(user: bytes, owner_value: bytes, permissions: int,
                     file_id: bytes) -> bytes:
    payload = (pad_password(user) + owner_value +
               int(permissions & 0xFFFFFFFF).to_bytes(4, "little") + file_id)
    digest = hashlib.md5(payload).digest()
    for _ in range(50):
        digest = hashlib.md5(digest[:KEY_LEN]).digest()
    return digest[:KEY_LEN]


def compute_user_value(file_key: bytes, file_id: bytes) -> bytes:
    digest = hashlib.md5(PADDING + file_id).digest()
    value = rc4(file_key, digest)
    for round_index in range(1, 20):
        value = rc4(bytes(byte ^ round_index for byte in file_key), value)
    return value + bytes(16)


def object_key(file_key: bytes, number: int, generation: int = 0) -> bytes:
    payload = (file_key + number.to_bytes(3, "little") +
               generation.to_bytes(2, "little"))
    return hashlib.md5(payload).digest()[:min(KEY_LEN + 5, 16)]


def build_classic(objects: dict, trailer_extra: str = "") -> bytes:
    pdf = bytearray(b"%PDF-1.4\n%\xe2\xe3\xcf\xd3\n")
    entries = [b"0000000000 65535 f \n"]
    for number in sorted(objects):
        entries.append(b"%010d 00000 n \n" % len(pdf))
        pdf += b"%d 0 obj\n" % number + objects[number] + b"\nendobj\n"
    xref = len(pdf)
    pdf += b"xref\n0 %d\n" % len(entries) + b"".join(entries)
    pdf += (("trailer\n<< /Size %d /Root 1 0 R%s >>\nstartxref\n%d\n%%%%EOF\n" %
             (len(objects) + 1, trailer_extra, xref)).encode("ascii"))
    return bytes(pdf)


def stream_object(data: bytes, attrs: str = "") -> bytes:
    header = "<< %s /Length %d >>\nstream\n" % (attrs, len(data))
    return header.encode("ascii") + data + b"\nendstream"


def encrypted_pdf(user: bytes, owner: bytes, permissions: int,
                  print_scaling: str = "") -> bytes:
    content = b"q 0.20 0.45 0.75 rg 48 48 120 120 re f Q\n"
    file_id = hashlib.md5(b"quirewise-u01:" + user + b"/" + owner).digest()
    owner_value = compute_owner_value(user, owner)
    file_key = compute_file_key(user, owner_value, permissions, file_id)
    user_value = compute_user_value(file_key, file_id)
    cipher = rc4(object_key(file_key, 4), content)
    catalog = "<< /Type /Catalog /Pages 2 0 R"
    if print_scaling:
        catalog += " /ViewerPreferences << /PrintScaling /%s >>" % print_scaling
    catalog += " >>"
    objects = {
        1: catalog.encode("ascii"),
        2: b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        3: (b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] "
            b"/Resources << >> /Contents 4 0 R >>"),
        4: stream_object(cipher),
        5: (("<< /Filter /Standard /V 2 /R %d /Length 128 /O <%s> /U <%s> "
             "/P %d >>" % (REVISION, owner_value.hex(), user_value.hex(),
                           permissions)).encode("ascii")),
    }
    trailer = (" /Encrypt 5 0 R /ID [<%s> <%s>]" %
               (file_id.hex(), file_id.hex()))
    return build_classic(objects, trailer)


def plain_pdf(print_scaling: str = "") -> bytes:
    catalog = "<< /Type /Catalog /Pages 2 0 R"
    if print_scaling:
        catalog += " /ViewerPreferences << /PrintScaling /%s >>" % print_scaling
    catalog += " >>"
    objects = {
        1: catalog.encode("ascii"),
        2: b"<< /Type /Pages /Count 1 /Kids [3 0 R] >>",
        3: (b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 200 300] "
            b"/Resources << >> /Contents 4 0 R >>"),
        4: stream_object(b"q 0.20 0.45 0.75 rg 48 48 120 120 re f Q\n"),
    }
    return build_classic(objects)


def fixtures() -> dict:
    return {
        # R3 /P: bit 3 (print) and bit 12 (high-quality print) are both set.
        "permissions-print-allowed.pdf": encrypted_pdf(b"user", b"owner", -4),
        # Empty user password, owner protected.  /P still allows everything.
        "permissions-empty-user.pdf": encrypted_pdf(b"", b"owner", -4),
        # Clear bit 3: ordinary printing is forbidden; bit 12 remains set.
        "permissions-print-denied.pdf": encrypted_pdf(b"user", b"owner", -8),
        # Set bit 3, clear bit 12: only a low-quality print is permitted.
        "permissions-print-reduced.pdf": encrypted_pdf(b"user", b"owner", -2052),
        # A denied print permission plus a viewer preference, intentionally
        # different concepts.  The preference must not change the permission.
        "permissions-print-denied-scaling-none.pdf": encrypted_pdf(
            b"user", b"owner", -8, "None"),
        # Unencrypted control for the same viewer preference.
        "print-scaling-none.pdf": plain_pdf("None"),
    }


def main() -> None:
    root = pathlib.Path(__file__).resolve().parent.parent
    target = root / "tests" / "fixtures"
    target.mkdir(parents=True, exist_ok=True)
    for name, data in fixtures().items():
        (target / name).write_bytes(data)
        print("wrote", target / name, len(data))


if __name__ == "__main__":
    main()
