#!/usr/bin/env python3
"""Push a local gallery appearance's raw image to the P4 TF card over TCP.

Usage: python3 tf_push_appearance.py <appearance-id> [more-ids...]

Builds the same 4 KiB header + frame table + H.264 image as the desktop's
usb_sync_appearance_to_tf command, then streams it via control/appearance-tf
write-begin/chunk/commit. On SD EIO the script reboots the device (HTTP /line)
and retries the current image once, so a long multi-image run survives the
card's intermittent write failures.
"""
import base64
import json
import pathlib
import socket
import struct
import sys
import time
import urllib.request

HOST = "192.168.1.97"
PORT = 3333
UART_PORT = "/dev/cu.wchusbserial5CF71963151"
UART_BAUD = 4000000
# Sector-aligned chunks are mandatory: unaligned tail writes force the FATFS
# read-modify-write path, which wedges these cards after ~24 KiB. 4096 keeps
# every fwrite a full-block write from the 4 KiB header offset.
CHUNK = 4096
USE_UART = "--uart" in sys.argv
APP_DIR = pathlib.Path.home() / "Library/Application Support/com.petmanager.desktop/custom-appearances"
FNV_OFF = 0xCBF29CE484222325
FNV_PRIME = 0x100000001B3
MASK = (1 << 64) - 1


def fnv(data, h=FNV_OFF):
    for b in data:
        h = ((h ^ b) * FNV_PRIME) & MASK
    return h


def build_raw_image(appearance_id):
    app_dir = APP_DIR / appearance_id
    root = app_dir / "p4-ready"
    subs = [d for d in root.iterdir() if d.is_dir()]
    if not subs:
        raise RuntimeError(f"no p4-ready pack for {appearance_id}")
    sub = sorted(subs)[-1]
    manifest_text = (sub / "p4/manifest.json").read_text()
    manifest = json.loads(manifest_text)
    pack_id = manifest["packId"]
    videos = sorted(
        (fam["path"], sub / fam["path"])
        for fam in manifest["families"]
        if fam["path"].endswith((".h264", ".mjpg"))
    )
    if not videos or len(videos) > 32:
        raise RuntimeError(f"{appearance_id}: {len(videos)} video families")
    body = bytearray()
    entries = []
    cursor = 4096
    for dev, path in videos:
        data = path.read_bytes()
        while cursor % 4:
            body.append(0)
            cursor += 1
        entries.append((fnv(dev.encode()), cursor, len(data), fnv(data)))
        body.extend(data)
        cursor += len(data)
    img = bytearray(b"\xff" * 4096)
    img[0:8] = b"P4RAW01\0"
    struct.pack_into("<I", img, 8, 1)
    struct.pack_into("<I", img, 12, len(entries))
    struct.pack_into("<I", img, 16, cursor)
    struct.pack_into("<I", img, 20, 0)
    img[24:88] = pack_id.encode()
    for i, (ph, off, size, ck) in enumerate(entries):
        base = 88 + i * 24
        struct.pack_into("<Q", img, base, ph)
        struct.pack_into("<I", img, base + 8, off)
        struct.pack_into("<I", img, base + 12, size)
        struct.pack_into("<Q", img, base + 16, ck)
    img.extend(body)
    return pack_id, bytes(img), manifest_text


class Device:
    """JSONL device link. TCP 3333 stalls mid-transfer on this link, so the
    default (and only proven stable) transport is the 4 Mbaud USB-UART."""
    def __init__(self):
        if USE_UART:
            import serial
            self.buf = b""
            self.hello = None
            for attempt in range(3):
                try:
                    self.serial = serial.Serial(UART_PORT, UART_BAUD, timeout=2)
                    self.buf = b""
                    self.hello = self.raw(8)
                    break
                except (TimeoutError, EOFError, json.JSONDecodeError, OSError):
                    try:
                        self.serial.close()
                    except OSError:
                        pass
                    time.sleep(1)
            if not self.hello:
                raise RuntimeError("uart opened but no hello line")
        else:
            self.connect()

    def connect(self):
        self.s = socket.create_connection((HOST, PORT), timeout=10)
        self.buf = b""

    def raw(self, to=8):
        # The UART link carries every device log line alongside our ACKs.
        # Two hostile artifacts to survive: NUL runs that tear lines
        # (signal-level framing noise) and torn JSON at high throughput.
        deadline = time.time() + to
        while True:
            remaining = deadline - time.time()
            if remaining <= 0:
                raise TimeoutError("no valid JSON line in time")
            if USE_UART:
                self.serial.timeout = min(max(remaining, 0.1), 1.0)
                d = self.serial.read(65536)
            else:
                self.s.settimeout(min(max(remaining, 0.1), 1.0))
                d = self.s.recv(65536)
            if d:
                self.buf += d.replace(b"\x00", b"")
            # A short/empty read on UART is a read timeout, not a close; only
            # TCP EOF actually means the link died.
            if not d and not USE_UART:
                raise EOFError("device closed connection")
            while b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                if not line:
                    continue
                try:
                    return json.loads(line.decode("utf-8", "replace"))
                except json.JSONDecodeError:
                    continue

    def wait_for(self, pred, to=20):
        end = time.time() + to
        while time.time() < end:
            try:
                m = self.raw(1)
            except socket.timeout:
                continue
            if pred(m):
                return m
        return None

    def send(self, topic, payload):
        line = (json.dumps({"topic": topic, "payload": payload}) + "\n").encode()
        if USE_UART:
            # Mirror the desktop client's proven macOS CH343 pacing: 64-byte
            # slices with a 250 us gap and NEVER a flush (tcdrain wedges the
            # WCH driver on macOS). ACKs confirm delivery, not kernel drains.
            for off in range(0, len(line), 64):
                self.serial.write(line[off:off + 64])
                if off + 64 < len(line):
                    time.sleep(0.00025)
        else:
            self.s.sendall(line)

    def close(self):
        try:
            if USE_UART:
                self.serial.close()
            else:
                self.s.close()
        except OSError:
            pass

    def reboot_and_wait(self):
        if USE_UART:
            # Serial reset: send the command, then drop and re-open the port.
            self.send("system/reboot", {})
            self.close()
        else:
            # Bypass system proxies: the desktop environment exports broken
            # HTTP(S)_PROXY values that turn LAN requests into 502s.
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
            req = urllib.request.Request(
                f"http://{HOST}/line",
                data=json.dumps({"topic": "system/reboot", "payload": {}}).encode(),
                headers={"Content-Type": "application/json"},
                method="POST",
            )
            opener.open(req, timeout=15).read()
        deadline = time.time() + 90
        while time.time() < deadline:
            try:
                if USE_UART:
                    import serial
                    self.serial = serial.Serial(UART_PORT, UART_BAUD, timeout=2)
                    self.buf = b""
                    self.hello = self.raw(8)
                    return
                self.connect()
                hello = self.raw(8)
                if hello.get("topic") == "hello":
                    return
            except Exception:
                time.sleep(3)
        raise RuntimeError("device did not come back after reboot")

    def format_card(self):
        """Erase the whole card (FAT32) and rebuild the appearance directory."""
        self.send("control/appearance-tf", {
            "action": "format", "confirm": "yes",
        })
        m = self.wait_for(lambda m: m.get("topic") == "appearance/tf"
                          and m["payload"].get("action") == "format", 60)
        if not m or not m["payload"].get("ok"):
            raise RuntimeError(f"format failed: {json.dumps(m['payload'])[:160] if m else 'timeout'}")


def push(dev, appearance_id, transfer_id):
    pack_id, img, manifest_text = build_raw_image(appearance_id)
    tid = f"tfpush-{appearance_id}-{transfer_id}"
    dev.send("control/appearance-tf", {
        "action": "write-begin", "transferId": tid,
        "packId": pack_id, "bytes": len(img),
        "manifest": manifest_text,
    })
    m = dev.wait_for(lambda m: m.get("topic") == "asset/ack" and m["payload"].get("phase") == "tf-write-begin")
    if not m or not m["payload"].get("ok"):
        raise RuntimeError(f"begin refused: {json.dumps(m['payload'])[:160] if m else 'timeout'}")
    chunks = [img[j:j + CHUNK] for j in range(0, len(img), CHUNK)]
    t0 = time.time()
    for i, ch in enumerate(chunks):
        # The UART/TCP link occasionally drops a line mid-transfer; the device
        # keeps its write cursor, so resending the SAME chunk is idempotent.
        accepted = False
        for attempt in range(4):
            dev.send("control/appearance-tf", {
                "action": "write-chunk", "transferId": tid,
                "index": str(i), "data": base64.b64encode(ch).decode(),
            })
            m = dev.wait_for(lambda m: m.get("topic") == "asset/ack" and m["payload"].get("phase") == "tf-write-chunk")
            if m and m["payload"].get("ok"):
                accepted = True
                break
            print(f"  chunk {i} retry {attempt + 1}: "
                  f"{json.dumps(m['payload'])[:120] if m else 'timeout'}", flush=True)
        if not accepted:
            raise RuntimeError(f"chunk {i} failed after retries")
        if (i + 1) % 400 == 0:
            rate = (i + 1) * CHUNK / max(time.time() - t0, 0.001) / 1024
            print(f"  {i + 1}/{len(chunks)} {rate:.0f}KiB/s", flush=True)
    dev.send("control/appearance-tf", {
        "action": "write-commit", "transferId": tid,
        "bytes": len(img), "checksum": format(fnv(img), "016x"),
    })
    m = dev.wait_for(lambda m: m.get("topic") == "asset/ack" and m["payload"].get("phase") == "tf-write-commit", 30)
    if not m or not m["payload"].get("ok"):
        raise RuntimeError(f"commit failed: {json.dumps(m['payload'])[:160] if m else 'timeout'}")
    return pack_id, len(img)


def sent_mb(i, chunk):
    return i * chunk / (1024 * 1024)


def main():
    args = sys.argv[1:]
    if "--uart" in args:
        args.remove("--uart")
    ids = args
    if not ids:
        ids = sorted(d.name for d in APP_DIR.iterdir() if d.is_dir() and d.name != "builtin-terrier")
    dev = Device()
    raw0 = dev.raw(8)
    print("device " + str(raw0.get("payload", {}).get("buildId")), flush=True)
    done = []
    for appearance_id in ids:
        pack_id, img, _manifest = build_raw_image(appearance_id)  # build errors abort, no reboot
        ok = False
        for attempt in (1, 2, 3):
            try:
                pack_id, size = push(dev, appearance_id, str(attempt))
                print(f"[{appearance_id}] ok pack={pack_id[:12]} bytes={size}", flush=True)
                done.append(appearance_id)
                ok = True
                break
            except (RuntimeError, EOFError, OSError) as error:
                print(f"[{appearance_id}] attempt {attempt} failed: {error}", flush=True)
                try:
                    dev.reboot_and_wait()
                    print(f"[{appearance_id}] device rebooted, retrying", flush=True)
                except Exception as reboot_error:
                    print(f"[{appearance_id}] reboot failed: {reboot_error}", flush=True)
                    raise
        if not ok:
            raise SystemExit(f"aborted: {appearance_id} failed after retries")
    dev.send("control/appearance-tf", {"action": "list"})
    m = dev.wait_for(lambda m: m.get("topic") == "appearance/tf-list", 20)
    print("CARD " + json.dumps(m["payload"]), flush=True)
    dev.close()
    print(f"DONE {len(done)} images")


if __name__ == "__main__":
    main()
