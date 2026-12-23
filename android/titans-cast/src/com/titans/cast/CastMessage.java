package com.titans.cast;

import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;

/** CastV2 "CastMessage" protobuf, hand-encoded (string payloads only). */
final class CastMessage {
    final String source;
    final String destination;
    final String namespace;
    final String payload;

    CastMessage(String source, String destination, String namespace, String payload) {
        this.source = source;
        this.destination = destination;
        this.namespace = namespace;
        this.payload = payload;
    }

    byte[] encode() {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        writeVarint(out, (1 << 3)); // protocol_version = CASTV2_1_0
        writeVarint(out, 0);
        writeString(out, 2, source);
        writeString(out, 3, destination);
        writeString(out, 4, namespace);
        writeVarint(out, (5 << 3)); // payload_type = STRING
        writeVarint(out, 0);
        writeString(out, 6, payload);
        return out.toByteArray();
    }

    static CastMessage decode(byte[] data) {
        String src = "", dst = "", ns = "", payload = "";
        int[] pos = {0};
        while (pos[0] < data.length) {
            long key = readVarint(data, pos);
            int field = (int) (key >>> 3);
            int wire = (int) (key & 7);
            switch (wire) {
                case 0:
                    readVarint(data, pos);
                    break;
                case 1:
                    pos[0] += 8;
                    break;
                case 5:
                    pos[0] += 4;
                    break;
                case 2: {
                    int len = (int) readVarint(data, pos);
                    if (len < 0 || pos[0] + len > data.length) {
                        throw new IllegalArgumentException("truncated field");
                    }
                    String value = new String(data, pos[0], len, StandardCharsets.UTF_8);
                    pos[0] += len;
                    if (field == 2) src = value;
                    else if (field == 3) dst = value;
                    else if (field == 4) ns = value;
                    else if (field == 6) payload = value;
                    break;
                }
                default:
                    throw new IllegalArgumentException("unsupported wire type " + wire);
            }
        }
        return new CastMessage(src, dst, ns, payload);
    }

    private static void writeString(ByteArrayOutputStream out, int field, String value) {
        byte[] bytes = value.getBytes(StandardCharsets.UTF_8);
        writeVarint(out, (field << 3) | 2);
        writeVarint(out, bytes.length);
        out.write(bytes, 0, bytes.length);
    }

    private static void writeVarint(ByteArrayOutputStream out, long value) {
        while ((value & ~0x7FL) != 0) {
            out.write((int) ((value & 0x7F) | 0x80));
            value >>>= 7;
        }
        out.write((int) value);
    }

    private static long readVarint(byte[] data, int[] pos) {
        long result = 0;
        int shift = 0;
        while (true) {
            if (pos[0] >= data.length || shift > 63) {
                throw new IllegalArgumentException("bad varint");
            }
            int b = data[pos[0]++] & 0xFF;
            result |= (long) (b & 0x7F) << shift;
            if ((b & 0x80) == 0) return result;
            shift += 7;
        }
    }
}
