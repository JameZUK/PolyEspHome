#!/usr/bin/env python3
"""Open a Plantronics BladeRunner session on a Poly device's PltHeadsetDataService and log every packet (Linux, BlueZ).

Wire format (docs/protocol.md):
  byte0  = (protocol_version << 4) | (length >> 8)      length = bytes after the 2-byte header
  byte1  = length & 0xff
  byte2..4 = address (28-bit Type1 address, top 24 bits)
  byte5  = (address low nibble << 4) | message_type
  byte6.. = payload
Lens opens with message type 1 (host protocol negotiation), payload 01 02 00 (min ver 1, max ver 2, 0).

The link must already be bonded (the data channel needs authentication). The RFCOMM channel is assigned when the
device boots (14 and 15 seen on one Poly Sync 20): read it from the "PltHeadsetDataService" SDP record first.
usage: python3 br_session.py --local <ctrl bdaddr> --addr <speaker> --channel N [--secs N] [--log f] [--send HEX ...]
"""
import argparse, json, select, socket, sys, time

MSG = {1: "HostNegotiate", 2: "GetSetting", 3: "SettingSuccess", 4: "SettingException", 5: "Command",
       6: "CommandSuccess", 7: "CommandException", 8: "DeviceProtocolVersion", 9: "Metadata", 0xA: "Event",
       0xB: "CloseSession", 0xC: "ProtocolRejection", 0xD: "ConnectionChange"}

ap = argparse.ArgumentParser()
ap.add_argument("--local", required=True)
ap.add_argument("--addr", required=True)
ap.add_argument("--channel", type=int, required=True, help="RFCOMM channel of PltHeadsetDataService (from SDP)")
ap.add_argument("--secs", type=float, default=30)
ap.add_argument("--log", default="-")
ap.add_argument("--no-negotiate", action="store_true")
ap.add_argument("--send", nargs="*", default=[], help="extra raw packets (hex) sent 1 s apart after negotiation")
args = ap.parse_args()
out = sys.stdout if args.log == "-" else open(args.log, "a", buffering=1)


def log(**kw):
    out.write(json.dumps({"t": round(time.time(), 3), **kw}) + "\n")


def packet(msg_type, payload=b"", address=0, version=1):
    body_len = 4 + len(payload)
    hdr = bytes([(version << 4) | ((body_len >> 8) & 0xF), body_len & 0xFF])
    a = address & 0x0FFFFFFF
    addr = bytes([(a >> 20) & 0xFF, (a >> 12) & 0xFF, (a >> 4) & 0xFF, ((a & 0xF) << 4) | (msg_type & 0xF)])
    return hdr + addr + payload


def parse(buf):
    """Split a byte stream into packets; returns (packets, leftover)."""
    pkts = []
    while len(buf) >= 2:
        ln = ((buf[0] & 0xF) << 8) | buf[1]
        if len(buf) < 2 + ln:
            break
        p, buf = buf[:2 + ln], buf[2 + ln:]
        ver = p[0] >> 4
        if ln >= 4:
            addr = (p[2] << 20) | (p[3] << 12) | (p[4] << 4) | (p[5] >> 4)
            mt = p[5] & 0xF
            pl = p[6:]
        else:
            addr, mt, pl = None, None, p[2:]
        d = {"ver": ver, "len": ln, "addr": None if addr is None else f"{addr:07x}", "type": mt,
             "name": MSG.get(mt, "?"), "payload": pl.hex(), "raw": p.hex()}
        if mt in (2, 3, 4, 5, 6, 7, 0xA) and len(pl) >= 2:
            d["id"] = f"0x{(pl[0] << 8) | pl[1]:04x}"
            d["data"] = pl[2:].hex()
        pkts.append(d)
    return pkts, buf


s = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM)
s.bind((args.local, 0))
t0 = time.time()
s.connect((args.addr, args.channel))
log(ev="connected", channel=args.channel, ms=round((time.time() - t0) * 1000))
s.setblocking(False)

queue = []
if not args.no_negotiate:
    queue.append(packet(1, bytes([1, 2, 0])))
queue += [bytes.fromhex(h) for h in args.send]
next_send = time.time()
buf = b""
end = time.time() + args.secs
while time.time() < end:
    if queue and time.time() >= next_send:
        p = queue.pop(0)
        s.send(p)
        log(ev="tx", raw=p.hex())
        next_send = time.time() + 1.0
    timeout = max(0.0, min(end, next_send if queue else end) - time.time())
    r, _, _ = select.select([s], [], [], timeout)
    if not r:
        continue
    try:
        data = s.recv(4096)
    except BlockingIOError:
        continue
    except OSError as e:
        log(ev="error", err=f"{type(e).__name__}: {e}")
        break
    if not data:
        log(ev="closed")
        break
    log(ev="rx_bytes", hex=data.hex())
    buf += data
    pkts, buf = parse(buf)
    for p in pkts:
        log(ev="rx", **p)
s.close()
log(ev="end", leftover=buf.hex())
