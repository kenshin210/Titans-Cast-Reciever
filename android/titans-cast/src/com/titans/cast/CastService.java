package com.titans.cast;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.net.Uri;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.PowerManager;
import android.os.SystemClock;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.IOException;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.concurrent.Executors;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.ScheduledFuture;
import java.util.concurrent.TimeUnit;

/**
 * Holds the cast session while something plays: the connection to the
 * receiver, the Default Media Receiver app (CC1AD845) it launches, and, for
 * files from the phone, the local media server. Runs as a foreground service
 * so playback control survives leaving the app.
 */
public final class CastService extends Service {
    static final String ACTION_CAST = "com.titans.cast.CAST";
    static final String ACTION_PLAY = "com.titans.cast.PLAY";
    static final String ACTION_PAUSE = "com.titans.cast.PAUSE";
    static final String ACTION_TOGGLE = "com.titans.cast.TOGGLE";
    static final String ACTION_SEEK = "com.titans.cast.SEEK";
    static final String ACTION_VOLUME = "com.titans.cast.VOLUME";
    static final String ACTION_STOP = "com.titans.cast.STOP";

    static final String EXTRA_HOST = "host";
    static final String EXTRA_PORT = "port";
    static final String EXTRA_DEVICE = "device";
    static final String EXTRA_URL = "url";        // a web link
    static final String EXTRA_MIME = "mime";
    static final String EXTRA_TITLE = "title";
    static final String EXTRA_SECONDS = "seconds";
    static final String EXTRA_LEVEL = "level";
    // A local file travels as the intent's data URI (with a read grant).

    static final String APP_ID = "CC1AD845";
    private static final String CHANNEL = "casting";
    private static final int NOTIFICATION_ID = 1;
    private static final long IDLE_DISCONNECT_MS = 60_000;

    /** What the UI shows. Immutable snapshot. */
    static final class State {
        final String phase;      // idle, connecting, loading, playing, paused, buffering, finished, error
        final String device;
        final String title;
        final double position;   // seconds, at sampledAt
        final double duration;   // < 0 unknown
        final double volume;
        final String error;
        final long sampledAt;    // SystemClock.elapsedRealtime()

        State(String phase, String device, String title, double position, double duration,
              double volume, String error, long sampledAt) {
            this.phase = phase;
            this.device = device;
            this.title = title;
            this.position = position;
            this.duration = duration;
            this.volume = volume;
            this.error = error;
            this.sampledAt = sampledAt;
        }

        static State idle() {
            return new State("idle", null, null, 0, -1, 1, null, SystemClock.elapsedRealtime());
        }

        boolean active() {
            return !phase.equals("idle") && !phase.equals("error");
        }

        /** Position now, advancing while playing. */
        double positionNow() {
            if (!phase.equals("playing")) return position;
            double p = position + (SystemClock.elapsedRealtime() - sampledAt) / 1000.0;
            return duration > 0 ? Math.min(p, duration) : p;
        }
    }

    interface Listener {
        void onState(State state);
    }

    private static final CopyOnWriteArrayList<Listener> listeners = new CopyOnWriteArrayList<>();
    private static volatile State state = State.idle();

    static void addListener(Listener l) {
        listeners.add(l);
        l.onState(state);
    }

    static void removeListener(Listener l) {
        listeners.remove(l);
    }

    static State currentState() {
        return state;
    }

    private final Handler main = new Handler(Looper.getMainLooper());
    private ScheduledExecutorService worker;

    // Owned by the worker thread.
    private CastConnection connection;
    private String host;
    private int port;
    private String deviceName;
    private String transportId;
    private String appSessionId;
    private int mediaSessionId;
    private int requestId;
    private LocalMediaServer mediaServer;
    // Held only while serving a phone file, so the phone keeps serving it
    // with the screen off.
    private PowerManager.WakeLock wakeLock;
    private WifiManager.WifiLock wifiLock;
    private PendingLoad pending; // waiting for the app to launch
    private ScheduledFuture<?> poller;
    private ScheduledFuture<?> idleTimer;
    private ScheduledFuture<?> launchTimeout;
    private String title;

    private static final class PendingLoad {
        String url;
        Uri file;
        String mime;
        String title;
    }

    @Override
    public void onCreate() {
        super.onCreate();
        worker = Executors.newSingleThreadScheduledExecutor(r -> new Thread(r, "cast-worker"));
        NotificationManager nm = getSystemService(NotificationManager.class);
        nm.createNotificationChannel(
                new NotificationChannel(CHANNEL, "Casting", NotificationManager.IMPORTANCE_LOW));
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        String action = intent != null ? intent.getAction() : null;
        if (ACTION_CAST.equals(action)) {
            goForeground("Connecting…");
            PendingLoad load = new PendingLoad();
            load.url = intent.getStringExtra(EXTRA_URL);
            load.file = intent.getData();
            load.mime = intent.getStringExtra(EXTRA_MIME);
            load.title = intent.getStringExtra(EXTRA_TITLE);
            String h = intent.getStringExtra(EXTRA_HOST);
            int p = intent.getIntExtra(EXTRA_PORT, 8009);
            String name = intent.getStringExtra(EXTRA_DEVICE);
            worker.execute(() -> cast(h, p, name, load));
        } else if (connection == null && !ACTION_STOP.equals(action)) {
            stopSelf(); // a control for a session that no longer exists
        } else if (ACTION_PLAY.equals(action)) {
            worker.execute(() -> mediaCommand("PLAY", null));
        } else if (ACTION_PAUSE.equals(action)) {
            worker.execute(() -> mediaCommand("PAUSE", null));
        } else if (ACTION_TOGGLE.equals(action)) {
            worker.execute(() -> mediaCommand(state.phase.equals("paused") ? "PLAY" : "PAUSE", null));
        } else if (ACTION_SEEK.equals(action)) {
            double seconds = intent.getDoubleExtra(EXTRA_SECONDS, 0);
            worker.execute(() -> {
                JSONObject extra = new JSONObject();
                put(extra, "currentTime", Math.max(0, seconds));
                mediaCommand("SEEK", extra);
            });
        } else if (ACTION_VOLUME.equals(action)) {
            double level = intent.getDoubleExtra(EXTRA_LEVEL, 1);
            worker.execute(() -> {
                JSONObject volume = new JSONObject();
                put(volume, "level", Math.max(0, Math.min(1, level)));
                JSONObject extra = new JSONObject();
                put(extra, "volume", volume);
                mediaCommand("SET_VOLUME", extra);
            });
        } else if (ACTION_STOP.equals(action)) {
            worker.execute(this::stopCasting);
        }
        return START_NOT_STICKY;
    }

    @Override
    public void onDestroy() {
        worker.execute(this::teardown);
        worker.shutdown();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }

    // ---- worker thread ---------------------------------------------------

    private void cast(String h, int p, String name, PendingLoad load) {
        cancel(idleTimer);
        title = load.title;
        boolean sameReceiver = connection != null && connection.isOpen()
                && h.equals(host) && p == port && transportId != null;
        if (!sameReceiver) {
            teardown();
            host = h;
            port = p;
            deviceName = name;
            setState(new State("connecting", deviceName, title, 0, -1, state.volume, null, now()));
            connection = new CastConnection(new CastConnection.Listener() {
                @Override public void onMessage(CastMessage m) { worker.execute(() -> handle(m)); }
                @Override public void onClosed(String reason) { worker.execute(() -> onConnectionLost(reason)); }
            });
            try {
                connection.connect(host, port);
                send(CastConnection.RECEIVER_ID, CastConnection.NS_CONNECTION, json("type", "CONNECT"));
            } catch (IOException e) {
                fail("Can't reach " + (name != null ? name : host) + ": " + e.getMessage());
                return;
            }
        }
        if (load.file != null) {
            if (mediaServer != null) mediaServer.stop();
            mediaServer = new LocalMediaServer(getContentResolver(), load.file, load.mime);
            try {
                load.url = mediaServer.start(connection.localAddress());
                acquireLocks();
            } catch (IOException e) {
                fail("Can't share the file: " + e.getMessage());
                return;
            }
        }
        setState(new State("loading", deviceName, title, 0, -1, state.volume, null, now()));
        if (sameReceiver) {
            sendLoad(load);
        } else {
            pending = load;
            JSONObject launch = json("type", "LAUNCH");
            put(launch, "appId", APP_ID);
            put(launch, "requestId", ++requestId);
            send(CastConnection.RECEIVER_ID, CastConnection.NS_RECEIVER, launch);
            launchTimeout = worker.schedule(
                    () -> { if (pending != null) fail("The receiver didn't start its media player"); },
                    15, TimeUnit.SECONDS);
        }
    }

    private void handle(CastMessage m) {
        JSONObject msg;
        try {
            msg = new JSONObject(m.payload);
        } catch (JSONException e) {
            return;
        }
        String type = msg.optString("type");
        if (CastConnection.NS_RECEIVER.equals(m.namespace)) {
            if (type.equals("RECEIVER_STATUS")) onReceiverStatus(msg);
            else if (type.equals("LAUNCH_ERROR")) fail("The receiver refused to start its media player");
        } else if (CastConnection.NS_MEDIA.equals(m.namespace)) {
            if (type.equals("MEDIA_STATUS")) onMediaStatus(msg);
            else if (type.equals("LOAD_FAILED") || type.equals("LOAD_CANCELLED")) {
                if (type.equals("LOAD_FAILED")) {
                    fail("Titans couldn't play this. Direct video links (.mp4, .webm, .m3u8…) "
                            + "and videos from your phone work; most web pages don't.");
                }
            } else if (type.equals("INVALID_REQUEST")) {
                poll(); // our media session id is stale; refresh it
            }
        } else if (CastConnection.NS_CONNECTION.equals(m.namespace) && type.equals("CLOSE")) {
            if (m.source.equals(transportId)) onConnectionLost("the receiver closed the player");
        }
    }

    private void onReceiverStatus(JSONObject msg) {
        JSONObject status = msg.optJSONObject("status");
        JSONArray apps = status != null ? status.optJSONArray("applications") : null;
        String foundTransport = null;
        String foundSession = null;
        if (apps != null) {
            for (int i = 0; i < apps.length(); i++) {
                JSONObject app = apps.optJSONObject(i);
                if (app != null && APP_ID.equals(app.optString("appId"))) {
                    foundTransport = app.optString("transportId", null);
                    foundSession = app.optString("sessionId", null);
                }
            }
        }
        if (foundTransport == null) {
            // Our player app is gone (stopped from another sender or on the PC).
            if (transportId != null && pending == null) {
                transportId = null;
                setState(new State("idle", deviceName, title, 0, -1, state.volume, null, now()));
                stopCasting();
            }
            return;
        }
        boolean fresh = !foundTransport.equals(transportId);
        transportId = foundTransport;
        appSessionId = foundSession;
        if (fresh) send(transportId, CastConnection.NS_CONNECTION, json("type", "CONNECT"));
        if (pending != null) {
            cancel(launchTimeout);
            PendingLoad load = pending;
            pending = null;
            sendLoad(load);
        }
    }

    private void sendLoad(PendingLoad load) {
        JSONObject metadata = new JSONObject();
        put(metadata, "metadataType", 0);
        put(metadata, "title", load.title != null && !load.title.isEmpty() ? load.title : guessTitle(load.url));
        JSONObject media = new JSONObject();
        put(media, "contentId", load.url);
        put(media, "contentUrl", load.url);
        put(media, "streamType", "BUFFERED");
        put(media, "contentType", load.mime != null ? load.mime : guessMime(load.url));
        put(media, "metadata", metadata);
        JSONObject msg = json("type", "LOAD");
        put(msg, "requestId", ++requestId);
        put(msg, "media", media);
        put(msg, "autoplay", true);
        put(msg, "currentTime", 0);
        send(transportId, CastConnection.NS_MEDIA, msg);
        cancel(poller);
        poller = worker.scheduleWithFixedDelay(this::poll, 5, 5, TimeUnit.SECONDS);
    }

    private void onMediaStatus(JSONObject msg) {
        JSONArray list = msg.optJSONArray("status");
        if (list == null || list.length() == 0) {
            if (state.phase.equals("playing") || state.phase.equals("paused") || state.phase.equals("buffering")) {
                setState(new State("finished", deviceName, title, state.position, state.duration,
                        state.volume, null, now()));
                scheduleIdleDisconnect();
            }
            return;
        }
        JSONObject s = list.optJSONObject(0);
        if (s == null) return;
        mediaSessionId = s.optInt("mediaSessionId", mediaSessionId);
        String playerState = s.optString("playerState", "IDLE");
        JSONObject media = s.optJSONObject("media");
        double duration = media != null ? media.optDouble("duration", -1) : state.duration;
        if (Double.isNaN(duration)) duration = -1;
        JSONObject vol = s.optJSONObject("volume");
        double volume = vol != null ? vol.optDouble("level", state.volume) : state.volume;
        double position = s.optDouble("currentTime", state.position);
        String phase;
        switch (playerState) {
            case "PLAYING": phase = "playing"; break;
            case "PAUSED": phase = "paused"; break;
            case "BUFFERING": phase = "buffering"; break;
            default: {
                String reason = s.optString("idleReason", "");
                if (reason.equals("ERROR")) {
                    fail("Playback failed on the receiver");
                    return;
                }
                phase = reason.equals("CANCELLED") || reason.equals("INTERRUPTED") ? "idle" : "finished";
            }
        }
        cancel(idleTimer);
        if (phase.equals("finished") || phase.equals("idle")) scheduleIdleDisconnect();
        setState(new State(phase, deviceName, title, position, duration, volume, null, now()));
    }

    private void mediaCommand(String type, JSONObject extra) {
        if (transportId == null || mediaSessionId == 0) return;
        JSONObject msg = extra != null ? extra : new JSONObject();
        put(msg, "type", type);
        put(msg, "requestId", ++requestId);
        put(msg, "mediaSessionId", mediaSessionId);
        send(transportId, CastConnection.NS_MEDIA, msg);
    }

    private void poll() {
        if (transportId == null) return;
        JSONObject msg = json("type", "GET_STATUS");
        put(msg, "requestId", ++requestId);
        send(transportId, CastConnection.NS_MEDIA, msg);
    }

    private void scheduleIdleDisconnect() {
        cancel(idleTimer);
        idleTimer = worker.schedule(this::stopCasting, IDLE_DISCONNECT_MS, TimeUnit.MILLISECONDS);
    }

    /** Stops the player app on the receiver and ends the session. */
    private void stopCasting() {
        if (connection != null && connection.isOpen() && appSessionId != null) {
            JSONObject stop = json("type", "STOP");
            put(stop, "sessionId", appSessionId);
            put(stop, "requestId", ++requestId);
            send(CastConnection.RECEIVER_ID, CastConnection.NS_RECEIVER, stop);
        }
        teardown();
        if (!state.phase.equals("error")) setState(State.idle());
        main.post(() -> {
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
        });
    }

    private void onConnectionLost(String reason) {
        if (connection == null) return;
        boolean wasPlaying = state.active();
        teardown();
        if (wasPlaying) setState(new State("error", deviceName, title, 0, -1, state.volume,
                "Lost the connection to the receiver (" + reason + ")", now()));
        main.post(() -> {
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
        });
    }

    private void fail(String message) {
        teardown();
        setState(new State("error", deviceName, title, 0, -1, state.volume, message, now()));
        main.post(() -> {
            stopForeground(STOP_FOREGROUND_REMOVE);
            stopSelf();
        });
    }

    private void teardown() {
        cancel(poller);
        cancel(idleTimer);
        cancel(launchTimeout);
        pending = null;
        if (connection != null) connection.close();
        connection = null;
        transportId = null;
        appSessionId = null;
        mediaSessionId = 0;
        if (mediaServer != null) mediaServer.stop();
        mediaServer = null;
        releaseLocks();
    }

    @SuppressWarnings("deprecation") // WIFI_MODE_FULL_HIGH_PERF: still the right mode below API 29
    private void acquireLocks() {
        if (wakeLock == null) {
            PowerManager pm = getSystemService(PowerManager.class);
            wakeLock = pm.newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "titanscast:serving");
            wakeLock.setReferenceCounted(false);
        }
        if (wifiLock == null) {
            WifiManager wm = (WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
            int mode = Build.VERSION.SDK_INT >= 29
                    ? WifiManager.WIFI_MODE_FULL_LOW_LATENCY : WifiManager.WIFI_MODE_FULL_HIGH_PERF;
            if (wm != null) {
                wifiLock = wm.createWifiLock(mode, "titanscast:serving");
                wifiLock.setReferenceCounted(false);
            }
        }
        wakeLock.acquire(6 * 60 * 60 * 1000L); // safety cap: 6 hours
        if (wifiLock != null) wifiLock.acquire();
    }

    private void releaseLocks() {
        if (wakeLock != null && wakeLock.isHeld()) wakeLock.release();
        if (wifiLock != null && wifiLock.isHeld()) wifiLock.release();
    }

    private void send(String destination, String namespace, JSONObject message) {
        try {
            if (connection != null) connection.send(destination, namespace, message.toString());
        } catch (IOException e) {
            onConnectionLost(e.getMessage());
        }
    }

    // ---- helpers -----------------------------------------------------------

    private void setState(State next) {
        state = next;
        main.post(() -> {
            for (Listener l : listeners) l.onState(next);
            if (next.active()) updateNotification(next);
        });
    }

    private void goForeground(String text) {
        Notification n = buildNotification(text, false);
        if (Build.VERSION.SDK_INT >= 29) {
            startForeground(NOTIFICATION_ID, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK);
        } else {
            startForeground(NOTIFICATION_ID, n);
        }
    }

    private void updateNotification(State s) {
        String what = s.title != null && !s.title.isEmpty() ? s.title : "video";
        String text;
        switch (s.phase) {
            case "connecting": text = "Connecting to " + s.device + "…"; break;
            case "loading": text = "Starting " + what + "…"; break;
            case "paused": text = "Paused: " + what; break;
            case "finished": text = "Finished: " + what; break;
            default: text = "Playing " + what + " on " + s.device;
        }
        getSystemService(NotificationManager.class)
                .notify(NOTIFICATION_ID, buildNotification(text, s.phase.equals("playing") || s.phase.equals("paused")));
    }

    private Notification buildNotification(String text, boolean controls) {
        Intent open = new Intent(this, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_SINGLE_TOP);
        Notification.Builder b = new Notification.Builder(this, CHANNEL)
                .setSmallIcon(R.drawable.ic_cast)
                .setContentTitle("Titans Cast")
                .setContentText(text)
                .setOngoing(true)
                .setOnlyAlertOnce(true)
                .setContentIntent(PendingIntent.getActivity(this, 0, open, PendingIntent.FLAG_IMMUTABLE));
        if (controls) {
            b.addAction(new Notification.Action.Builder(null,
                    state.phase.equals("paused") ? "Play" : "Pause", serviceIntent(ACTION_TOGGLE, 1)).build());
        }
        b.addAction(new Notification.Action.Builder(null, "Stop", serviceIntent(ACTION_STOP, 2)).build());
        return b.build();
    }

    private PendingIntent serviceIntent(String action, int code) {
        Intent i = new Intent(this, CastService.class).setAction(action);
        return PendingIntent.getService(this, code, i, PendingIntent.FLAG_IMMUTABLE);
    }

    static void control(Context context, String action) {
        context.startService(new Intent(context, CastService.class).setAction(action));
    }

    private static long now() {
        return SystemClock.elapsedRealtime();
    }

    private static void cancel(ScheduledFuture<?> f) {
        if (f != null) f.cancel(false);
    }

    private static JSONObject json(String key, Object value) {
        JSONObject o = new JSONObject();
        put(o, key, value);
        return o;
    }

    private static void put(JSONObject o, String key, Object value) {
        try {
            o.put(key, value);
        } catch (JSONException e) {
            throw new IllegalArgumentException(e);
        }
    }

    private static void put(JSONObject o, String key, double value) {
        try {
            o.put(key, value);
        } catch (JSONException e) {
            throw new IllegalArgumentException(e);
        }
    }

    static String guessMime(String url) {
        String path = url.toLowerCase(java.util.Locale.ROOT);
        int q = path.indexOf('?');
        if (q >= 0) path = path.substring(0, q);
        if (path.endsWith(".m3u8")) return "application/x-mpegURL";
        if (path.endsWith(".mpd")) return "application/dash+xml";
        if (path.endsWith(".webm")) return "video/webm";
        if (path.endsWith(".mkv")) return "video/x-matroska";
        if (path.endsWith(".mp3")) return "audio/mpeg";
        if (path.endsWith(".m4a") || path.endsWith(".aac")) return "audio/mp4";
        if (path.endsWith(".ogg") || path.endsWith(".opus")) return "audio/ogg";
        return "video/mp4";
    }

    static String guessTitle(String url) {
        try {
            String last = Uri.parse(url).getLastPathSegment();
            return last != null && !last.isEmpty() ? last : url;
        } catch (RuntimeException e) {
            return url;
        }
    }
}
