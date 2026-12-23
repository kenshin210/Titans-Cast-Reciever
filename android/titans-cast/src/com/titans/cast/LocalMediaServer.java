package com.titans.cast;

import android.content.ContentResolver;
import android.content.res.AssetFileDescriptor;
import android.net.Uri;

import java.io.BufferedReader;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.Locale;

/**
 * Serves one file from the phone (a content:// URI) over HTTP so the receiver
 * can fetch it, the way VLC casts local videos. The URL carries a random
 * token, only that one file is served, and Range requests are supported so
 * the receiver can seek.
 */
final class LocalMediaServer {
    private final ContentResolver resolver;
    private final Uri uri;
    private final String mimeType;
    private final String token;
    private ServerSocket server;
    private Thread acceptor;
    private volatile boolean running;

    LocalMediaServer(ContentResolver resolver, Uri uri, String mimeType) {
        this.resolver = resolver;
        this.uri = uri;
        this.mimeType = mimeType != null ? mimeType : "application/octet-stream";
        byte[] random = new byte[16];
        new SecureRandom().nextBytes(random);
        StringBuilder sb = new StringBuilder();
        for (byte b : random) sb.append(String.format(Locale.ROOT, "%02x", b));
        this.token = sb.toString();
    }

    /** Starts listening; returns the URL to give the receiver. */
    String start(String phoneAddress) throws IOException {
        server = new ServerSocket(0);
        running = true;
        acceptor = new Thread(this::acceptLoop, "media-server");
        acceptor.start();
        String host = phoneAddress.contains(":") ? "[" + phoneAddress + "]" : phoneAddress;
        return "http://" + host + ":" + server.getLocalPort() + "/" + token + "/media";
    }

    void stop() {
        running = false;
        try {
            if (server != null) server.close();
        } catch (IOException ignored) {
        }
    }

    private void acceptLoop() {
        while (running) {
            try {
                Socket client = server.accept();
                Thread t = new Thread(() -> serve(client), "media-client");
                t.setDaemon(true);
                t.start();
            } catch (IOException e) {
                if (!running) return;
            }
        }
    }

    private void serve(Socket client) {
        try (Socket c = client) {
            c.setSoTimeout(15000);
            BufferedReader in = new BufferedReader(
                    new InputStreamReader(c.getInputStream(), StandardCharsets.ISO_8859_1));
            String requestLine = in.readLine();
            if (requestLine == null) return;
            String range = null;
            for (String line; (line = in.readLine()) != null && !line.isEmpty(); ) {
                int colon = line.indexOf(':');
                if (colon > 0 && line.substring(0, colon).trim().equalsIgnoreCase("range")) {
                    range = line.substring(colon + 1).trim();
                }
            }
            String[] parts = requestLine.split(" ");
            OutputStream out = c.getOutputStream();
            if (parts.length < 2 || !(parts[0].equals("GET") || parts[0].equals("HEAD"))) {
                writeStatus(out, "405 Method Not Allowed");
                return;
            }
            if (!parts[1].startsWith("/" + token + "/")) {
                writeStatus(out, "404 Not Found");
                return;
            }
            sendFile(out, parts[0].equals("HEAD"), range);
        } catch (IOException ignored) {
            // the receiver closed the connection (seek, stop): normal
        }
    }

    private void sendFile(OutputStream out, boolean headOnly, String range) throws IOException {
        try (AssetFileDescriptor afd = resolver.openAssetFileDescriptor(uri, "r")) {
            if (afd == null) {
                writeStatus(out, "404 Not Found");
                return;
            }
            long length = afd.getLength(); // may be UNKNOWN_LENGTH (-1)
            long start = 0;
            long end = length > 0 ? length - 1 : -1;
            boolean partial = false;
            if (range != null && range.startsWith("bytes=") && length > 0) {
                String spec = range.substring(6).split(",")[0].trim();
                int dash = spec.indexOf('-');
                try {
                    if (dash == 0) { // suffix: last N bytes
                        long n = Long.parseLong(spec.substring(1));
                        start = Math.max(0, length - n);
                    } else if (dash > 0) {
                        start = Long.parseLong(spec.substring(0, dash));
                        if (dash < spec.length() - 1) end = Math.min(end, Long.parseLong(spec.substring(dash + 1)));
                    }
                    partial = true;
                } catch (NumberFormatException ignored) {
                    partial = false;
                }
                if (partial && (start > end || start >= length)) {
                    out.write(("HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */" + length
                            + "\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.ISO_8859_1));
                    return;
                }
            }
            StringBuilder head = new StringBuilder();
            head.append(partial ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n");
            head.append("Content-Type: ").append(mimeType).append("\r\n");
            head.append("Accept-Ranges: bytes\r\n");
            if (length > 0) head.append("Content-Length: ").append(end - start + 1).append("\r\n");
            if (partial) {
                head.append("Content-Range: bytes ").append(start).append('-').append(end)
                        .append('/').append(length).append("\r\n");
            }
            head.append("Connection: close\r\n\r\n");
            out.write(head.toString().getBytes(StandardCharsets.ISO_8859_1));
            if (headOnly) return;

            try (InputStream raw = afd.createInputStream()) {
                if (start > 0 && raw instanceof FileInputStream) {
                    ((FileInputStream) raw).getChannel().position(afd.getStartOffset() + start);
                } else if (start > 0) {
                    long skipped = 0;
                    while (skipped < start) {
                        long n = raw.skip(start - skipped);
                        if (n <= 0) break;
                        skipped += n;
                    }
                }
                long remaining = length > 0 ? end - start + 1 : Long.MAX_VALUE;
                byte[] buffer = new byte[64 * 1024];
                while (remaining > 0) {
                    int n = raw.read(buffer, 0, (int) Math.min(buffer.length, remaining));
                    if (n < 0) break;
                    out.write(buffer, 0, n);
                    remaining -= n;
                }
                out.flush();
            }
        } catch (SecurityException e) {
            writeStatus(out, "403 Forbidden");
        }
    }

    private static void writeStatus(OutputStream out, String status) throws IOException {
        out.write(("HTTP/1.1 " + status + "\r\nContent-Length: 0\r\nConnection: close\r\n\r\n")
                .getBytes(StandardCharsets.ISO_8859_1));
    }
}
