#!/usr/bin/env python3
"""Self-contained Web Push (RFC 8291 aes128gcm + RFC 8292 VAPID ES256) sender."""

from __future__ import annotations

import base64
from dataclasses import dataclass
import hashlib
import hmac
import json
import os
from pathlib import Path
import secrets
import struct
import time
import urllib.error
import urllib.request
from urllib.parse import urlsplit


# NIST P-256 (secp256r1) curve parameters.
_P256_P = 0xFFFFFFFF00000001000000000000000000000000FFFFFFFFFFFFFFFFFFFFFFFF
_P256_A = _P256_P - 3
_P256_B = 0x5AC635D8AA3A93E7B3EBBD55769886BC651D06B0CC53B0F63BCE3C3E27D2604B
_P256_N = 0xFFFFFFFF00000000FFFFFFFFFFFFFFFFBCE6FAADA7179E84F3B9CAC2FC632551
_P256_GX = 0x6B17D1F2E12C4247F8BCE6E563A440F277037D812DEB33A0F4A13945D898C296
_P256_GY = 0x4FE342E2FE1A7F9B8EE7EB4A7C0F9E162BCE33576B315ECECBB6406837BF51F5
_P256_G = (_P256_GX, _P256_GY)

# FIPS 197 AES S-box.
_AES_SBOX = (
    0x63,
    0x7C,
    0x77,
    0x7B,
    0xF2,
    0x6B,
    0x6F,
    0xC5,
    0x30,
    0x01,
    0x67,
    0x2B,
    0xFE,
    0xD7,
    0xAB,
    0x76,
    0xCA,
    0x82,
    0xC9,
    0x7D,
    0xFA,
    0x59,
    0x47,
    0xF0,
    0xAD,
    0xD4,
    0xA2,
    0xAF,
    0x9C,
    0xA4,
    0x72,
    0xC0,
    0xB7,
    0xFD,
    0x93,
    0x26,
    0x36,
    0x3F,
    0xF7,
    0xCC,
    0x34,
    0xA5,
    0xE5,
    0xF1,
    0x71,
    0xD8,
    0x31,
    0x15,
    0x04,
    0xC7,
    0x23,
    0xC3,
    0x18,
    0x96,
    0x05,
    0x9A,
    0x07,
    0x12,
    0x80,
    0xE2,
    0xEB,
    0x27,
    0xB2,
    0x75,
    0x09,
    0x83,
    0x2C,
    0x1A,
    0x1B,
    0x6E,
    0x5A,
    0xA0,
    0x52,
    0x3B,
    0xD6,
    0xB3,
    0x29,
    0xE3,
    0x2F,
    0x84,
    0x53,
    0xD1,
    0x00,
    0xED,
    0x20,
    0xFC,
    0xB1,
    0x5B,
    0x6A,
    0xCB,
    0xBE,
    0x39,
    0x4A,
    0x4C,
    0x58,
    0xCF,
    0xD0,
    0xEF,
    0xAA,
    0xFB,
    0x43,
    0x4D,
    0x33,
    0x85,
    0x45,
    0xF9,
    0x02,
    0x7F,
    0x50,
    0x3C,
    0x9F,
    0xA8,
    0x51,
    0xA3,
    0x40,
    0x8F,
    0x92,
    0x9D,
    0x38,
    0xF5,
    0xBC,
    0xB6,
    0xDA,
    0x21,
    0x10,
    0xFF,
    0xF3,
    0xD2,
    0xCD,
    0x0C,
    0x13,
    0xEC,
    0x5F,
    0x97,
    0x44,
    0x17,
    0xC4,
    0xA7,
    0x7E,
    0x3D,
    0x64,
    0x5D,
    0x19,
    0x73,
    0x60,
    0x81,
    0x4F,
    0xDC,
    0x22,
    0x2A,
    0x90,
    0x88,
    0x46,
    0xEE,
    0xB8,
    0x14,
    0xDE,
    0x5E,
    0x0B,
    0xDB,
    0xE0,
    0x32,
    0x3A,
    0x0A,
    0x49,
    0x06,
    0x24,
    0x5C,
    0xC2,
    0xD3,
    0xAC,
    0x62,
    0x91,
    0x95,
    0xE4,
    0x79,
    0xE7,
    0xC8,
    0x37,
    0x6D,
    0x8D,
    0xD5,
    0x4E,
    0xA9,
    0x6C,
    0x56,
    0xF4,
    0xEA,
    0x65,
    0x7A,
    0xAE,
    0x08,
    0xBA,
    0x78,
    0x25,
    0x2E,
    0x1C,
    0xA6,
    0xB4,
    0xC6,
    0xE8,
    0xDD,
    0x74,
    0x1F,
    0x4B,
    0xBD,
    0x8B,
    0x8A,
    0x70,
    0x3E,
    0xB5,
    0x66,
    0x48,
    0x03,
    0xF6,
    0x0E,
    0x61,
    0x35,
    0x57,
    0xB9,
    0x86,
    0xC1,
    0x1D,
    0x9E,
    0xE1,
    0xF8,
    0x98,
    0x11,
    0x69,
    0xD9,
    0x8E,
    0x94,
    0x9B,
    0x1E,
    0x87,
    0xE9,
    0xCE,
    0x55,
    0x28,
    0xDF,
    0x8C,
    0xA1,
    0x89,
    0x0D,
    0xBF,
    0xE6,
    0x42,
    0x68,
    0x41,
    0x99,
    0x2D,
    0x0F,
    0xB0,
    0x54,
    0xBB,
    0x16,
)
_AES_RCON = (0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36)


def b64url_encode(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b"=").decode("ascii")


def b64url_decode(encoded: str) -> bytes:
    padding = "=" * ((4 - (len(encoded) % 4)) % 4)
    return base64.urlsafe_b64decode(encoded + padding)


def _point_add(
    p1: tuple[int, int] | None, p2: tuple[int, int] | None
) -> tuple[int, int] | None:
    if p1 is None:
        return p2
    if p2 is None:
        return p1
    x1, y1 = p1
    x2, y2 = p2
    if x1 == x2:
        if (y1 + y2) % _P256_P == 0:
            return None
        lam = ((3 * x1 * x1 + _P256_A) * pow(2 * y1, -1, _P256_P)) % _P256_P
    else:
        lam = ((y2 - y1) * pow(x2 - x1, -1, _P256_P)) % _P256_P
    x3 = (lam * lam - x1 - x2) % _P256_P
    y3 = (lam * (x1 - x3) - y1) % _P256_P
    return x3, y3


def _point_mul(scalar: int, point: tuple[int, int]) -> tuple[int, int] | None:
    if scalar <= 0:
        return None
    result: tuple[int, int] | None = None
    addend: tuple[int, int] | None = point
    k = scalar
    while k > 0:
        if k & 1:
            result = _point_add(result, addend)
        addend = _point_add(addend, addend)
        k >>= 1
    return result


def encode_uncompressed_point(point: tuple[int, int]) -> bytes:
    return b"\x04" + point[0].to_bytes(32, "big") + point[1].to_bytes(32, "big")


def decode_uncompressed_point(encoded: bytes) -> tuple[int, int]:
    if len(encoded) != 65 or encoded[0] != 0x04:
        raise ValueError("invalid uncompressed P-256 point")
    x = int.from_bytes(encoded[1:33], "big")
    y = int.from_bytes(encoded[33:65], "big")
    if not (0 <= x < _P256_P and 0 <= y < _P256_P):
        raise ValueError("P-256 coordinates out of range")
    if (y * y - (x * x * x + _P256_A * x + _P256_B)) % _P256_P != 0:
        raise ValueError("point is not on P-256 curve")
    return x, y


def generate_p256_keypair() -> tuple[int, bytes]:
    private_int = 1 + secrets.randbelow(_P256_N - 1)
    point = _point_mul(private_int, _P256_G)
    assert point is not None
    return private_int, encode_uncompressed_point(point)


def ecdsa_sign_es256(private_int: int, message: bytes) -> bytes:
    z = int.from_bytes(hashlib.sha256(message).digest(), "big")
    while True:
        k = 1 + secrets.randbelow(_P256_N - 1)
        point = _point_mul(k, _P256_G)
        if point is None:
            continue
        r = point[0] % _P256_N
        if r == 0:
            continue
        s = (pow(k, -1, _P256_N) * (z + r * private_int)) % _P256_N
        if s == 0:
            continue
        return r.to_bytes(32, "big") + s.to_bytes(32, "big")


def ecdsa_verify_es256(public_bytes: bytes, message: bytes, signature: bytes) -> bool:
    if len(signature) != 64:
        return False
    try:
        pub_point = decode_uncompressed_point(public_bytes)
    except ValueError:
        return False
    r = int.from_bytes(signature[:32], "big")
    s = int.from_bytes(signature[32:], "big")
    if not (1 <= r < _P256_N and 1 <= s < _P256_N):
        return False
    z = int.from_bytes(hashlib.sha256(message).digest(), "big")
    w = pow(s, -1, _P256_N)
    u1 = (z * w) % _P256_N
    u2 = (r * w) % _P256_N
    point = _point_add(_point_mul(u1, _P256_G), _point_mul(u2, pub_point))
    return point is not None and (point[0] % _P256_N) == r


def _xtime(value: int) -> int:
    return ((value << 1) ^ 0x1B) & 0xFF if (value & 0x80) else (value << 1)


def _aes128_expand_key(key: bytes) -> list[list[int]]:
    if len(key) != 16:
        raise ValueError("AES-128 key must be 16 bytes")
    words = [list(key[i : i + 4]) for i in range(0, 16, 4)]
    for i in range(4, 44):
        temp = list(words[i - 1])
        if i % 4 == 0:
            temp = [_AES_SBOX[b] for b in temp[1:] + temp[:1]]
            temp[0] ^= _AES_RCON[(i // 4) - 1]
        words.append([a ^ b for a, b in zip(words[i - 4], temp)])
    round_keys: list[list[int]] = []
    for r in range(11):
        rk: list[int] = []
        for col in range(4):
            rk.extend(words[r * 4 + col])
        round_keys.append(rk)
    return round_keys


def _aes128_encrypt_block(round_keys: list[list[int]], block: bytes) -> bytes:
    s = [b ^ k for b, k in zip(block, round_keys[0])]
    for r in range(1, 11):
        s = [_AES_SBOX[b] for b in s]
        # ShiftRows (column-major state)
        s = [
            s[0],
            s[5],
            s[10],
            s[15],
            s[4],
            s[9],
            s[14],
            s[3],
            s[8],
            s[13],
            s[2],
            s[7],
            s[12],
            s[1],
            s[6],
            s[11],
        ]
        if r < 10:
            mixed = [0] * 16
            for col in range(0, 16, 4):
                a0, a1, a2, a3 = s[col], s[col + 1], s[col + 2], s[col + 3]
                t = a0 ^ a1 ^ a2 ^ a3
                mixed[col] = a0 ^ t ^ _xtime(a0 ^ a1)
                mixed[col + 1] = a1 ^ t ^ _xtime(a1 ^ a2)
                mixed[col + 2] = a2 ^ t ^ _xtime(a2 ^ a3)
                mixed[col + 3] = a3 ^ t ^ _xtime(a3 ^ a0)
            s = mixed
        rk = round_keys[r]
        s = [b ^ k for b, k in zip(s, rk)]
    return bytes(s)


def _gf128_mul(x: int, y: int) -> int:
    z = 0
    v = y
    for i in range(128):
        if (x >> (127 - i)) & 1:
            z ^= v
        if v & 1:
            v = (v >> 1) ^ (0xE1 << 120)
        else:
            v >>= 1
    return z


def _ghash(h_int: int, aad: bytes, ciphertext: bytes) -> bytes:
    y = 0
    for data in (aad, ciphertext):
        pad = (-len(data)) % 16
        padded = data + (b"\x00" * pad)
        for offset in range(0, len(padded), 16):
            block_int = int.from_bytes(padded[offset : offset + 16], "big")
            y = _gf128_mul(y ^ block_int, h_int)
    lengths = struct.pack(">QQ", len(aad) * 8, len(ciphertext) * 8)
    y = _gf128_mul(y ^ int.from_bytes(lengths, "big"), h_int)
    return y.to_bytes(16, "big")


def aes128_gcm_encrypt(
    key: bytes, nonce: bytes, plaintext: bytes, aad: bytes = b""
) -> bytes:
    if len(nonce) != 12:
        raise ValueError("AES-GCM nonce must be 12 bytes")
    round_keys = _aes128_expand_key(key)
    h_int = int.from_bytes(_aes128_encrypt_block(round_keys, b"\x00" * 16), "big")
    j0 = nonce + b"\x00\x00\x00\x01"
    s0 = _aes128_encrypt_block(round_keys, j0)

    out = bytearray()
    counter = 2
    for offset in range(0, len(plaintext), 16):
        chunk = plaintext[offset : offset + 16]
        ctr_block = nonce + struct.pack(">I", counter)
        counter += 1
        keystream = _aes128_encrypt_block(round_keys, ctr_block)
        out.extend(a ^ b for a, b in zip(chunk, keystream))

    ciphertext = bytes(out)
    ghash_val = _ghash(h_int, aad, ciphertext)
    tag = bytes(a ^ b for a, b in zip(s0, ghash_val))
    return ciphertext + tag


def aes128_gcm_decrypt(
    key: bytes, nonce: bytes, ciphertext_and_tag: bytes, aad: bytes = b""
) -> bytes:
    if len(nonce) != 12 or len(ciphertext_and_tag) < 16:
        raise ValueError("invalid AES-GCM input")
    ciphertext = ciphertext_and_tag[:-16]
    tag = ciphertext_and_tag[-16:]
    round_keys = _aes128_expand_key(key)
    h_int = int.from_bytes(_aes128_encrypt_block(round_keys, b"\x00" * 16), "big")
    j0 = nonce + b"\x00\x00\x00\x01"
    s0 = _aes128_encrypt_block(round_keys, j0)
    expected_tag = bytes(a ^ b for a, b in zip(s0, _ghash(h_int, aad, ciphertext)))
    if not hmac.compare_digest(tag, expected_tag):
        raise ValueError("AES-GCM authentication failed")

    out = bytearray()
    counter = 2
    for offset in range(0, len(ciphertext), 16):
        chunk = ciphertext[offset : offset + 16]
        ctr_block = nonce + struct.pack(">I", counter)
        counter += 1
        keystream = _aes128_encrypt_block(round_keys, ctr_block)
        out.extend(a ^ b for a, b in zip(chunk, keystream))
    return bytes(out)


def hkdf_sha256(salt: bytes, ikm: bytes, info: bytes, length: int) -> bytes:
    prk = hmac.new(salt, ikm, hashlib.sha256).digest()
    okm = bytearray()
    previous = b""
    counter = 1
    while len(okm) < length:
        previous = hmac.new(
            prk, previous + info + bytes([counter]), hashlib.sha256
        ).digest()
        okm.extend(previous)
        counter += 1
    return bytes(okm[:length])


def encrypt_web_push_payload(
    plaintext: bytes,
    ua_public_bytes: bytes,
    auth_secret: bytes,
    *,
    ephemeral_private_int: int | None = None,
    salt: bytes | None = None,
    record_size: int = 4096,
) -> bytes:
    ua_point = decode_uncompressed_point(ua_public_bytes)
    if len(auth_secret) != 16:
        raise ValueError("auth secret must be 16 bytes")
    if ephemeral_private_int is None:
        ephemeral_private_int, as_public_bytes = generate_p256_keypair()
    else:
        as_point = _point_mul(ephemeral_private_int, _P256_G)
        if as_point is None:
            raise ValueError("invalid ephemeral private key")
        as_public_bytes = encode_uncompressed_point(as_point)
    if salt is None:
        salt = secrets.token_bytes(16)
    if len(salt) != 16:
        raise ValueError("salt must be 16 bytes")

    shared_point = _point_mul(ephemeral_private_int, ua_point)
    if shared_point is None:
        raise ValueError("ECDH failed")
    ecdh_secret = shared_point[0].to_bytes(32, "big")

    key_info = b"WebPush: info\x00" + ua_public_bytes + as_public_bytes
    ikm = hkdf_sha256(auth_secret, ecdh_secret, key_info, 32)
    cek = hkdf_sha256(salt, ikm, b"Content-Encoding: aes128gcm\x00", 16)
    nonce = hkdf_sha256(salt, ikm, b"Content-Encoding: nonce\x00", 12)

    encrypted = aes128_gcm_encrypt(cek, nonce, plaintext + b"\x02")
    header = (
        salt + struct.pack(">IB", record_size, len(as_public_bytes)) + as_public_bytes
    )
    return header + encrypted


def decrypt_web_push_payload(
    body: bytes,
    ua_private_int: int,
    ua_public_bytes: bytes,
    auth_secret: bytes,
) -> bytes:
    if len(body) < 21:
        raise ValueError("truncated aes128gcm payload")
    salt = body[:16]
    key_id_len = body[20]
    header_end = 21 + key_id_len
    if len(body) < header_end + 17:
        raise ValueError("truncated aes128gcm header or ciphertext")
    as_public_bytes = body[21:header_end]
    ciphertext_and_tag = body[header_end:]

    as_point = decode_uncompressed_point(as_public_bytes)
    shared_point = _point_mul(ua_private_int, as_point)
    if shared_point is None:
        raise ValueError("ECDH failed")
    ecdh_secret = shared_point[0].to_bytes(32, "big")

    key_info = b"WebPush: info\x00" + ua_public_bytes + as_public_bytes
    ikm = hkdf_sha256(auth_secret, ecdh_secret, key_info, 32)
    cek = hkdf_sha256(salt, ikm, b"Content-Encoding: aes128gcm\x00", 16)
    nonce = hkdf_sha256(salt, ikm, b"Content-Encoding: nonce\x00", 12)

    padded = aes128_gcm_decrypt(cek, nonce, ciphertext_and_tag)
    trimmed = padded.rstrip(b"\x00")
    if not trimmed.endswith(b"\x02"):
        raise ValueError("missing aes128gcm final record delimiter")
    return trimmed[:-1]


DEFAULT_VAPID_SUBJECT = "mailto:moe-mobile@example.com"


def _is_valid_vapid_subject(subject: str) -> bool:
    if not isinstance(subject, str) or not subject:
        return False
    if subject.startswith("mailto:"):
        _, _, domain = subject[7:].partition("@")
        return "." in domain and not domain.endswith(".localhost")
    if subject.startswith("https://"):
        host = urlsplit(subject).hostname or ""
        return "." in host and host != "127.0.0.1" and not host.endswith(".localhost")
    return False


@dataclass(frozen=True)
class VapidKeys:
    private_int: int
    public_bytes: bytes
    subject: str = DEFAULT_VAPID_SUBJECT

    @property
    def public_key_b64url(self) -> str:
        return b64url_encode(self.public_bytes)


def _write_vapid_keys_file(path: Path, keys: VapidKeys) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    payload = json.dumps(
        {
            "privateKey": b64url_encode(keys.private_int.to_bytes(32, "big")),
            "publicKey": b64url_encode(keys.public_bytes),
            "subject": keys.subject,
        },
        indent=2,
    )
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    try:
        os.write(fd, (payload + "\n").encode("utf-8"))
    finally:
        os.close(fd)


def load_or_create_vapid_keys(
    path: Path, subject: str = DEFAULT_VAPID_SUBJECT
) -> VapidKeys:
    fallback_subject = (
        subject if _is_valid_vapid_subject(subject) else DEFAULT_VAPID_SUBJECT
    )
    if path.exists():
        data = json.loads(path.read_text(encoding="utf-8"))
        private_bytes = b64url_decode(data["privateKey"])
        public_bytes = b64url_decode(data["publicKey"])
        private_int = int.from_bytes(private_bytes, "big")
        decode_uncompressed_point(public_bytes)
        stored_subject = data.get("subject", "")
        effective_subject = (
            stored_subject
            if _is_valid_vapid_subject(stored_subject)
            else fallback_subject
        )
        keys = VapidKeys(
            private_int=private_int,
            public_bytes=public_bytes,
            subject=effective_subject,
        )
        if effective_subject != stored_subject:
            _write_vapid_keys_file(path, keys)
        return keys
    private_int, public_bytes = generate_p256_keypair()
    keys = VapidKeys(
        private_int=private_int,
        public_bytes=public_bytes,
        subject=fallback_subject,
    )
    _write_vapid_keys_file(path, keys)
    return keys


def build_vapid_authorization(
    endpoint: str,
    vapid_keys: VapidKeys,
    *,
    now: int | None = None,
    ttl_seconds: int = 12 * 3600,
) -> str:
    parsed = urlsplit(endpoint)
    if parsed.scheme not in {"http", "https"} or not parsed.netloc:
        raise ValueError(f"invalid push endpoint: {endpoint}")
    audience = f"{parsed.scheme}://{parsed.netloc}"
    issued_at = int(time.time()) if now is None else int(now)
    header_b64 = b64url_encode(
        json.dumps({"typ": "JWT", "alg": "ES256"}, separators=(",", ":")).encode(
            "utf-8"
        )
    )
    claims_b64 = b64url_encode(
        json.dumps(
            {
                "aud": audience,
                "exp": issued_at + ttl_seconds,
                "sub": vapid_keys.subject,
            },
            separators=(",", ":"),
        ).encode("utf-8")
    )
    signing_input = f"{header_b64}.{claims_b64}".encode("ascii")
    signature = ecdsa_sign_es256(vapid_keys.private_int, signing_input)
    token = f"{header_b64}.{claims_b64}.{b64url_encode(signature)}"
    return f"vapid t={token}, k={vapid_keys.public_key_b64url}"


@dataclass(frozen=True)
class PushSubscription:
    endpoint: str
    p256dh: str
    auth: str


@dataclass(frozen=True)
class PushSendResult:
    ok: bool
    status_code: int
    expired: bool = False
    error: str | None = None


def send_web_push(
    subscription: PushSubscription,
    payload: dict[str, object],
    vapid_keys: VapidKeys,
    *,
    ttl_seconds: int = 86400,
    timeout_seconds: float = 10.0,
) -> PushSendResult:
    try:
        ua_public = b64url_decode(subscription.p256dh)
        auth_secret = b64url_decode(subscription.auth)
        plaintext = json.dumps(payload, separators=(",", ":")).encode("utf-8")
        body = encrypt_web_push_payload(plaintext, ua_public, auth_secret)
        auth_header = build_vapid_authorization(subscription.endpoint, vapid_keys)
    except Exception as error:
        return PushSendResult(ok=False, status_code=0, expired=False, error=str(error))

    request = urllib.request.Request(
        subscription.endpoint,
        data=body,
        method="POST",
        headers={
            "Authorization": auth_header,
            "Content-Encoding": "aes128gcm",
            "Content-Type": "application/octet-stream",
            "TTL": str(ttl_seconds),
            "Urgency": "high",
        },
    )
    try:
        with urllib.request.urlopen(request, timeout=timeout_seconds) as response:
            code = getattr(response, "status", 201)
            return PushSendResult(ok=200 <= code < 300, status_code=code)
    except urllib.error.HTTPError as error:
        expired = error.code in {404, 410}
        detail = ""
        try:
            detail = error.read(256).decode("utf-8", errors="replace").strip()
        except Exception:
            detail = ""
        message = f"HTTP {error.code}: {detail}" if detail else f"HTTP {error.code}"
        return PushSendResult(
            ok=False,
            status_code=error.code,
            expired=expired,
            error=message,
        )
    except Exception as error:
        return PushSendResult(ok=False, status_code=0, expired=False, error=str(error))
