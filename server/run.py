"""Start the Windows web console and its single-device TCP relay."""

import argparse
import hmac
import json
import os
import re
import secrets
import socketserver
from pathlib import Path
from threading import BoundedSemaphore, Thread
from time import monotonic
from urllib.parse import urlsplit

from waitress import create_server

from app import INVALID_SYNC, STUDIO_REPLY, SYNC_LENGTHS, Bridge, create_app
from ota import MAX_IMAGE, REPORT_BYTES, FirmwareUpdates

NONCE_BYTES = 16
TAG_BYTES = 32
KEY_FIELDS = ("admin_key", "device_key", "session_key")


def read_exact(connection, length, deadline):
    data = bytearray()
    while len(data) < length:
        remaining = deadline - monotonic()
        if remaining <= 0:
            raise TimeoutError
        connection.settimeout(remaining)
        chunk = connection.recv(length - len(data))
        if not chunk:
            raise EOFError
        data.extend(chunk)
    return bytes(data)


def sign(key, direction, server_nonce, client_nonce, frame):
    """Authenticate one frame using both connection nonces and its direction."""
    return hmac.digest(key, direction + server_nonce + client_nonce + frame, "sha256")


class DeviceConnection(socketserver.BaseRequestHandler):
    def handle(self):
        try:
            deadline = monotonic() + 4
            server_nonce = secrets.token_bytes(NONCE_BYTES)
            self.request.settimeout(4)
            self.request.sendall(server_nonce)
            header = read_exact(self.request, NONCE_BYTES + 2, deadline)
            client_nonce, size = header[:NONCE_BYTES], header[NONCE_BYTES:]
            length = int.from_bytes(size, "big")
            if length not in (REPORT_BYTES, STUDIO_REPLY) and length not in SYNC_LENGTHS:
                return
            data = read_exact(self.request, length, deadline)
            mac = read_exact(self.request, TAG_BYTES, deadline)
            key = self.server.device_key
            signed = sign(key, b"D", server_nonce, client_nonce, size + data)
            if not hmac.compare_digest(signed, mac):
                reply = bytes((INVALID_SYNC,))
            elif length == REPORT_BYTES:
                reply = self.server.updates.report(data)
            elif length == STUDIO_REPLY:
                reply = self.server.bridge.studio_report(data)
            else:
                reply = self.server.bridge.sync(data)
            frame = len(reply).to_bytes(2, "big") + reply
            self.request.settimeout(2)
            self.request.sendall(frame + sign(key, b"S", server_nonce, client_nonce, frame))
        except (OSError, EOFError):
            return


class DeviceServer(socketserver.ThreadingTCPServer):
    daemon_threads = True
    allow_reuse_address = os.name != "nt"
    request_queue_size = 16

    def __init__(self, address, bridge, device_key, updates=None):
        self.bridge = bridge
        self.device_key = device_key
        self.updates = updates if updates is not None else FirmwareUpdates()
        self.workers = BoundedSemaphore(12)
        super().__init__(address, DeviceConnection)

    def process_request(self, request, address):
        if not self.workers.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request, address)
        except BaseException:
            self.workers.release()
            raise

    def process_request_thread(self, request, address):
        try:
            super().process_request_thread(request, address)
        finally:
            self.workers.release()


def load_keys(path):
    """Create credentials once, preserving existing installations on upgrades."""
    created = False
    try:
        with path.open("x", encoding="utf-8") as file:
            keys = {field: secrets.token_urlsafe(32) for field in KEY_FIELDS}
            json.dump(keys, file, indent=2)
            created = True
    except FileExistsError:
        keys = json.loads(path.read_text(encoding="utf-8"))
    values = tuple(keys[field] for field in KEY_FIELDS)
    if len(set(values)) != len(KEY_FIELDS) or not all(
        re.fullmatch(r"[A-Za-z0-9_-]{32,64}", value) for value in values
    ):
        raise ValueError("Configure three different URL-safe keys of 32 to 64 characters")
    return keys, created


def main():
    parser = argparse.ArgumentParser(description="棱镜万花 TCP 中继与网页遥控")
    parser.add_argument("--device-port", type=int, default=8765)
    parser.add_argument("--web-host", default="127.0.0.1")
    parser.add_argument(
        "--web-port",
        type=int,
        help="Local web listener, default 8080 or the public HTTP origin port",
    )
    parser.add_argument("--web-origin", help="Browser origin, such as http://127.0.0.1:8080")
    parser.add_argument(
        "--show-keys", action="store_true", help="Print the saved keys without starting the server"
    )
    args = parser.parse_args()
    public_web = args.web_host not in ("127.0.0.1", "localhost")
    if public_web and not args.web_origin:
        parser.error("--web-origin is required when the web listener is outside localhost")
    try:
        origin_port = urlsplit(args.web_origin).port if args.web_origin else None
    except ValueError as error:
        parser.error(f"Invalid --web-origin: {error}")
    web_port = (
        args.web_port
        if args.web_port is not None
        else (origin_port if public_web and origin_port is not None else 8080)
    )
    if (
        not all(1 <= port <= 65535 for port in (args.device_port, web_port))
        or args.device_port == web_port
    ):
        parser.error("Use two different ports for the web listener and the device TCP listener")
    origin = args.web_origin or f"http://127.0.0.1:{web_port}"
    keys, created = load_keys(Path(__file__).with_name("prismfish-keys.json"))
    if created or args.show_keys:
        print(f"Web login key: {keys['admin_key']}", flush=True)
        print(f"Device key: {keys['device_key']}", flush=True)
    if args.show_keys:
        return
    bridge = Bridge()
    updates = FirmwareUpdates()
    app = create_app(bridge, origin, keys["admin_key"], keys["session_key"], updates)
    with DeviceServer(
        ("0.0.0.0", args.device_port), bridge, keys["device_key"].encode(), updates
    ) as server:
        try:
            web = create_server(
                app, host=args.web_host, port=web_port, threads=12, max_request_body_size=MAX_IMAGE
            )
        except OSError as error:
            parser.exit(1, f"Could not listen on web port {web_port}: {error}\n")
        thread = Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            print(
                f"Device TCP port: {args.device_port}  |  Web listener: {args.web_host}:{web_port}  |  Web: {origin}",
                flush=True,
            )
            web.run()
        finally:
            server.shutdown()
            thread.join()


if __name__ == "__main__":
    main()
