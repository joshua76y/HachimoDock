#!/usr/bin/env python3
"""Push a built app image to the P4 over the USB serial JSONL OTA protocol.

Mirrors the desktop client's ACK-gated firmware/begin|chunk|commit path:
  - CH343 writes are sliced to 64 bytes with a short paced delay (never flush);
  - schema-6 starts at 4092-byte chunks, downshifts on rejection;
  - the current chunk is re-sent as keepalive while waiting for its ACK; the
    device replies duplicate:true without changing transfer state.

All ACKs arrive on topic "firmware/ack" with payload.phase in
{begin, chunk, commit}; chunk ACKs also carry seq and nextSequence.

Usage: ota_push_serial.py <serial-port> <image.bin> [boardDeviceId]

Safety: writes only the inactive OTA slot; the device verifies SHA-256 and
project identity, and auto-rolls back if the new image fails to stay healthy.
"""
import base64
import hashlib
import json
import sys
import time

import serial

WRITE_SLICE = 64          # CH343: large writes drop bytes; slice + pace
PACE_S = 0.00025           # 250 us between slices (matches desktop client)
FALLBACK = [4092, 2046, 1020, 510]
ACK_TIMEOUT = 15.0
KEEPALIVE = 5.0
BEGIN_TIMEOUT = 10.0
COMMIT_TIMEOUT = 30.0


class Link:
    def __init__(self, port, baud=4000000):
        self.s = serial.Serial(port, baudrate=baud, timeout=0.2)
        self.buf = b""
        time.sleep(0.4)
        self.s.reset_input_buffer()
        self.buf = b""

    def send(self, obj):
        line = (json.dumps(obj, separators=(",", ":")) + "\n").encode("utf-8")
        # Paced 64-byte slices; deliberately no flush (macOS WCH flush wedges).
        for i in range(0, len(line), WRITE_SLICE):
            self.s.write(line[i:i + WRITE_SLICE])
            time.sleep(PACE_S)

    def read_ack(self, phase, timeout, seq=None):
        """Return firmware/ack payload matching phase (and seq when given)."""
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            d = self.s.read(65536)
            if d:
                self.buf += d
            while b"\n" in self.buf:
                raw, self.buf = self.buf.split(b"\n", 1)
                raw = raw.strip()
                if not raw.startswith(b"{"):
                    continue
                try:
                    msg = json.loads(raw.decode("utf-8", "replace"))
                except Exception:
                    continue
                if msg.get("topic") != "firmware/ack":
                    continue
                p = msg.get("payload", {})
                if p.get("phase") != phase:
                    continue
                if seq is not None and p.get("seq") != seq:
                    continue
                return p
            time.sleep(0.02)
        return None

    def close(self):
        self.s.close()


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 2
    port, image_path = sys.argv[1], sys.argv[2]
    expected_board = sys.argv[3] if len(sys.argv) > 3 else None

    image = open(image_path, "rb").read()
    digest = hashlib.sha256(image).hexdigest()
    transfer_id = "fw-ser-%d" % int(time.time())
    print(f"image={len(image)} bytes sha256={digest}")
    if len(image) > 3 * 1024 * 1024:
        print("image exceeds 3 MiB OTA slot")
        return 2

    link = Link(port)
    try:
        # 1) begin
        bp = {
            "transferId": transfer_id,
            "size": len(image),
            "sha256": digest,
            "chipRevisionMin": 300,
            "chipRevisionMax": 399,
        }
        if expected_board:
            bp["boardDeviceId"] = expected_board
        begin_msg = {"topic": "firmware/begin", "payload": bp}
        link.send(begin_msg)
        ack = link.read_ack("begin", BEGIN_TIMEOUT)
        print("begin ack:", ack)
        if not ack or not ack.get("ok"):
            return 1

        # 2) chunks
        size_idx = 0
        seq = 0
        offset = 0
        streak = 0
        while offset < len(image):
            chunk_size = FALLBACK[size_idx]
            raw = image[offset:offset + chunk_size]
            b64 = base64.b64encode(raw).decode("ascii")
            msg = {
                "topic": "firmware/chunk",
                "payload": {
                    "transferId": transfer_id,
                    "seq": seq,
                    "decodedSize": len(raw),
                    "data": b64,
                },
            }
            link.send(msg)
            last = time.monotonic()
            acked = False
            downshift = False
            while time.monotonic() - last < ACK_TIMEOUT:
                if time.monotonic() - last >= KEEPALIVE:
                    link.send(msg)   # keepalive duplicate
                    last = time.monotonic()
                a = link.read_ack("chunk", 0.3, seq=seq)
                if a is None:
                    continue
                if not a.get("ok"):
                    if size_idx < len(FALLBACK) - 1:
                        size_idx += 1
                        downshift = True
                        print(f"chunk {seq} rejected ({a.get('error')}) -> size {FALLBACK[size_idx]}")
                        break
                    print(f"chunk {seq} fatal: {a}")
                    return 1
                acked = True
                break
            if downshift:
                continue
            if not acked:
                raise TimeoutError(f"chunk {seq} ACK timeout")
            offset += len(raw)
            seq += 1
            streak += 1
            if streak >= 32 and size_idx > 0:
                size_idx -= 1
                streak = 0
            if seq % 20 == 0 or offset == len(image):
                print(f"  {offset}/{len(image)} ({100*offset//len(image)}%) seq={seq}")

        # 3) commit
        link.send({"topic": "firmware/commit", "payload": {"transferId": transfer_id}})
        done = link.read_ack("commit", COMMIT_TIMEOUT)
        print("commit ack:", done)
        ok = done and done.get("ok")
        print("OTA result:", "SUCCESS (device rebooting)" if ok else "FAILED")
        return 0 if ok else 1
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
