"""Validation tests for the MV3 Chrome clipboard sync extension."""

from __future__ import annotations

import json
from pathlib import Path
import unittest


EXTENSION_DIR = Path(__file__).resolve().parent


class ChromeExtensionTest(unittest.TestCase):
    def test_manifest_is_valid_mv3_with_required_permissions_and_files(self) -> None:
        manifest_path = EXTENSION_DIR / "manifest.json"
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))

        self.assertEqual(manifest["manifest_version"], 3)
        for permission in (
            "activeTab",
            "clipboardRead",
            "clipboardWrite",
            "offscreen",
            "storage",
        ):
            self.assertIn(permission, manifest["permissions"])

        service_worker = manifest["background"]["service_worker"]
        self.assertTrue((EXTENSION_DIR / service_worker).is_file())

        popup = manifest["action"]["default_popup"]
        self.assertTrue((EXTENSION_DIR / popup).is_file())

        for script_entry in manifest["content_scripts"]:
            matches = script_entry["matches"]
            for expected_match in (
                "https://*.ts.net/*",
                "https://localhost/*",
                "https://127.0.0.1/*",
                "http://localhost/*",
                "http://127.0.0.1/*",
                "http://[::1]/*",
                "https://[::1]/*",
            ):
                self.assertIn(expected_match, matches)
            for js_file in script_entry["js"]:
                self.assertTrue((EXTENSION_DIR / js_file).is_file())

        self.assertTrue((EXTENSION_DIR / "offscreen.html").is_file())
        self.assertTrue((EXTENSION_DIR / "offscreen.js").is_file())
        self.assertTrue((EXTENSION_DIR / "popup.js").is_file())

    def test_content_script_validates_window_origin_and_workspace_marker(self) -> None:
        content_js = (EXTENSION_DIR / "content.js").read_text(encoding="utf-8")
        self.assertIn(
            "data-moe-clipboard-bridge",
            content_js.replace(
                "dataset.moeClipboardBridge", "data-moe-clipboard-bridge"
            ),
        )
        self.assertIn(
            "event.source !== window || event.origin !== window.location.origin",
            content_js,
        )
        self.assertIn("bridgeReady", content_js)
        self.assertIn("bridgeDisconnected", content_js)
        self.assertIn("bridgePing", content_js)
        self.assertIn("scheduleCopyHint", content_js)
        self.assertIn("TRUST_STATE", content_js)
        self.assertIn("portTrusted", content_js)

    def test_background_tracks_last_hash_for_loop_prevention(self) -> None:
        background_js = (EXTENSION_DIR / "background.js").read_text(encoding="utf-8")
        offscreen_js = (EXTENSION_DIR / "offscreen.js").read_text(encoding="utf-8")
        popup_js = (EXTENSION_DIR / "popup.js").read_text(encoding="utf-8")
        self.assertIn("lastSyncedHash", background_js)
        self.assertIn("chrome.storage?.session", background_js)
        self.assertIn("normalizeClipboardText", background_js)
        self.assertIn("OFFSCREEN_CLIPBOARD_OBSERVED", background_js)
        self.assertIn("EDITOR_CLIPBOARD_UPDATE", background_js)
        self.assertIn("sendToDistinctOrigins", background_js)
        self.assertIn("portOrigin", background_js)
        self.assertIn("trustedOrigins", background_js)
        self.assertIn("isOriginTrusted", background_js)
        self.assertIn("POPUP_SET_ORIGIN_TRUST", background_js)
        self.assertIn("TRUST_STATE", background_js)
        self.assertIn("response.ok === false", background_js)
        self.assertIn("POPUP_SET_ORIGIN_TRUST", popup_js)
        self.assertIn("normalizeText", offscreen_js)
        self.assertIn("sendResponse({ ok })", offscreen_js)


if __name__ == "__main__":
    unittest.main()
