package com.titans.cast;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.ClipData;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.OpenableColumns;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;
import android.widget.Toast;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Pick a receiver, then cast a shared link or file. Sharing to the app (or
 * "Open in app") casts straight away to the last receiver used, if it is on
 * the network.
 */
public final class MainActivity extends Activity
        implements DeviceDiscovery.Listener, CastService.Listener {
    private static final int REQUEST_FILE = 1;

    private DeviceDiscovery discovery;
    private SharedPreferences prefs;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final List<DeviceDiscovery.Device> devices = new ArrayList<>();

    // What to cast once a receiver is chosen.
    private String pendingUrl;
    private Uri pendingFile;
    private String pendingMime;
    private String pendingTitle;

    private TextView status;
    private LinearLayout nowPlaying;
    private TextView npTitle;
    private TextView npTime;
    private SeekBar npSeek;
    private SeekBar npVolume;
    private Button npToggle;
    private boolean userSeeking;
    private EditText linkField;
    private LinearLayout deviceList;
    private TextView pendingLabel;

    private final Runnable ticker = new Runnable() {
        @Override
        public void run() {
            renderPosition(CastService.currentState());
            main.postDelayed(this, 500);
        }
    };

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        prefs = getSharedPreferences("titans-cast", MODE_PRIVATE);
        discovery = new DeviceDiscovery(this, this);
        setContentView(buildUi());
        if (Build.VERSION.SDK_INT >= 33
                && checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(new String[] {Manifest.permission.POST_NOTIFICATIONS}, 0);
        }
        handleIntent(getIntent());
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        handleIntent(intent);
    }

    @Override
    protected void onStart() {
        super.onStart();
        discovery.start();
        CastService.addListener(this);
        main.post(ticker);
    }

    @Override
    protected void onStop() {
        discovery.stop();
        CastService.removeListener(this);
        main.removeCallbacks(ticker);
        super.onStop();
    }

    // ---- incoming shares ---------------------------------------------------

    private void handleIntent(Intent intent) {
        if (intent == null) return;
        String action = intent.getAction();
        String type = intent.getType();
        if (Intent.ACTION_SEND.equals(action)) {
            Uri stream = intent.getParcelableExtra(Intent.EXTRA_STREAM);
            if (stream != null && type != null && !type.startsWith("text/")) {
                setPendingFile(stream, type);
            } else {
                String text = intent.getStringExtra(Intent.EXTRA_TEXT);
                String url = text != null ? Links.firstUrl(text) : null;
                if (url == null) {
                    toast("No link found in what was shared");
                    return;
                }
                setPendingUrl(url, intent.getStringExtra(Intent.EXTRA_SUBJECT), null);
            }
        } else if (Intent.ACTION_VIEW.equals(action) && intent.getData() != null) {
            Uri data = intent.getData();
            String scheme = data.getScheme();
            if ("http".equals(scheme) || "https".equals(scheme)) {
                setPendingUrl(data.toString(), null, type);
            } else {
                setPendingFile(data, type);
            }
        } else {
            return;
        }
        intent.setAction(Intent.ACTION_MAIN); // don't re-cast on rotation
        castToRememberedDevice();
    }

    private void setPendingUrl(String url, String title, String mime) {
        pendingUrl = url;
        pendingFile = null;
        pendingMime = mime;
        pendingTitle = title;
        linkField.setText(url);
        pendingLabel.setText("Ready to cast: " + (title != null ? title : url));
    }

    private void setPendingFile(Uri uri, String mime) {
        pendingFile = uri;
        pendingUrl = null;
        pendingMime = mime != null ? mime : getContentResolver().getType(uri);
        pendingTitle = displayName(uri);
        pendingLabel.setText("Ready to cast: " + (pendingTitle != null ? pendingTitle : "file from this phone"));
    }

    private boolean hasPending() {
        return pendingUrl != null || pendingFile != null;
    }

    /** Casts at once if the last receiver used is on the network now. */
    private void castToRememberedDevice() {
        String host = prefs.getString("host", null);
        if (host == null) {
            status.setText("Choose where to cast:");
            return;
        }
        int port = prefs.getInt("port", 8009);
        String name = prefs.getString("name", host);
        for (DeviceDiscovery.Device d : devices) {
            if (d.host.equals(host) && d.port == port) {
                startCast(d.host, d.port, d.name);
                return;
            }
        }
        // Not discovered (yet): mDNS can take a moment, and some networks
        // block it. Try the remembered address directly.
        startCast(host, port, name);
    }

    private void startCast(String host, int port, String name) {
        if (!hasPending()) {
            String typed = linkField.getText().toString().trim();
            String url = Links.firstUrl(typed);
            if (url == null) {
                toast("Paste a video link or pick a file first");
                return;
            }
            setPendingUrl(url, null, null);
        }
        prefs.edit().putString("host", host).putInt("port", port).putString("name", name).apply();
        Intent i = new Intent(this, CastService.class).setAction(CastService.ACTION_CAST)
                .putExtra(CastService.EXTRA_HOST, host)
                .putExtra(CastService.EXTRA_PORT, port)
                .putExtra(CastService.EXTRA_DEVICE, name)
                .putExtra(CastService.EXTRA_TITLE, pendingTitle)
                .putExtra(CastService.EXTRA_MIME, pendingMime);
        if (pendingFile != null) {
            // Pass our read access to the shared file on to the service.
            i.setData(pendingFile);
            i.setClipData(ClipData.newRawUri("media", pendingFile));
            i.addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
        } else {
            i.putExtra(CastService.EXTRA_URL, pendingUrl);
        }
        startForegroundService(i);
        pendingUrl = null;
        pendingFile = null;
        pendingLabel.setText("");
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        super.onActivityResult(requestCode, resultCode, data);
        if (requestCode == REQUEST_FILE && resultCode == RESULT_OK && data != null && data.getData() != null) {
            Uri uri = data.getData();
            try {
                getContentResolver().takePersistableUriPermission(uri, Intent.FLAG_GRANT_READ_URI_PERMISSION);
            } catch (SecurityException ignored) {
            }
            setPendingFile(uri, getContentResolver().getType(uri));
            castToRememberedDevice();
        }
    }

    // ---- discovery and service callbacks ------------------------------------

    @Override
    public void onDevicesChanged(List<DeviceDiscovery.Device> found) {
        devices.clear();
        devices.addAll(found);
        renderDevices();
    }

    @Override
    public void onState(CastService.State s) {
        boolean active = s.active();
        nowPlaying.setVisibility(active ? View.VISIBLE : View.GONE);
        switch (s.phase) {
            case "connecting": status.setText("Connecting to " + s.device + "…"); break;
            case "loading": status.setText("Starting on " + s.device + "…"); break;
            case "playing": case "paused": case "buffering": status.setText("Casting to " + s.device); break;
            case "finished": status.setText("Finished on " + s.device); break;
            case "error": status.setText(s.error); break;
            default: status.setText(devices.isEmpty() ? "Looking for Titans on your Wi-Fi…" : "Choose where to cast:");
        }
        npTitle.setText(s.title != null ? s.title : "");
        npToggle.setText(s.phase.equals("paused") || s.phase.equals("finished") ? "▶  Play" : "❚❚  Pause");
        npVolume.setProgress((int) Math.round(s.volume * 100));
        renderPosition(s);
    }

    private void renderPosition(CastService.State s) {
        if (npSeek == null || userSeeking) return;
        double pos = s.positionNow();
        if (s.duration > 0) {
            npSeek.setEnabled(true);
            npSeek.setMax((int) s.duration);
            npSeek.setProgress((int) pos);
            npTime.setText(clock(pos) + " / " + clock(s.duration));
        } else {
            npSeek.setEnabled(false);
            npTime.setText(clock(pos));
        }
    }

    // ---- UI ----------------------------------------------------------------

    private View buildUi() {
        ScrollView scroll = new ScrollView(this);
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        int pad = dp(20);
        root.setPadding(pad, pad, pad, pad);
        scroll.addView(root);
        scroll.setOnApplyWindowInsetsListener((v, insets) -> {
            int top = insets.getSystemWindowInsetTop();
            int bottom = insets.getSystemWindowInsetBottom();
            root.setPadding(pad, pad + top, pad, pad + bottom);
            return insets;
        });

        TextView heading = new TextView(this);
        heading.setText("Titans Cast");
        heading.setTextSize(TypedValue.COMPLEX_UNIT_SP, 28);
        heading.setTypeface(Typeface.DEFAULT_BOLD);
        root.addView(heading);

        status = text("Looking for Titans on your Wi-Fi…", 16);
        status.setPadding(0, dp(8), 0, dp(12));
        root.addView(status);

        // Now playing / remote
        nowPlaying = new LinearLayout(this);
        nowPlaying.setOrientation(LinearLayout.VERTICAL);
        nowPlaying.setPadding(0, 0, 0, dp(16));
        nowPlaying.setVisibility(View.GONE);
        npTitle = text("", 18);
        npTitle.setTypeface(Typeface.DEFAULT_BOLD);
        nowPlaying.addView(npTitle);
        npSeek = new SeekBar(this);
        npSeek.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar b, int p, boolean fromUser) {
                if (fromUser) npTime.setText(clock(p) + " / " + clock(b.getMax()));
            }
            @Override public void onStartTrackingTouch(SeekBar b) { userSeeking = true; }
            @Override public void onStopTrackingTouch(SeekBar b) {
                userSeeking = false;
                seekTo(b.getProgress());
            }
        });
        nowPlaying.addView(npSeek);
        npTime = text("0:00", 14);
        npTime.setGravity(Gravity.END);
        nowPlaying.addView(npTime);

        LinearLayout buttons = new LinearLayout(this);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        buttons.addView(weighted(button("⟲ 10s", v -> seekBy(-10))));
        npToggle = button("❚❚  Pause", v -> CastService.control(this, CastService.ACTION_TOGGLE));
        buttons.addView(weighted(npToggle));
        buttons.addView(weighted(button("30s ⟳", v -> seekBy(30))));
        nowPlaying.addView(buttons);

        TextView volLabel = text("Volume", 14);
        volLabel.setPadding(0, dp(8), 0, 0);
        nowPlaying.addView(volLabel);
        npVolume = new SeekBar(this);
        npVolume.setMax(100);
        npVolume.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar b, int p, boolean fromUser) {}
            @Override public void onStartTrackingTouch(SeekBar b) {}
            @Override public void onStopTrackingTouch(SeekBar b) { setVolume(b.getProgress() / 100.0); }
        });
        nowPlaying.addView(npVolume);
        nowPlaying.addView(button("■  Stop casting", v -> CastService.control(this, CastService.ACTION_STOP)));
        root.addView(nowPlaying);

        // What to cast
        root.addView(section("What to cast"));
        pendingLabel = text("", 14);
        root.addView(pendingLabel);
        linkField = new EditText(this);
        linkField.setHint("Paste a video link (https://…)");
        linkField.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        linkField.setSingleLine(true);
        root.addView(linkField);
        LinearLayout pickRow = new LinearLayout(this);
        pickRow.addView(weighted(button("Cast link", v -> {
            String url = Links.firstUrl(linkField.getText().toString());
            if (url == null) {
                toast("That doesn't look like a link");
                return;
            }
            setPendingUrl(url, null, null);
            castToRememberedDevice();
        })));
        pickRow.addView(weighted(button("Pick a video…", v -> {
            Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT)
                    .addCategory(Intent.CATEGORY_OPENABLE)
                    .setType("*/*")
                    .putExtra(Intent.EXTRA_MIME_TYPES, new String[] {"video/*", "audio/*"});
            startActivityForResult(pick, REQUEST_FILE);
        })));
        root.addView(pickRow);

        // Receivers
        root.addView(section("Cast to"));
        deviceList = new LinearLayout(this);
        deviceList.setOrientation(LinearLayout.VERTICAL);
        root.addView(deviceList);
        root.addView(button("Add a receiver by IP address…", v -> askForAddress()));

        TextView help = text("Tip: in Firefox or any app, use Share → Titans Cast on a video link, "
                + "or share a video from your gallery. Direct video links (.mp4, .webm, .m3u8…) work; "
                + "YouTube and Netflix pages don't.", 13);
        help.setPadding(0, dp(16), 0, 0);
        help.setAlpha(0.7f);
        root.addView(help);

        renderDevices();
        return scroll;
    }

    private void renderDevices() {
        if (deviceList == null) return;
        deviceList.removeAllViews();
        String rememberedHost = prefs.getString("host", null);
        for (DeviceDiscovery.Device d : devices) {
            String label = d.name + (d.isTitans() ? "" : "  (" + (d.model.isEmpty() ? "Cast device" : d.model) + ")");
            if (d.host.equals(rememberedHost)) label = "★ " + label;
            Button b = button(label, v -> startCast(d.host, d.port, d.name));
            b.setAllCaps(false);
            deviceList.addView(b);
        }
        if (devices.isEmpty()) {
            TextView none = text(rememberedHost != null
                    ? "Searching… (last used: " + prefs.getString("name", rememberedHost) + ")"
                    : "Searching… Make sure the phone is on the same Wi-Fi as the PC.", 14);
            deviceList.addView(none);
            if (rememberedHost != null) {
                deviceList.addView(button("Cast to " + prefs.getString("name", rememberedHost),
                        v -> startCast(rememberedHost, prefs.getInt("port", 8009),
                                prefs.getString("name", rememberedHost))));
            }
        }
        if (!CastService.currentState().active() && !hasPending()) {
            status.setText(devices.isEmpty() ? "Looking for Titans on your Wi-Fi…" : "Choose where to cast:");
        }
    }

    private void askForAddress() {
        EditText field = new EditText(this);
        field.setHint("192.168.1.20");
        field.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        new AlertDialog.Builder(this)
                .setTitle("Receiver address")
                .setMessage("The PC's IP address (port 8009 unless you changed it: 1.2.3.4:8009)")
                .setView(field)
                .setPositiveButton("Cast", (d, w) -> {
                    String text = field.getText().toString().trim();
                    if (text.isEmpty()) return;
                    int port = 8009;
                    int colon = text.lastIndexOf(':');
                    if (colon > 0 && text.indexOf(':') == colon) {
                        try {
                            port = Integer.parseInt(text.substring(colon + 1));
                            text = text.substring(0, colon);
                        } catch (NumberFormatException ignored) {
                        }
                    }
                    startCast(text, port, text);
                })
                .setNegativeButton("Cancel", null)
                .show();
    }

    // ---- remote --------------------------------------------------------------

    private void seekTo(double seconds) {
        startService(new Intent(this, CastService.class).setAction(CastService.ACTION_SEEK)
                .putExtra(CastService.EXTRA_SECONDS, seconds));
    }

    private void seekBy(double delta) {
        CastService.State s = CastService.currentState();
        if (s.active()) seekTo(Math.max(0, s.positionNow() + delta));
    }

    private void setVolume(double level) {
        startService(new Intent(this, CastService.class).setAction(CastService.ACTION_VOLUME)
                .putExtra(CastService.EXTRA_LEVEL, level));
    }

    @Override
    public boolean onKeyDown(int keyCode, KeyEvent event) {
        CastService.State s = CastService.currentState();
        if (s.active() && (keyCode == KeyEvent.KEYCODE_VOLUME_UP || keyCode == KeyEvent.KEYCODE_VOLUME_DOWN)) {
            double step = keyCode == KeyEvent.KEYCODE_VOLUME_UP ? 0.05 : -0.05;
            double level = Math.max(0, Math.min(1, s.volume + step));
            npVolume.setProgress((int) Math.round(level * 100));
            setVolume(level);
            return true;
        }
        return super.onKeyDown(keyCode, event);
    }

    // ---- small helpers ---------------------------------------------------------

    private String displayName(Uri uri) {
        try (Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME},
                null, null, null)) {
            if (c != null && c.moveToFirst()) return c.getString(0);
        } catch (RuntimeException ignored) {
        }
        return uri.getLastPathSegment();
    }

    private static String clock(double seconds) {
        long s = (long) Math.max(0, seconds);
        return s >= 3600
                ? String.format(Locale.ROOT, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60)
                : String.format(Locale.ROOT, "%d:%02d", s / 60, s % 60);
    }

    private TextView text(String value, int sp) {
        TextView t = new TextView(this);
        t.setText(value);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        return t;
    }

    private TextView section(String title) {
        TextView t = text(title, 14);
        t.setTypeface(Typeface.DEFAULT_BOLD);
        t.setAllCaps(true);
        t.setPadding(0, dp(16), 0, dp(4));
        return t;
    }

    private Button button(String label, View.OnClickListener onClick) {
        Button b = new Button(this);
        b.setText(label);
        b.setAllCaps(false);
        b.setOnClickListener(onClick);
        return b;
    }

    private static View weighted(View v) {
        v.setLayoutParams(new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1));
        return v;
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private void toast(String message) {
        Toast.makeText(this, message, Toast.LENGTH_LONG).show();
    }
}
