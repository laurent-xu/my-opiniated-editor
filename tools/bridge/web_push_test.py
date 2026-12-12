import json
from pathlib import Path
import tempfile
import unittest

from tools.bridge import web_push


class WebPushTest(unittest.TestCase):
    def test_rfc8291_section_5_official_vector(self):
        # Official RFC 8291 Section 5 test vector.
        ua_public = web_push.b64url_decode(
            "BCVxsr7N_eNgVRqvHtD0zTZsEc6-VV-JvLexhqUzORcxaOzi6-AYWXvTBHm4bjyPjs7Vd8pZGH6SRpkNtoIAiw4"
        )
        auth_secret = web_push.b64url_decode("BTBZMqHH6r4Tts7J_aSIgg")
        as_private = int.from_bytes(
            web_push.b64url_decode("yfWPiYE-n46HLnH0KqZOF1fJJU3MYrct3AELtAQ-oRw"),
            "big",
        )
        salt = web_push.b64url_decode("DGv6ra1nlYgDCS1FRnbzlw")
        plaintext = b"When I grow up, I want to be a watermelon"

        expected = web_push.b64url_decode(
            "DGv6ra1nlYgDCS1FRnbzlwAAEABBBP4z9KsN6nGRTbVYI_c7VJSPQTBtkgcy27mlmlMoZIIgDll6e3vCYLocInmYWAmS6TlzAC8wEqKK6PBru3jl7A_yl95bQpu6cVPTpK4Mqgkf1CXztLVBSt2Ks3oZwbuwXPXLWyouBWLVWGNWQexSgSxsj_Qulcy4a-fN"
        )

        actual = web_push.encrypt_web_push_payload(
            plaintext,
            ua_public,
            auth_secret,
            ephemeral_private_int=as_private,
            salt=salt,
            record_size=4096,
        )
        self.assertEqual(actual, expected)

    def test_random_round_trip_encryption_and_tamper_detection(self):
        ua_priv, ua_pub = web_push.generate_p256_keypair()
        auth_secret = b"0123456789abcdef"
        plaintext = json.dumps(
            {
                "title": "Claude needs action",
                "body": "Approval required",
                "url": "/m?session=agent-7",
            }
        ).encode("utf-8")

        encrypted = web_push.encrypt_web_push_payload(plaintext, ua_pub, auth_secret)
        decrypted = web_push.decrypt_web_push_payload(
            encrypted, ua_priv, ua_pub, auth_secret
        )
        self.assertEqual(decrypted, plaintext)

        tampered = bytearray(encrypted)
        tampered[-1] ^= 0x01
        with self.assertRaises(ValueError):
            web_push.decrypt_web_push_payload(
                bytes(tampered), ua_priv, ua_pub, auth_secret
            )

    def test_vapid_jwt_signature_verifies_and_persists_keys(self):
        with tempfile.TemporaryDirectory() as tmp:
            key_path = Path(tmp) / "vapid.json"
            keys = web_push.load_or_create_vapid_keys(key_path)
            reloaded = web_push.load_or_create_vapid_keys(key_path)
            self.assertEqual(keys, reloaded)

            header = web_push.build_vapid_authorization(
                "https://web.push.apple.com/QABC123", keys, now=1_700_000_000
            )
            self.assertTrue(header.startswith("vapid t="))
            token_part, _, key_part = header[len("vapid t=") :].partition(", k=")
            self.assertEqual(key_part, keys.public_key_b64url)

            h_b64, c_b64, s_b64 = token_part.split(".")
            claims = json.loads(web_push.b64url_decode(c_b64))
            self.assertEqual(claims["aud"], "https://web.push.apple.com")
            self.assertEqual(claims["exp"], 1_700_000_000 + 12 * 3600)
            self.assertTrue(
                web_push.ecdsa_verify_es256(
                    keys.public_bytes,
                    f"{h_b64}.{c_b64}".encode("ascii"),
                    web_push.b64url_decode(s_b64),
                )
            )

    def test_vapid_upgrades_legacy_localhost_subject_without_rotating_keypair(self):
        with tempfile.TemporaryDirectory() as tmp:
            key_path = Path(tmp) / "vapid.json"
            private_int, public_bytes = web_push.generate_p256_keypair()
            key_path.write_text(
                json.dumps(
                    {
                        "privateKey": web_push.b64url_encode(
                            private_int.to_bytes(32, "big")
                        ),
                        "publicKey": web_push.b64url_encode(public_bytes),
                        "subject": "mailto:moe-mobile@localhost",
                    }
                ),
                encoding="utf-8",
            )
            upgraded = web_push.load_or_create_vapid_keys(
                key_path, subject="https://moe.example.ts.net"
            )
            self.assertEqual(upgraded.private_int, private_int)
            self.assertEqual(upgraded.public_bytes, public_bytes)
            self.assertEqual(upgraded.subject, "https://moe.example.ts.net")
            persisted = json.loads(key_path.read_text(encoding="utf-8"))
            self.assertEqual(persisted["subject"], "https://moe.example.ts.net")


if __name__ == "__main__":
    unittest.main()
