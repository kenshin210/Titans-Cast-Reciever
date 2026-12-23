package com.titans.cast;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.util.Arrays;
import java.util.Random;

/**
 * Desktop (JVM) tests for the app's Android-independent parts: the CastV2
 * message codec, link extraction and the local media server (with stub
 * android.* classes from test/stubs). Run by scripts/test_android_app.sh.
 */
public final class DesktopTests {
    private static void check(boolean ok, String what) {
        if (!ok) throw new AssertionError(what);
    }

    public static void main(String[] args) throws Exception {
        // CastMessage round trip, including non-ASCII and a long payload.
        String payload = "{\"type\":\"LOAD\",\"title\":\"Café ☕\",\"pad\":\"" + "x".repeat(70000) + "\"}";
        CastMessage m = CastMessage.decode(new CastMessage("sender-1", "receiver-0",
                CastConnection.NS_MEDIA, payload).encode());
        check(m.source.equals("sender-1") && m.destination.equals("receiver-0"), "ids");
        check(m.namespace.equals(CastConnection.NS_MEDIA) && m.payload.equals(payload), "payload");
        try {
            CastMessage.decode(new byte[] {0x12, 0x7f, 0x41});
            check(false, "truncated message accepted");
        } catch (IllegalArgumentException expected) {
        }

        // Shared text from Firefox: "Page title https://…/video.mp4".
        check("https://ex.com/a.mp4".equals(Links.firstUrl("Look: https://ex.com/a.mp4.")), "url1");
        check("http://10.0.0.2:8000/v.m3u8?x=1".equals(
                Links.firstUrl("Video (http://10.0.0.2:8000/v.m3u8?x=1)")), "url2");
        check(Links.firstUrl("no link here") == null, "url3");

        // Local media server: full, range, suffix, out of range, bad token.
        File file = File.createTempFile("titans-media", ".bin");
        file.deleteOnExit();
        byte[] data = new byte[300_000];
        new Random(7).nextBytes(data);
        try (FileOutputStream out = new FileOutputStream(file)) {
            out.write(data);
        }
        LocalMediaServer server = new LocalMediaServer(new android.content.ContentResolver(),
                new android.net.Uri(file.getPath()), "video/mp4");
        String url = server.start("127.0.0.1");
        try {
            check(Arrays.equals(fetch(url, null, 200), data), "full body");
            check(Arrays.equals(fetch(url, "bytes=1000-1999", 206), Arrays.copyOfRange(data, 1000, 2000)), "range");
            check(Arrays.equals(fetch(url, "bytes=299500-", 206), Arrays.copyOfRange(data, 299500, 300000)), "open range");
            check(Arrays.equals(fetch(url, "bytes=-100", 206), Arrays.copyOfRange(data, 299900, 300000)), "suffix");
            fetch(url, "bytes=400000-", 416);
            fetch(url.replaceAll("/[0-9a-f]{32}/", "/00000000000000000000000000000000/"), null, 404);
        } finally {
            server.stop();
        }
        System.out.println("[PASS] Titans Cast app desktop tests");
    }

    private static byte[] fetch(String url, String range, int expectStatus) throws Exception {
        HttpURLConnection c = (HttpURLConnection) java.net.URI.create(url).toURL().openConnection();
        if (range != null) c.setRequestProperty("Range", range);
        int status = c.getResponseCode();
        check(status == expectStatus, url + " " + range + ": HTTP " + status + ", expected " + expectStatus);
        if (status >= 400) return new byte[0];
        try (InputStream in = c.getInputStream()) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            in.transferTo(out);
            return out.toByteArray();
        }
    }
}
