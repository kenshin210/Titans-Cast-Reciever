package com.titans.cast;

import java.io.DataInputStream;
import java.io.IOException;
import java.io.OutputStream;
import java.net.InetSocketAddress;
import java.net.Socket;
import java.security.SecureRandom;
import java.security.cert.X509Certificate;

import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.TrustManager;
import javax.net.ssl.X509TrustManager;

/**
 * One TLS connection to a Cast receiver (port 8009). Like VLC's Cast sender,
 * it does not check the receiver's certificate: Titans' certificate is not
 * signed by Google, and Cast receivers on a LAN are trusted the same way.
 * Answers heartbeat PINGs itself.
 */
final class CastConnection {
    static final String NS_CONNECTION = "urn:x-cast:com.google.cast.tp.connection";
    static final String NS_HEARTBEAT = "urn:x-cast:com.google.cast.tp.heartbeat";
    static final String NS_RECEIVER = "urn:x-cast:com.google.cast.receiver";
    static final String NS_MEDIA = "urn:x-cast:com.google.cast.media";
    static final String RECEIVER_ID = "receiver-0";
    private static final int MAX_MESSAGE = 64 * 1024;

    interface Listener {
        void onMessage(CastMessage message);

        void onClosed(String reason);
    }

    final String senderId = "sender-titans-" + Integer.toHexString(new SecureRandom().nextInt());
    private final Listener listener;
    private SSLSocket socket;
    private OutputStream out;
    private Thread reader;
    private volatile boolean closed;

    CastConnection(Listener listener) {
        this.listener = listener;
    }

    /** Blocking; call off the main thread. */
    void connect(String host, int port) throws IOException {
        try {
            SSLContext context = SSLContext.getInstance("TLS");
            context.init(null, new TrustManager[] {new AcceptAnyReceiver()}, new SecureRandom());
            Socket plain = new Socket();
            plain.connect(new InetSocketAddress(host, port), 5000);
            socket = (SSLSocket) context.getSocketFactory().createSocket(plain, host, port, true);
            socket.setSoTimeout(0);
            socket.startHandshake();
            out = socket.getOutputStream();
        } catch (IOException e) {
            throw e;
        } catch (Exception e) {
            throw new IOException("TLS setup failed: " + e.getMessage(), e);
        }
        reader = new Thread(this::readLoop, "cast-reader");
        reader.start();
    }

    /** The phone's address as seen on the receiver's network. */
    String localAddress() {
        return socket != null ? socket.getLocalAddress().getHostAddress() : null;
    }

    synchronized void send(String destination, String namespace, String json) throws IOException {
        if (closed || out == null) throw new IOException("not connected");
        byte[] body = new CastMessage(senderId, destination, namespace, json).encode();
        byte[] header = {
            (byte) (body.length >>> 24), (byte) (body.length >>> 16),
            (byte) (body.length >>> 8), (byte) body.length
        };
        out.write(header);
        out.write(body);
        out.flush();
    }

    void close() {
        if (closed) return;
        closed = true;
        try {
            if (socket != null) socket.close();
        } catch (IOException ignored) {
        }
    }

    boolean isOpen() {
        return !closed && socket != null;
    }

    private void readLoop() {
        String reason = "connection closed";
        try {
            DataInputStream in = new DataInputStream(socket.getInputStream());
            while (!closed) {
                int length = in.readInt();
                if (length <= 0 || length > MAX_MESSAGE) {
                    reason = "bad message length " + length;
                    break;
                }
                byte[] body = new byte[length];
                in.readFully(body);
                CastMessage message = CastMessage.decode(body);
                if (NS_HEARTBEAT.equals(message.namespace) && message.payload.contains("\"PING\"")) {
                    send(message.source, NS_HEARTBEAT, "{\"type\":\"PONG\"}");
                    continue;
                }
                listener.onMessage(message);
            }
        } catch (IOException | IllegalArgumentException e) {
            if (!closed) reason = e.getMessage() != null ? e.getMessage() : e.toString();
        }
        boolean wasOpen = !closed;
        close();
        if (wasOpen) listener.onClosed(reason);
    }

    private static final class AcceptAnyReceiver implements X509TrustManager {
        @Override
        public void checkClientTrusted(X509Certificate[] chain, String authType) {}

        @Override
        public void checkServerTrusted(X509Certificate[] chain, String authType) {}

        @Override
        public X509Certificate[] getAcceptedIssuers() {
            return new X509Certificate[0];
        }
    }
}
