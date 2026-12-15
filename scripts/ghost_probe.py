#!/usr/bin/env python3
"""Exercise the board's UDP heartbeat and report CSI/calibration status."""

import argparse
import select
import socket
import time


def parse_ack(data):
    """Return packet count, baseline frames and readiness, or None."""
    try:
        fields = data.decode("utf-8").strip().split()
        if len(fields) not in (5, 7, 8) or fields[:2] != ["WG1", "ACK"]:
            return None
        packets, frames, ready = map(int, fields[2:5])
        if len(fields) >= 7 and any(not 0 <= int(value) <= 100 for value in fields[5:7]):
            return None
        if len(fields) == 8 and not 0 <= int(fields[7]) <= 5:
            return None
        if packets < 0 or not 0 <= frames <= 72 or ready not in (0, 1):
            return None
        return packets, frames, bool(ready)
    except (UnicodeDecodeError, ValueError):
        return None


def probe(host, port, seconds, calibrate):
    first = latest = None
    replies = 0
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.connect((host, port))
        if calibrate:
            sock.send(b"WG1 CAL")
        end = time.monotonic() + seconds
        next_ping = time.monotonic()
        while time.monotonic() < end:
            now = time.monotonic()
            if now >= next_ping:
                sock.send(b"WG1 PING")
                next_ping = now + 0.04
            wait = max(0, min(next_ping, end) - time.monotonic())
            if select.select([sock], [], [], wait)[0]:
                ack = parse_ack(sock.recv(160))
                if ack is not None:
                    first = first or ack
                    latest = ack
                    replies += 1
    return first, latest, replies


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="192.168.4.1")
    parser.add_argument("--port", type=int, default=4210)
    parser.add_argument("--seconds", type=float, default=4.0)
    parser.add_argument("--calibrate", action="store_true",
                        help="reset the room baseline; keep the area still")
    args = parser.parse_args()
    if args.seconds < 1 or not 1 <= args.port <= 65535:
        parser.error("seconds must be at least 1 and port must be 1–65535")
    try:
        first, latest, replies = probe(args.host, args.port, args.seconds, args.calibrate)
    except OSError as exc:
        print(f"UDP error: {exc}")
        return 1
    if latest is None:
        print("No valid board acknowledgement. Check the Wi-Fi connection.")
        return 1
    packets, frames, ready = latest
    print(f"Replies: {replies}; CSI packets: {packets}; baseline: {frames}/72; ready: {ready}")
    if packets <= first[0]:
        print("CSI counter did not increase during the probe.")
        return 1
    if args.calibrate and not ready:
        print("Calibration is incomplete. Try a longer probe.")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
