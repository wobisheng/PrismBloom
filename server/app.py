"""Expose the shared browser UI and translate authenticated actions into device commands."""

import secrets
import time
from collections import deque
from dataclasses import dataclass
from pathlib import Path
from threading import Condition
from urllib.parse import urlsplit

from flask import (
    Flask,
    Request,
    Response,
    abort,
    redirect,
    render_template_string,
    request,
    send_from_directory,
    session,
)
from werkzeug.wsgi import get_host

from ota import MAX_IMAGE, UPLOAD_CHUNK_BYTES, FirmwareUpdates

SPRITE_BYTES = 432
PALETTE_BYTES = 48
FISH_SLOTS, PLANT_SLOT, BIRD_SLOT, SIGN_SLOT = 3, 3, 4, 5
RAIN_VERSION = 6
STUDIO_VERSION, STUDIO_COMMAND, STUDIO_TAG = 7, 4, 0x70
FIREWORKS_VERSION, FIREWORKS_COMMAND, FIREWORKS_ACTION = 8, 5, 14
LANDSCAPE_VERSION, LANDSCAPE_COMMAND, LANDSCAPE_ACTION = 9, 6, 15
SCENERY_VERSION = 10
OBJECT_VERSION = 11
CLOUDS_VERSION, CLOUDS_COMMAND = 12, 7
LANDSCAPE_SUNSET_VERSION = 13
DAY_CYCLE_VERSION, DAY_CYCLE_COMMAND = 14, 8
COMMUNITY_RELAY_VERSION, COMMUNITY_VERSION, COMMUNITY_SCENE = 15, 16, 13
COMMUNITY_OPTIONS_VERSION, COMMUNITY_OPTIONS_COMMAND = 17, 9
DISPLAY_OFFSET_VERSION, DISPLAY_OFFSET_COMMAND = 18, 10
DISPLAY_OFFSET_MIN, DISPLAY_OFFSET_MAX = -60, 60
COMMUNITY_LIMIT, COMMUNITY_LAST_STATUS = 50, 9
COMMUNITY_OPTION_BOUNDS = ((0, COMMUNITY_LIMIT), (1, COMMUNITY_LIMIT), (0, 4))
SKY_SCENES = (1, 2, 3, 9, 10, 11)
LANDSCAPE_FIRST, LANDSCAPE_COUNT, LANDSCAPE_STRIDE = 7, 6, 16
FIREWORKS_BYTES = 8
STUDIO_CLOCK = 4
STUDIO_CHUNK, STUDIO_PACKET, STUDIO_REPLY = 1400, 1421, 1408
# Protocol version -> (configuration bytes after the ACK header, optional sprite count).
LANDSCAPE_BYTES = 12 + FIREWORKS_BYTES + LANDSCAPE_COUNT * LANDSCAPE_STRIDE
DAY_CYCLE_BYTES = LANDSCAPE_BYTES + 2
SYNC_FORMATS = {
    1: (7, 4),
    2: (9, 5),
    3: (11, 5),
    4: (12, 5),
    5: (12, 6),
    RAIN_VERSION: (12, 6),
    STUDIO_VERSION: (12, 6),
    FIREWORKS_VERSION: (12 + FIREWORKS_BYTES, 6),
    LANDSCAPE_VERSION: (LANDSCAPE_BYTES, 6),
    SCENERY_VERSION: (LANDSCAPE_BYTES, 6),
    OBJECT_VERSION: (LANDSCAPE_BYTES, 6),
    CLOUDS_VERSION: (LANDSCAPE_BYTES + 1, 6),
    LANDSCAPE_SUNSET_VERSION: (LANDSCAPE_BYTES + 1, 6),
    DAY_CYCLE_VERSION: (DAY_CYCLE_BYTES, 6),
    COMMUNITY_RELAY_VERSION: (DAY_CYCLE_BYTES + 6, 6),
    COMMUNITY_VERSION: (DAY_CYCLE_BYTES + 2, 6),
    COMMUNITY_OPTIONS_VERSION: (DAY_CYCLE_BYTES + 5, 6),
    DISPLAY_OFFSET_VERSION: (DAY_CYCLE_BYTES + 7, 6),
}
ACK_HEADER = 6
SYNC_LENGTHS = {
    ACK_HEADER + fields + extra
    for fields, sprites in SYNC_FORMATS.values()
    for extra in (0, SPRITE_BYTES * sprites)
}
NO_COMMAND, SEND_COMMAND, NEED_ASSETS, INVALID_SYNC = range(4)
ONLINE_SECONDS = 12
COMMAND_SECONDS = 8
OCTET_STREAM = "application/octet-stream"
OTA_UPLOAD_LIMITS = {"ota_upload": MAX_IMAGE, "ota_upload_chunk": UPLOAD_CHUNK_BYTES}
DEFAULT_SETTINGS = bytes((12, 65, 0, 60, 1, 1, 1, 0, 0, 1, 3, 0))
DEFAULT_FIREWORKS = bytes((0, 0, 2, 3, 4, 255, 164, 83))
DEFAULT_LANDSCAPES = tuple(
    map(
        bytes,
        (
            (3, 3, 4, 5, 6, 5, 0, 3, 4, 4, 105, 246, 180, 145, 105, 236),
            (3, 3, 4, 6, 0, 5, 0, 0, 4, 4, 255, 178, 153, 235, 47, 21),
            (4, 4, 4, 5, 5, 4, 0, 3, 4, 4, 158, 89, 134, 255, 201, 127),
            (3, 1, 4, 5, 4, 4, 0, 3, 5, 3, 236, 208, 142, 113, 190, 224),
            (3, 7, 3, 6, 7, 4, 0, 3, 5, 6, 235, 119, 68, 253, 199, 110),
            (4, 6, 5, 5, 7, 4, 0, 3, 4, 4, 157, 145, 236, 114, 222, 243),
        ),
    )
)
SETTING_NAMES = (
    "fish",
    "bubbles",
    "plants",
    "brightness",
    "current",
    "rotate",
    "mirror",
    "scene",
    "sky",
    "mountains",
    "grass",
    "city",
)
LOGIN = """<!doctype html>
<html lang="zh-CN">
<head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="theme-color" content="#f4f4f5">
<title>棱镜万花 · 远程控制登录</title><link rel="stylesheet" href="/app.css">
<link rel="stylesheet" href="/theme.css"></head>
<body><main class="login"><section class="panel network">
<h1>远程控制登录</h1>
{% if failed %}<p role="alert">登录失败，请检查遥控口令。</p>{% endif %}
<form method="post">
<input type="hidden" name="nonce" value="{{ nonce }}">
<label>遥控口令<input type="password" name="key" autocomplete="current-password" maxlength="128" required autofocus></label>
<button type="submit" class="primary">登录</button>
</form></section></main></body></html>"""


def valid_settings(
    data,
    *,
    allow_rain=False,
    allow_studio=False,
    allow_fireworks=False,
    allow_landscapes=False,
    new_times=False,
    community=False,
):
    if len(data) not in (7, 9, 11, 12):
        return False
    (
        fish,
        bubbles,
        plants,
        brightness,
        current,
        rotate,
        mirror,
        scene,
        sky,
        mountains,
        grass,
        city,
    ) = data + DEFAULT_SETTINGS[len(data) :]
    extended = len(data) >= 11
    max_scene = (
        COMMUNITY_SCENE
        if community
        else 12
        if allow_landscapes
        else 6
        if allow_fireworks
        else 5
        if allow_studio
        else 4
    )
    if len(data) < 12:
        max_scene = 2 if extended else 1
    max_weather = 4 if allow_rain else 3
    return (
        fish <= 18
        and bubbles <= 100
        and plants <= 4
        and 5 <= brightness <= 100
        and current <= 3
        and rotate <= 1
        and mirror <= 1
        and scene <= max_scene
        and sky <= (max_weather if extended else 2)
        and mountains <= 1
        and (0 if new_times else 1) <= grass <= max_weather
        and city <= max_weather + new_times
    )


def valid_settings_packet(data, **options):
    if len(data) in (7, 9):
        return valid_settings(data, **options)
    if len(data) not in (8, 11, 13, 14):
        return False
    mask_bytes = 1 if len(data) == 8 else 2
    mask = int.from_bytes(data[:mask_bytes], "little")
    values = data[mask_bytes:]
    if not 0 < mask < 1 << len(values):
        return False
    return valid_settings(
        bytes(value if mask & (1 << i) else DEFAULT_SETTINGS[i] for i, value in enumerate(values)),
        **options,
    )


def valid_sprite(data):
    return len(data) == SPRITE_BYTES and max(data[PALETTE_BYTES:]) < 16


def valid_fireworks(data, *, scenery=False):
    if len(data) != FIREWORKS_BYTES:
        return False
    kind, palette, count, size, interval, *_ = data
    return (
        kind <= 5 + scenery
        and palette <= 6 + scenery
        and 1 <= count <= 5
        and 1 <= size <= 5
        and interval <= 15
    )


def valid_landscape(scene, data, *, scenery=False, sunset=False, new_times=False):
    if len(data) != LANDSCAPE_STRIDE:
        return False
    speed, amount, size, glow, interval, detail, style, flags, extra, secondary, *_ = data
    if scenery and scene == 12:
        flags_valid = ((flags >> 2) & 3) <= 2 and flags >> 4 <= 8
    elif new_times and 9 <= scene <= 11:
        flags_valid = flags <= 15
    elif sunset and scene in (9, 10):
        flags_valid = flags <= 11
    else:
        flags_valid = flags <= (7 if scenery and 9 <= scene <= 11 else 3)
    return (
        1 <= speed <= 8
        and amount <= 12
        and 1 <= size <= 8
        and 1 <= glow <= 8
        and interval <= 15
        and detail <= 8
        and style <= 2
        and flags_valid
        and extra <= 8
        and secondary <= 8
    )


def valid_action(data):
    if not data:
        return False
    code = data[0]
    if code in (2, 3, 4):
        return len(data) == 3
    if code in (1, 5, 7, 9, 11, 12, 13):
        return len(data) == 3 and max(data[1:]) < 120
    if code == FIREWORKS_ACTION:
        return len(data) == 3 and data[1] < 120 and data[2] < 86
    if code == LANDSCAPE_ACTION:
        if (
            len(data) not in (5, 7)
            or not LANDSCAPE_FIRST <= data[1] < LANDSCAPE_FIRST + LANDSCAPE_COUNT
        ):
            return False
        scene, action = data[1:3]
        if action == 3:
            return len(data) == 7 and scene in (7, 12) and max(data[3:]) < 120
        return (
            len(data) == 5
            and action <= 2
            and (action != 2 or scene in (9, 11))
            and (action != 0 or scene != 9)
            and max(data[3:]) < 120
        )
    if code in (8, 10):
        return len(data) == 2 and data[1] <= 1
    if code == 6:
        return 6 <= len(data) <= 42 and not len(data) % 2 and data[1] < 5 and max(data[2:]) < 120
    return False


@dataclass
class Command:
    id: int
    opcode: int
    data: bytes
    expires: float
    result: bool | bytes | None = None


def signed_byte(value):
    return value if value < 128 else value - 256


class Bridge:
    """Share one device snapshot and a FIFO command queue between the two listeners."""

    def __init__(self):
        self.lock = Condition()
        self.pending = deque()
        self.next_id = secrets.randbelow(0xFFFFFFFF) + 1
        self.last_seen = None
        self.settings = DEFAULT_SETTINGS
        self.fireworks = DEFAULT_FIREWORKS
        self.landscapes = DEFAULT_LANDSCAPES
        self.clouds_hidden = 0
        self.day_cycle = 0
        self.community_count = 0
        self.community_status = 0
        self.community_options = None
        self.display_offset = self.display_offset_saved = None
        self.sprites = None
        self.version = None

    def online(self):
        return self.last_seen is not None and time.monotonic() - self.last_seen < ONLINE_SECONDS

    def state(self):
        with self.lock:
            data = dict(zip(SETTING_NAMES, self.settings))
            sprites = self.sprites or ()
            occupied = [
                i < len(sprites) and any(sprites[i][PALETTE_BYTES:]) for i in range(SIGN_SLOT + 1)
            ]
            version = self.version or 0
            return dict(
                data,
                slots=occupied[:FISH_SLOTS],
                plant_custom=occupied[PLANT_SLOT],
                bird_custom=occupied[BIRD_SLOT],
                sky_supported=(self.version or 0) >= 2,
                landscape_supported=(self.version or 0) >= 3,
                city_supported=version >= 4,
                lantern_supported=version >= 4,
                play_supported=version >= 5,
                rain_supported=version >= RAIN_VERSION,
                studio_supported=version >= STUDIO_VERSION,
                fireworks_supported=version >= FIREWORKS_VERSION,
                fireworks=list(self.fireworks),
                landscapes_supported=version >= LANDSCAPE_VERSION,
                scenery_supported=version >= SCENERY_VERSION,
                static_sprites_supported=version >= OBJECT_VERSION,
                clouds_supported=version >= CLOUDS_VERSION,
                clouds_hidden=self.clouds_hidden,
                landscape_sunset_supported=version >= LANDSCAPE_SUNSET_VERSION,
                day_cycle_supported=version >= DAY_CYCLE_VERSION,
                day_cycle=self.day_cycle,
                community_supported=version >= COMMUNITY_RELAY_VERSION,
                community_count=self.community_count,
                community_status="upgrade"
                if version == COMMUNITY_RELAY_VERSION
                else self.community_status,
                community_options=self.community_options,
                display_offset=self.display_offset,
                display_offset_saved=self.display_offset_saved,
                landscapes=[list(options) for options in self.landscapes],
                sign_custom=occupied[SIGN_SLOT],
                online=self.online(),
            )

    def sync(self, packet):
        """Validate a versioned state packet, handle its ACK and return the next command."""
        if len(packet) not in SYNC_LENGTHS or packet[0] not in SYNC_FORMATS:
            return bytes((INVALID_SYNC,))
        version = packet[0]
        fields, asset_count = SYNC_FORMATS[version]
        header = ACK_HEADER + fields
        if len(packet) not in (header, header + SPRITE_BYTES * asset_count):
            return bytes((INVALID_SYNC,))
        has_fireworks = version >= FIREWORKS_VERSION
        has_landscapes = version >= LANDSCAPE_VERSION
        has_scenery = version >= SCENERY_VERSION
        has_clouds = version >= CLOUDS_VERSION
        new_times = version >= DAY_CYCLE_VERSION
        direct_community = version >= COMMUNITY_VERSION
        has_community = version >= COMMUNITY_RELAY_VERSION
        options_end = header
        offset = saved_offset = None
        if version >= DISPLAY_OFFSET_VERSION:
            options_end -= 2
            offset, saved_offset = map(signed_byte, packet[options_end:header])
            if not all(
                DISPLAY_OFFSET_MIN <= value <= DISPLAY_OFFSET_MAX
                for value in (offset, saved_offset)
            ):
                return bytes((INVALID_SYNC,))
        options = (
            list(packet[options_end - 3 : options_end])
            if version >= COMMUNITY_OPTIONS_VERSION
            else None
        )
        if options is not None and not all(
            lo <= value <= hi for value, (lo, hi) in zip(options, COMMUNITY_OPTION_BOUNDS)
        ):
            return bytes((INVALID_SYNC,))
        community_end = options_end - (3 if options is not None else 0)
        config_tail = community_end - (2 if direct_community else 6 if has_community else 0)
        community_count, community_status = (
            packet[config_tail:community_end] if direct_community else (0, 0)
        )
        if community_count > COMMUNITY_LIMIT or community_status > COMMUNITY_LAST_STATUS:
            return bytes((INVALID_SYNC,))
        landscapes_end = config_tail - int(has_clouds) - int(new_times)
        clouds_hidden = packet[landscapes_end] if has_clouds else 0
        day_cycle = packet[config_tail - 1] if new_times else 0
        config_end = (
            landscapes_end - LANDSCAPE_COUNT * LANDSCAPE_STRIDE
            if has_landscapes
            else landscapes_end
        )
        settings_end = config_end - FIREWORKS_BYTES if has_fireworks else config_end
        settings = packet[ACK_HEADER:settings_end]
        fireworks = packet[settings_end:config_end] if has_fireworks else DEFAULT_FIREWORKS
        landscapes = (
            tuple(
                packet[i : i + LANDSCAPE_STRIDE]
                for i in range(config_end, landscapes_end, LANDSCAPE_STRIDE)
            )
            if has_landscapes
            else DEFAULT_LANDSCAPES
        )
        if (
            (clouds_hidden | day_cycle) >= 1 << len(SKY_SCENES)
            or packet[5] not in (0, 1)
            or not valid_settings(
                settings,
                allow_rain=version >= RAIN_VERSION,
                allow_studio=version >= STUDIO_VERSION,
                allow_fireworks=has_fireworks,
                allow_landscapes=has_landscapes,
                new_times=new_times,
                community=has_community,
            )
            or not valid_fireworks(fireworks, scenery=has_scenery)
            or not all(
                valid_landscape(
                    LANDSCAPE_FIRST + i,
                    setup,
                    scenery=has_scenery,
                    sunset=version >= LANDSCAPE_SUNSET_VERSION,
                    new_times=new_times,
                )
                for i, setup in enumerate(landscapes)
            )
        ):
            return bytes((INVALID_SYNC,))
        sprites = None
        if len(packet) > header:
            sprites = tuple(
                packet[i : i + SPRITE_BYTES] for i in range(header, len(packet), SPRITE_BYTES)
            )
            if not all(map(valid_sprite, sprites)):
                return bytes((INVALID_SYNC,))
        ack = int.from_bytes(packet[1:5], "big")
        with self.lock:
            if sprites is not None:
                self.sprites = sprites
                self.version = version
            if self.sprites is None or self.version != version:
                return bytes((NEED_ASSETS,))
            self.settings = settings + DEFAULT_SETTINGS[len(settings) :]
            self.fireworks = fireworks
            self.landscapes = landscapes
            self.clouds_hidden = clouds_hidden
            self.day_cycle = day_cycle
            self.community_count = community_count
            self.community_status = community_status
            self.community_options = options
            self.display_offset, self.display_offset_saved = offset, saved_offset
            self.last_seen = time.monotonic()
            if (
                self.pending
                and self.pending[0].opcode != STUDIO_COMMAND
                and self.pending[0].id == ack
            ):
                self.pending.popleft().result = bool(packet[5])
                self.lock.notify_all()
            while self.pending and self.pending[0].expires <= self.last_seen:
                self.pending.popleft()
            if not self.pending:
                if version >= STUDIO_VERSION:
                    return bytes((STUDIO_CLOCK,)) + int(time.time()).to_bytes(4, "big")
                return bytes((NO_COMMAND,))
            command = self.pending[0]
            return (
                bytes((SEND_COMMAND,))
                + command.id.to_bytes(4, "big")
                + bytes((command.opcode,))
                + command.data
            )

    def studio_report(self, packet):
        size = int.from_bytes(packet[5:7], "big")
        if packet[0] != STUDIO_TAG or not 1 <= size <= 1 + STUDIO_CHUNK:
            return bytes((INVALID_SYNC,))
        ack = int.from_bytes(packet[1:5], "big")
        with self.lock:
            if (
                self.pending
                and self.pending[0].opcode == STUDIO_COMMAND
                and self.pending[0].id == ack
            ):
                self.pending.popleft().result = packet[7 : 7 + size]
                self.lock.notify_all()
        return bytes((NO_COMMAND,))

    def send(self, opcode, data):
        """Wait for the device to acknowledge a queued command before replying to HTTP."""
        with self.lock:
            if not self.online():
                abort(503, "Device offline")
            if len(self.pending) >= 5:
                abort(429, "Device busy")
            command = Command(self.next_id, opcode, data, time.monotonic() + COMMAND_SECONDS)
            self.next_id = self.next_id % 0xFFFFFFFF + 1
            self.pending.append(command)
            while command.result is None:
                remaining = command.expires - time.monotonic()
                if remaining <= 0:
                    if command in self.pending:
                        self.pending.remove(command)
                    abort(504, "Device confirmation timed out")
                self.lock.wait(remaining)
            if isinstance(command.result, bytes):
                return Response(command.result, mimetype=OCTET_STREAM)
            if not command.result:
                abort(502, "Device could not apply the command")
        return Response("OK", mimetype="text/plain")


class PrismRequest(Request):
    """Set per-endpoint body limits without mutating Flask's request properties."""

    @property
    def max_content_length(self):
        return OTA_UPLOAD_LIMITS.get(self.endpoint, super().max_content_length)


def create_app(bridge, origin, admin_key, session_key, firmware_updates=None):
    origin = origin.rstrip("/")
    parsed = urlsplit(origin)
    if (
        parsed.scheme not in ("http", "https")
        or not parsed.hostname
        or parsed.path
        or parsed.query
        or parsed.fragment
        or parsed.username
    ):
        raise ValueError("Provide the browser's HTTP or HTTPS origin")

    # Release archives bundle web/ beside app.py. A checkout shares the firmware assets.
    root = Path(__file__).resolve().parent
    web = root / "web" if (root / "web").is_dir() else root.parent / "main" / "web"
    app = Flask(__name__, static_folder=None)
    app.request_class = PrismRequest
    firmware_updates = firmware_updates if firmware_updates is not None else FirmwareUpdates()
    app.config.update(
        SECRET_KEY=session_key,
        SESSION_COOKIE_SECURE=parsed.scheme == "https",
        SESSION_COOKIE_HTTPONLY=True,
        SESSION_COOKIE_SAMESITE="Strict",
        PERMANENT_SESSION_LIFETIME=12 * 3600,
        SESSION_REFRESH_EACH_REQUEST=False,
        MAX_CONTENT_LENGTH=2048,
    )

    @app.before_request
    def enforce_request_limits():
        get_host(request.environ, trusted_hosts=[parsed.hostname])
        length = request.content_length
        limit = request.max_content_length
        if length is not None and limit is not None and length > limit:
            abort(413)

    @app.after_request
    def security_headers(response):
        response.headers["Cache-Control"] = "no-store"
        response.headers["X-Content-Type-Options"] = "nosniff"
        response.headers["Referrer-Policy"] = "same-origin"
        response.headers["Content-Security-Policy"] = (
            "default-src 'self'; style-src 'self'; img-src 'self' data:; "
            "object-src 'none'; frame-ancestors 'none'; base-uri 'none'; form-action 'self'"
        )
        return response

    def require_admin():
        if not session.get("admin"):
            abort(401)
        if request.method != "GET" and request.headers.get("Origin") != origin:
            response = app.json.response(
                error=f"请从 {origin} 打开远控网页。浏览器地址和 --web-origin 的端口须一致。"
            )
            response.status_code = 403
            abort(response)

    def binary_packet():
        if request.mimetype != OCTET_STREAM:
            abort(415)
        limit = request.max_content_length
        if limit is None:
            return request.get_data()
        data = request.stream.read(limit + 1)
        if len(data) > limit:
            abort(413)
        return data

    @app.get("/healthz")
    def health():
        return Response("OK", mimetype="text/plain", headers={"X-PrismFish-OTA": "chunked-v2"})

    @app.route("/login", methods=("GET", "POST"))
    def login():
        failed = False
        if request.method == "POST":
            nonce = session.pop("nonce", None)
            if request.headers.get("Origin") != origin:
                abort(403, f"请通过 {origin} 打开遥控页后重新登录。")
            if not nonce or request.form.get("nonce") != nonce:
                abort(403, "登录页已过期。请重新打开登录页，然后输入口令。")
            if secrets.compare_digest(request.form.get("key", "").encode(), admin_key.encode()):
                session.clear()
                session["admin"] = True
                session.permanent = True
                return redirect("/", code=303)
            failed = True
        session["nonce"] = secrets.token_urlsafe(24)
        return render_template_string(
            LOGIN, failed=failed, nonce=session["nonce"]
        ), 401 if failed else 200

    @app.get("/")
    def index():
        if not session.get("admin"):
            return redirect("/login")
        return send_from_directory(web, "index.html")

    @app.get("/<any(app.css,theme.css,app.js,studio.js,landscapes.js):asset>")
    def public_asset(asset):
        return send_from_directory(web, asset)

    @app.get("/api/state")
    def state():
        require_admin()
        return bridge.state()

    @app.get("/api/ota")
    def ota_status():
        require_admin()
        return firmware_updates.snapshot()

    @app.post("/api/ota")
    def ota_upload():
        require_admin()
        image = binary_packet()
        try:
            firmware_updates.publish(image)
        except ValueError as error:
            return {"error": str(error)}, 400
        except RuntimeError as error:
            return {"error": str(error)}, 409
        return firmware_updates.snapshot(), 202

    @app.post("/api/ota/upload")
    def ota_upload_start():
        require_admin()
        size = binary_packet()
        if len(size) != 4:
            return {"error": "固件上传信息不完整。请刷新远控页。"}, 400
        try:
            upload_id = firmware_updates.start_upload(int.from_bytes(size, "big"))
        except ValueError as error:
            return {"error": str(error)}, 400
        except RuntimeError as error:
            return {"error": str(error)}, 409
        return {"id": upload_id, "chunk_bytes": UPLOAD_CHUNK_BYTES}, 201

    @app.post("/api/ota/upload/<upload_id>/<int:offset>")
    def ota_upload_chunk(upload_id, offset):
        require_admin()
        part = binary_packet()
        try:
            return firmware_updates.append_upload(upload_id, offset, part)
        except ValueError as error:
            return {"error": str(error)}, 400
        except RuntimeError as error:
            return {"error": str(error)}, 409

    @app.put("/api/settings")
    def settings():
        require_admin()
        data = binary_packet()
        if not valid_settings_packet(
            data,
            allow_rain=True,
            allow_studio=True,
            allow_fireworks=True,
            allow_landscapes=True,
            new_times=True,
            community=True,
        ):
            abort(400)
        version_required = {11: 2, 13: 3, 14: 4}.get(len(data), 2 if len(data) == 9 else 1)
        version = bridge.version or 0
        if version < version_required or (
            version < RAIN_VERSION and not valid_settings_packet(data)
        ):
            abort(409)
        if version < STUDIO_VERSION and not valid_settings_packet(data, allow_rain=True):
            abort(409)
        if version < FIREWORKS_VERSION and not valid_settings_packet(
            data, allow_rain=True, allow_studio=True
        ):
            abort(409)
        if version < LANDSCAPE_VERSION and not valid_settings_packet(
            data, allow_rain=True, allow_studio=True, allow_fireworks=True
        ):
            abort(409)
        if not valid_settings_packet(
            data,
            allow_rain=True,
            allow_studio=True,
            allow_fireworks=True,
            allow_landscapes=True,
            new_times=version >= DAY_CYCLE_VERSION,
            community=version >= COMMUNITY_RELAY_VERSION,
        ):
            abort(409)
        return bridge.send(1, data)

    @app.put("/api/fireworks")
    def fireworks():
        require_admin()
        data = binary_packet()
        if not valid_fireworks(data, scenery=True):
            abort(400)
        version = bridge.version or 0
        if version < FIREWORKS_VERSION or (version < SCENERY_VERSION and not valid_fireworks(data)):
            abort(409)
        return bridge.send(FIREWORKS_COMMAND, data)

    def sky_switch(version_required, command):
        require_admin()
        data = binary_packet()
        if len(data) != 2 or data[0] not in SKY_SCENES or data[1] not in (0, 1):
            abort(400)
        if (bridge.version or 0) < version_required:
            abort(409)
        return bridge.send(command, data)

    @app.put("/api/clouds")
    def clouds():
        return sky_switch(CLOUDS_VERSION, CLOUDS_COMMAND)

    @app.put("/api/day-cycle")
    def day_cycle():
        return sky_switch(DAY_CYCLE_VERSION, DAY_CYCLE_COMMAND)

    @app.put("/api/community")
    def community():
        require_admin()
        data = binary_packet()
        if len(data) != 2 or data[0] >= len(COMMUNITY_OPTION_BOUNDS):
            abort(400)
        lo, hi = COMMUNITY_OPTION_BOUNDS[data[0]]
        if not lo <= data[1] <= hi:
            abort(400)
        if (bridge.version or 0) < COMMUNITY_OPTIONS_VERSION:
            abort(409)
        return bridge.send(COMMUNITY_OPTIONS_COMMAND, data)

    @app.put("/api/display-offset")
    def display_offset():
        require_admin()
        data = binary_packet()
        if (
            len(data) != 2
            or data[0] > 1
            or not DISPLAY_OFFSET_MIN <= signed_byte(data[1]) <= DISPLAY_OFFSET_MAX
        ):
            abort(400)
        if (bridge.version or 0) < DISPLAY_OFFSET_VERSION:
            abort(409)
        return bridge.send(DISPLAY_OFFSET_COMMAND, data)

    @app.put("/api/landscapes")
    def landscapes():
        require_admin()
        data = binary_packet()
        if (
            not data
            or not LANDSCAPE_FIRST <= data[0] < LANDSCAPE_FIRST + LANDSCAPE_COUNT
            or not valid_landscape(data[0], data[1:], scenery=True, sunset=True, new_times=True)
        ):
            abort(400)
        version = bridge.version or 0
        if version < LANDSCAPE_VERSION or not valid_landscape(
            data[0],
            data[1:],
            scenery=version >= SCENERY_VERSION,
            sunset=version >= LANDSCAPE_SUNSET_VERSION,
            new_times=version >= DAY_CYCLE_VERSION,
        ):
            abort(409)
        return bridge.send(LANDSCAPE_COMMAND, data)

    @app.post("/api/studio")
    def studio():
        require_admin()
        if (bridge.version or 0) < STUDIO_VERSION:
            abort(409)
        data = binary_packet()
        if not 1 <= len(data) <= STUDIO_PACKET:
            abort(400)
        if data[0] == 6:
            abort(410)
        if data[0] in (10, 11) and (bridge.version or 0) < OBJECT_VERSION:
            abort(409)
        return bridge.send(STUDIO_COMMAND, data)

    @app.post("/api/action")
    def action():
        require_admin()
        data = binary_packet()
        if not valid_action(data):
            abort(400)
        minimum = {LANDSCAPE_ACTION: LANDSCAPE_VERSION, FIREWORKS_ACTION: FIREWORKS_VERSION}.get(
            data[0], 5 if data[0] >= 5 else 1
        )
        if (bridge.version or 0) < minimum:
            abort(409)
        return bridge.send(2, data)

    @app.route("/api/fish/<int:slot>", methods=("GET", "PUT"))
    @app.route("/api/plant", methods=("GET", "PUT"))
    @app.route("/api/bird", methods=("GET", "PUT"))
    @app.route("/api/sign", methods=("GET", "PUT"))
    def sprite(slot=None):
        require_admin()
        if slot is not None and slot >= FISH_SLOTS:
            abort(404)
        if slot is None:
            slot = {"/api/plant": PLANT_SLOT, "/api/bird": BIRD_SLOT, "/api/sign": SIGN_SLOT}[
                request.path
            ]
        if request.method == "GET":
            with bridge.lock:
                if bridge.sprites is None or not bridge.online():
                    abort(503)
                if slot >= len(bridge.sprites):
                    abort(404)
                return Response(bridge.sprites[slot], mimetype=OCTET_STREAM)
        if slot == BIRD_SLOT and (bridge.version or 0) < 2:
            abort(404)
        if slot == SIGN_SLOT and (bridge.version or 0) < 5:
            abort(404)
        data = binary_packet()
        if not valid_sprite(data):
            abort(400)
        return bridge.send(3, bytes((slot,)) + data)

    return app
