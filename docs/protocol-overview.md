# Cast Protocol & Streaming Overview

## Discovery (`_googlecast._tcp.local`)
Published TXT fields: `id`, `cd`, `rm`, `ve=05`, `md=Titans Cast Receiver`, `ic=/setup/icon.png`, `fn=<receiver_name>`, `ca=4101`, `st=0|1`, `bs`, `nf=1`, `rs`.

## CastV2 Transport (TCP/TLS :8009)
- Big-endian `uint32_t` payload length prefix followed by serialized `CastMessage` protobuf (fields: `protocol_version`, `source_id`, `destination_id`, `namespace`, `payload_type`, `payload_utf8`, `payload_binary`).
- Core namespaces:
  - `urn:x-cast:com.google.cast.tp.connection` (`CONNECT` / `CLOSE`)
  - `urn:x-cast:com.google.cast.tp.heartbeat` (`PING` / `PONG`)
  - `urn:x-cast:com.google.cast.tp.deviceauth` (binary auth challenge/response)
  - `urn:x-cast:com.google.cast.receiver` (`GET_STATUS`, `LAUNCH`, `STOP`, `RECEIVER_STATUS`)
  - `urn:x-cast:com.google.cast.webrtc` (Cast Streaming `OFFER` / `ANSWER`)

## Cast Streaming (UDP RTP/RTCP)
- Video payloads (H.264 / VP8) and audio payloads (Opus / AAC) are encrypted with AES-128-CTR using per-stream keys and IV masks negotiated in the `OFFER` message.
