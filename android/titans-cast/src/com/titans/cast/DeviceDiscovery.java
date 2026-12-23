package com.titans.cast;

import android.content.Context;
import android.net.nsd.NsdManager;
import android.net.nsd.NsdServiceInfo;
import android.net.wifi.WifiManager;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;

import java.net.Inet4Address;
import java.net.InetAddress;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/** Finds Cast receivers (_googlecast._tcp) on the Wi-Fi network with Android's mDNS. */
final class DeviceDiscovery {
    static final class Device {
        final String name;
        final String model;
        final String id;
        final String host;
        final int port;

        Device(String name, String model, String id, String host, int port) {
            this.name = name;
            this.model = model;
            this.id = id;
            this.host = host;
            this.port = port;
        }

        boolean isTitans() {
            return model.startsWith("Titans") || id.startsWith("titans-");
        }
    }

    interface Listener {
        void onDevicesChanged(List<Device> devices);
    }

    private static final String SERVICE_TYPE = "_googlecast._tcp.";
    private final NsdManager nsd;
    private final WifiManager wifi;
    private final Listener listener;
    private final Handler main = new Handler(Looper.getMainLooper());
    private final Map<String, Device> devices = new LinkedHashMap<>();
    private final ArrayDeque<NsdServiceInfo> toResolve = new ArrayDeque<>();
    private boolean resolving;
    private NsdManager.DiscoveryListener discovery;
    private WifiManager.MulticastLock multicastLock;

    DeviceDiscovery(Context context, Listener listener) {
        this.nsd = (NsdManager) context.getSystemService(Context.NSD_SERVICE);
        this.wifi = (WifiManager) context.getApplicationContext().getSystemService(Context.WIFI_SERVICE);
        this.listener = listener;
    }

    void start() {
        if (discovery != null) return;
        if (wifi != null) {
            multicastLock = wifi.createMulticastLock("titans-cast-discovery");
            multicastLock.setReferenceCounted(false);
            multicastLock.acquire();
        }
        discovery = new NsdManager.DiscoveryListener() {
            @Override public void onStartDiscoveryFailed(String type, int code) { main.post(() -> discovery = null); }
            @Override public void onStopDiscoveryFailed(String type, int code) {}
            @Override public void onDiscoveryStarted(String type) {}
            @Override public void onDiscoveryStopped(String type) {}

            @Override
            public void onServiceFound(NsdServiceInfo info) {
                main.post(() -> {
                    toResolve.add(info);
                    resolveNext();
                });
            }

            @Override
            public void onServiceLost(NsdServiceInfo info) {
                main.post(() -> {
                    if (devices.remove(info.getServiceName()) != null) publish();
                });
            }
        };
        nsd.discoverServices(SERVICE_TYPE, NsdManager.PROTOCOL_DNS_SD, discovery);
    }

    void stop() {
        if (discovery != null) {
            try {
                nsd.stopServiceDiscovery(discovery);
            } catch (IllegalArgumentException ignored) {
            }
            discovery = null;
        }
        if (multicastLock != null && multicastLock.isHeld()) multicastLock.release();
        toResolve.clear();
    }

    List<Device> devices() {
        return new ArrayList<>(devices.values());
    }

    // NsdManager resolves one service at a time on older Android versions.
    @SuppressWarnings("deprecation")
    private void resolveNext() {
        if (resolving || toResolve.isEmpty()) return;
        resolving = true;
        NsdServiceInfo next = toResolve.poll();
        nsd.resolveService(next, new NsdManager.ResolveListener() {
            @Override
            public void onResolveFailed(NsdServiceInfo info, int code) {
                main.post(() -> {
                    resolving = false;
                    if (code == NsdManager.FAILURE_ALREADY_ACTIVE) toResolve.add(info);
                    main.postDelayed(DeviceDiscovery.this::resolveNext, 200);
                });
            }

            @Override
            public void onServiceResolved(NsdServiceInfo info) {
                Device device = toDevice(info);
                main.post(() -> {
                    resolving = false;
                    if (device != null) {
                        devices.put(info.getServiceName(), device);
                        publish();
                    }
                    resolveNext();
                });
            }
        });
    }

    @SuppressWarnings("deprecation")
    private static Device toDevice(NsdServiceInfo info) {
        InetAddress address = null;
        if (Build.VERSION.SDK_INT >= 34) {
            for (InetAddress a : info.getHostAddresses()) {
                if (a instanceof Inet4Address) {
                    address = a;
                    break;
                }
                if (address == null) address = a;
            }
        } else {
            address = info.getHost();
        }
        if (address == null) return null;
        Map<String, byte[]> txt = info.getAttributes();
        String name = text(txt, "fn", info.getServiceName());
        String model = text(txt, "md", "");
        String id = text(txt, "id", "");
        return new Device(name, model, id, address.getHostAddress(), info.getPort());
    }

    private static String text(Map<String, byte[]> txt, String key, String fallback) {
        byte[] value = txt != null ? txt.get(key) : null;
        return value != null ? new String(value, StandardCharsets.UTF_8) : fallback;
    }

    private void publish() {
        List<Device> list = devices();
        // Titans receivers first: they are what this app is for.
        list.sort((a, b) -> Boolean.compare(b.isTitans(), a.isTitans()));
        listener.onDevicesChanged(list);
    }
}
