"""Buffer browser uploads and serve firmware chunks requested by the device."""

import hashlib
import secrets
import struct
from dataclasses import dataclass
from threading import Lock
from time import monotonic

REPORT_BYTES = 14
REPORT_TYPE = 0x80
ZERO = b"\x00"
CANCEL = b"\x06"
CHUNK_BYTES = 4096
MAX_IMAGE = 0x1F0000
UPLOAD_CHUNK_BYTES = 64 * 1024
UPLOAD_TIMEOUT = 300
IDLE, WRITING, REBOOTING, UPDATED, FAILED, ROLLED_BACK = range(6)
TERMINAL = {"updated", "failed", "rolled_back", "timed_out"}


def image_version(image):
    """Check the application header and signature marker. The device verifies the signature."""
    if not 8192 <= len(image) <= MAX_IMAGE or len(image) % 4096 or image[0] != 0xE9:
        raise ValueError("请选择已签名的 ESP32-C6 应用固件，文件名通常为 neon_aquarium.bin。")
    if (
        struct.unpack_from("<H", image, 12)[0] != 13
        or struct.unpack_from("<I", image, 32)[0] != 0xABCD5432
    ):
        raise ValueError("文件不是 ESP32-C6 应用镜像。请使用应用固件，而非合并烧录包。")
    name = image[80:112].split(b"\0", 1)[0]
    version = image[48:80].split(b"\0", 1)[0]
    if (
        name != b"neon_aquarium"
        or not version.startswith(b"ota-")
        or image[-4096:-4094] != b"\xe7\x02"
    ):
        raise ValueError("该镜像未使用鱼缸的 OTA 构建配置或缺少固件签名。")
    return version.decode("ascii", "replace")


@dataclass
class Job:
    id: int
    version: str
    image: bytes
    size: int
    digest: bytes
    last_progress: float
    state: str = "queued"
    written: int = 0
    served_end: int = 0


@dataclass
class Upload:
    id: str
    size: int
    data: bytearray
    last_progress: float
    complete: bool = False


class FirmwareUpdates:
    """Manage a single in-memory update across HTTP and TCP worker threads."""

    def __init__(self):
        self.lock = Lock()
        self.last_seen = None
        self.capacity = 0
        self.device_state = IDLE
        self.job = None
        self.upload = None

    def online(self, now):
        return self.last_seen is not None and now - self.last_seen < 15

    def expire(self, now):
        if self.upload and now - self.upload.last_progress > UPLOAD_TIMEOUT:
            self.upload = None
        if self.job and self.job.state not in TERMINAL and now - self.job.last_progress > 300:
            self.job.state = "timed_out"
            self.job.image = b""

    def snapshot(self):
        with self.lock:
            now = monotonic()
            self.expire(now)
            job = self.job
            return {
                "supported": self.capacity > 0,
                "online": self.online(now),
                "installing": self.device_state in (WRITING, REBOOTING),
                "capacity": self.capacity,
                "upload_chunk_bytes": UPLOAD_CHUNK_BYTES,
                "job": {
                    "version": job.version,
                    "state": job.state,
                    "written": job.written,
                    "total": job.size,
                }
                if job
                else None,
            }

    def publish(self, image):
        with self.lock:
            now = monotonic()
            self.expire(now)
            self.publish_locked(image, now)

    def check_available(self, size, now):
        if not self.online(now):
            raise RuntimeError("未发现在线的 OTA 设备。请等鱼缸重新连上远控服务器。")
        if size > self.capacity:
            raise ValueError("固件超过备用分区容量。请选择签名后的独立应用固件 neon_aquarium.bin。")
        if self.device_state in (WRITING, REBOOTING) or (
            self.job and self.job.state not in TERMINAL
        ):
            raise RuntimeError("已有升级任务进行中。")

    def publish_locked(self, image, now):
        version = image_version(image)
        self.check_available(len(image), now)
        digest = hashlib.sha256(image).digest()
        self.job = Job(secrets.randbelow(0xFFFFFFFF) + 1, version, image, len(image), digest, now)

    def start_upload(self, size):
        if not 8192 <= size <= MAX_IMAGE or size % 4096:
            raise ValueError(
                "应用固件大小不正确。请选择本项目生成的签名应用固件 neon_aquarium.bin。"
            )
        with self.lock:
            now = monotonic()
            self.expire(now)
            self.check_available(size, now)
            self.upload = Upload(secrets.token_urlsafe(18), size, bytearray(), now)
            return self.upload.id

    def append_upload(self, upload_id, offset, part):
        """Accept contiguous chunks and idempotent retries after a lost response."""
        if not part or len(part) > UPLOAD_CHUNK_BYTES:
            raise ValueError("上传分块长度不正确。")
        with self.lock:
            now = monotonic()
            self.expire(now)
            upload = self.upload
            if not upload or upload.id != upload_id:
                raise RuntimeError("上传会话已过期或已被替换。请重新选择固件。")
            end = offset + len(part)
            if end > upload.size or offset > len(upload.data):
                raise ValueError("上传分块偏移不正确。请重新选择固件。")
            if offset < len(upload.data):
                if end > len(upload.data) or upload.data[offset:end] != part:
                    raise ValueError("重试的固件内容与上一次不一致。")
            else:
                upload.data.extend(part)
                upload.last_progress = now
            if len(upload.data) == upload.size and not upload.complete:
                self.publish_locked(bytes(upload.data), now)
                upload.complete = True
            return {"received": len(upload.data), "complete": upload.complete}

    def report(self, packet):
        """Reply to a device poll with an offer, data chunk, cancellation or idle status."""
        kind, state, job_id, offset, capacity = struct.unpack(">BBIII", packet)
        if (
            kind != REPORT_TYPE
            or state > ROLLED_BACK
            or not 0 < capacity <= MAX_IMAGE
            or (state != IDLE and not job_id)
        ):
            return b"\x03"
        with self.lock:
            now = monotonic()
            self.last_seen, self.capacity, self.device_state = now, capacity, state
            self.expire(now)
            job = self.job
            if not job or job.state in TERMINAL:
                return CANCEL if state == WRITING else ZERO
            if job_id != job.id:
                if state == WRITING:
                    return CANCEL
                if state == REBOOTING or job.state == "rebooting":
                    return ZERO
                if job.size > capacity:
                    job.state = "failed"
                    job.image = b""
                    return ZERO
                job.written = job.served_end = 0
                return b"\x04" + struct.pack(">II", job.id, job.size) + job.digest

            if state == WRITING:
                if offset > job.served_end or offset >= job.size:
                    job.state, job.image = "failed", b""
                    return CANCEL
                if offset > job.written or job.state == "queued":
                    job.last_progress = now
                job.written, job.state = offset, "writing"
                chunk = job.image[offset : offset + CHUNK_BYTES]
                job.served_end = max(job.served_end, offset + len(chunk))
                return b"\x05" + struct.pack(">II", job.id, offset) + chunk

            if state == REBOOTING and job.served_end == offset == job.size:
                if job.state != "rebooting":
                    job.last_progress = now
                job.state, job.written = "rebooting", offset
            elif state in (UPDATED, FAILED, ROLLED_BACK):
                success = state == UPDATED and job.served_end == offset == job.size
                job.state = (
                    "updated" if success else "rolled_back" if state == ROLLED_BACK else "failed"
                )
                job.written, job.image = min(offset, job.size), b""
            return ZERO
