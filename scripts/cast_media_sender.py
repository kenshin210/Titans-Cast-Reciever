#!/usr/bin/env python3
"""Minimal CastV2 sender for testing Titans' Default Media Receiver.

Usage: scripts/cast_media_sender.py HOST PORT URL

Test tool: it skips Cast device authentication, so use it only against
your own Titans receiver. Example (serve a file first with
`python3 -m http.server 8765`):
  scripts/cast_media_sender.py 127.0.0.1 8009 http://127.0.0.1:8765/video.mp4
Launches CC1AD845, LOADs URL, then exercises PAUSE/PLAY/SEEK/SET_VOLUME/
GET_STATUS and waits for the item to finish. Prints every media message.
"""
import json
import socket
import ssl
import struct
import sys
import time

NS_CONN = "urn:x-cast:com.google.cast.tp.connection"
NS_HEARTBEAT = "urn:x-cast:com.google.cast.tp.heartbeat"
NS_RECEIVER = "urn:x-cast:com.google.cast.receiver"
NS_MEDIA = "urn:x-cast:com.google.cast.media"
SENDER = "sender-titans-test"


def varint(n):
    out = b""
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out += bytes([b | 0x80])
        else:
            return out + bytes([b])


def field_str(num, s):
    data = s.encode()
    return varint((num << 3) | 2) + varint(len(data)) + data


def encode(src, dst, ns, payload):
    msg = (varint((1 << 3) | 0) + varint(0) + field_str(2, src) + field_str(3, dst)
           + field_str(4, ns) + varint((5 << 3) | 0) + varint(0) + field_str(6, payload))
    return struct.pack(">I", len(msg)) + msg


def read_varint(buf, i):
    shift = n = 0
    while True:
        b = buf[i]
        i += 1
        n |= (b & 0x7F) << shift
        shift += 7
        if not b & 0x80:
            return n, i


def decode(buf):
    fields, i = {}, 0
    while i < len(buf):
        key, i = read_varint(buf, i)
        num, wt = key >> 3, key & 7
        if wt == 0:
            val, i = read_varint(buf, i)
        elif wt == 2:
            ln, i = read_varint(buf, i)
            val = buf[i:i + ln]
            i += ln
        else:
            raise ValueError("unexpected wire type")
        fields[num] = val
    return {"src": fields.get(2, b"").decode(), "dst": fields.get(3, b"").decode(),
            "ns": fields.get(4, b"").decode(), "data": fields.get(6, b"").decode()}


class Conn:
    def __init__(self, host, port):
        ctx = ssl.create_default_context()
        ctx.check_hostname = False
        ctx.verify_mode = ssl.CERT_NONE  # test only: no device auth
        self.s = ctx.wrap_socket(socket.create_connection((host, port), timeout=10))
        self.s.settimeout(0.5)
        self.buf = b""
        self.req = 0

    def send(self, dst, ns, obj):
        if ns != NS_CONN and ns != NS_HEARTBEAT and "requestId" not in obj:
            self.req += 1
            obj["requestId"] = self.req
        self.s.sendall(encode(SENDER, dst, ns, json.dumps(obj)))
        return obj.get("requestId")

    def poll(self, timeout):
        end, out = time.time() + timeout, []
        while time.time() < end:
            try:
                chunk = self.s.recv(65536)
                if not chunk:
                    raise ConnectionError("receiver closed the connection")
                self.buf += chunk
            except (socket.timeout, ssl.SSLWantReadError):
                pass
            while len(self.buf) >= 4:
                (ln,) = struct.unpack(">I", self.buf[:4])
                if len(self.buf) < 4 + ln:
                    break
                m = decode(self.buf[4:4 + ln])
                self.buf = self.buf[4 + ln:]
                if m["ns"] == NS_HEARTBEAT and '"PING"' in m["data"]:
                    self.send(m["src"], NS_HEARTBEAT, {"type": "PONG"})
                    continue
                out.append(m)
            if out:
                return out
        return out

    def wait_for(self, pred, timeout, label):
        end = time.time() + timeout
        while time.time() < end:
            for m in self.poll(min(1.0, end - time.time())):
                if m["ns"] == NS_MEDIA:
                    print(f"  <- {m['dst']}: {m['data']}")
                if pred(m):
                    return m
        raise TimeoutError(f"timed out waiting for {label}")


def media_state(m):
    d = json.loads(m["data"])
    st = d.get("status") or [{}]
    return d.get("type"), d.get("requestId"), st[0].get("playerState"), st[0].get("idleReason")


def main():
    host, port, url = sys.argv[1], int(sys.argv[2]), sys.argv[3]
    c = Conn(host, port)
    c.send("receiver-0", NS_CONN, {"type": "CONNECT"})
    c.send("receiver-0", NS_RECEIVER, {"type": "LAUNCH", "appId": "CC1AD845"})
    m = c.wait_for(lambda m: m["ns"] == NS_RECEIVER and "CC1AD845" in m["data"], 10, "app launch")
    app = next(a for a in json.loads(m["data"])["status"]["applications"] if a["appId"] == "CC1AD845")
    tid = app["transportId"]
    print(f"launched: transportId={tid} sessionId={app['sessionId']} name={app['displayName']}"
          f" namespaces={[n['name'] for n in app.get('namespaces', [])]}")
    c.send(tid, NS_CONN, {"type": "CONNECT"})

    def media(pred_type, rid=None):
        return lambda m: (m["ns"] == NS_MEDIA and media_state(m)[0] == pred_type
                          and (rid is None or media_state(m)[1] == rid))

    print("-> LOAD (local file URL, must be refused)")
    rid = c.send(tid, NS_MEDIA, {"type": "LOAD", "media": {"contentId": "file:///etc/passwd"}})
    c.wait_for(media("LOAD_FAILED", rid), 5, "LOAD_FAILED")

    print("-> LOAD", url)
    rid = c.send(tid, NS_MEDIA, {"type": "LOAD", "autoplay": True, "currentTime": 0, "media": {
        "contentId": url, "contentType": "video/mp4", "streamType": "BUFFERED",
        "metadata": {"metadataType": 0, "title": "Titans media test"}}})
    m = c.wait_for(media("MEDIA_STATUS", rid), 20, "LOAD reply")
    sid = json.loads(m["data"])["status"][0]["mediaSessionId"]
    assert media_state(m)[2] in ("PLAYING", "BUFFERING"), m

    time.sleep(1)
    print("-> PAUSE")
    rid = c.send(tid, NS_MEDIA, {"type": "PAUSE", "mediaSessionId": sid})
    m = c.wait_for(media("MEDIA_STATUS", rid), 5, "PAUSE reply")
    assert media_state(m)[2] == "PAUSED", m
    print("-> SET_VOLUME 0.3")
    rid = c.send(tid, NS_MEDIA, {"type": "SET_VOLUME", "mediaSessionId": sid,
                                 "volume": {"level": 0.3}})
    c.wait_for(media("MEDIA_STATUS", rid), 5, "SET_VOLUME reply")
    print("-> SEEK 3s + PLAYBACK_START")
    rid = c.send(tid, NS_MEDIA, {"type": "SEEK", "mediaSessionId": sid, "currentTime": 3,
                                 "resumeState": "PLAYBACK_START"})
    m = c.wait_for(media("MEDIA_STATUS", rid), 5, "SEEK reply")
    assert media_state(m)[2] == "PLAYING", m
    time.sleep(1)
    print("-> GET_STATUS")
    rid = c.send(tid, NS_MEDIA, {"type": "GET_STATUS", "mediaSessionId": sid})
    m = c.wait_for(media("MEDIA_STATUS", rid), 5, "GET_STATUS reply")
    st = json.loads(m["data"])["status"][0]
    print(f"   position={st['currentTime']:.2f} duration={st['media'].get('duration')}"
          f" volume={st['volume']}")
    assert st["currentTime"] >= 3, st
    print("waiting for the end of the video...")
    c.wait_for(lambda m: m["ns"] == NS_MEDIA and media_state(m)[3] == "FINISHED", 15, "FINISHED")

    print("-> STOP app")
    c.send("receiver-0", NS_RECEIVER, {"type": "STOP", "sessionId": app["sessionId"]})
    c.wait_for(lambda m: m["ns"] == NS_RECEIVER and "CC1AD845" not in m["data"]
               and "RECEIVER_STATUS" in m["data"], 10, "app stopped")
    print("PASS")


if __name__ == "__main__":
    main()
