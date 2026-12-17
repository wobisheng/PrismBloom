"""Run with python -m unittest discover -s tests, without a network or a board."""

import os
import re
import secrets
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SERVER = Path(os.environ.get("PRISMFISH_SERVER", ROOT / "server"))
WEB = ROOT / "main" / "web"
sys.path.insert(0, str(SERVER))

from app import Bridge, create_app  # noqa: E402
from ota import MAX_IMAGE, UPLOAD_CHUNK_BYTES, FirmwareUpdates, image_version  # noqa: E402

ORIGIN = "http://localhost"
HEADERS = {"Origin": ORIGIN, "Content-Type": "application/octet-stream"}
UPLOAD = "/api/ota/upload"


class RelayTests(unittest.TestCase):
    def setUp(self):
        self.updates = FirmwareUpdates()
        self.password = secrets.token_urlsafe(32)
        app = create_app(Bridge(), ORIGIN, self.password, secrets.token_urlsafe(32), self.updates)
        app.testing = True
        self.client = app.test_client()

    def login(self):
        page = self.client.get("/login")
        nonce = re.search(rb'name="nonce" value="([^"]+)"', page.data)[1].decode()
        result = self.client.post(
            "/login", data={"key": self.password, "nonce": nonce}, headers={"Origin": ORIGIN}
        )
        self.assertEqual(result.status_code, 303)

    def test_assets_match_firmware(self):
        self.assertEqual(self.client.get("/").status_code, 302)
        self.login()
        manifest = (ROOT / "main" / "CMakeLists.txt").read_text(encoding="utf-8")
        for path in WEB.iterdir():
            with self.subTest(asset=path.name):
                self.assertIn(f'"web/{path.name}"', manifest)
                route = "/" if path.name == "index.html" else "/" + path.name
                with self.client.get(route) as response:
                    self.assertEqual(response.status_code, 200)
                    self.assertEqual(response.data, path.read_bytes())

    def test_upload_permissions_and_size(self):
        self.assertEqual(self.client.get("/api/ota").status_code, 401)
        self.login()
        size = MAX_IMAGE.to_bytes(4, "big")
        wrong_origin = {**HEADERS, "Origin": "http://example.test"}
        self.assertEqual(self.client.post(UPLOAD, data=size, headers=wrong_origin).status_code, 403)
        self.assertEqual(self.client.post(UPLOAD, data=size, headers=HEADERS).status_code, 409)
        self.assertEqual(self.client.get("/api/ota").json["upload_chunk_bytes"], UPLOAD_CHUNK_BYTES)
        with self.assertRaises(ValueError):
            image_version(bytes(8192))

    def test_signed_build_upload(self):
        path = Path(os.environ.get("PRISMFISH_OTA", ROOT / "build" / "neon_aquarium.bin"))
        if not path.is_file() and "PRISMFISH_OTA" not in os.environ:
            self.skipTest("Build the firmware first or set PRISMFISH_OTA")
        image = path.read_bytes()
        self.assertTrue(image_version(image).startswith("ota-"))
        self.login()
        self.updates.report(b"\x80" + bytes(9) + MAX_IMAGE.to_bytes(4, "big"))
        reply = self.client.post(UPLOAD, data=len(image).to_bytes(4, "big"), headers=HEADERS)
        self.assertEqual(reply.status_code, 201)
        route = f"{UPLOAD}/{reply.json['id']}"
        step = reply.json["chunk_bytes"]
        self.assertEqual(step, UPLOAD_CHUNK_BYTES)
        oversized = self.client.post(f"{route}/0", data=image[: step + 1], headers=HEADERS)
        self.assertEqual(oversized.status_code, 413)
        for offset in range(0, len(image), step):
            chunk = image[offset : offset + step]
            result = self.client.post(f"{route}/{offset}", data=chunk, headers=HEADERS)
            self.assertEqual(result.status_code, 200)
            self.assertEqual(result.json["received"], offset + len(chunk))
        self.assertTrue(result.json["complete"])
        self.assertEqual(self.updates.job.image, image)
