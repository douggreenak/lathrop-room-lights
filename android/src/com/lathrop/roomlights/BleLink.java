package com.lathrop.roomlights;

import android.annotation.SuppressLint;
import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothGatt;
import android.bluetooth.BluetoothGattCallback;
import android.bluetooth.BluetoothGattCharacteristic;
import android.bluetooth.BluetoothGattDescriptor;
import android.bluetooth.BluetoothGattService;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.bluetooth.le.BluetoothLeScanner;
import android.bluetooth.le.ScanCallback;
import android.bluetooth.le.ScanFilter;
import android.bluetooth.le.ScanResult;
import android.bluetooth.le.ScanSettings;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.os.Handler;
import android.os.ParcelUuid;
import android.util.Log;
import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayDeque;
import java.util.Collections;
import java.util.UUID;

/**
 * Bluetooth (BLE) backup link to the controller. It carries the same text lines as the Wi-Fi WebSocket
 * (see firmware/src/ble_link.h). It stays connected in the background, so when Wi-Fi drops the page can
 * switch over at once. Everything runs on the main thread; Android's GATT callbacks are posted to it.
 */
@SuppressLint("MissingPermission")   // the activity grants/asks for the Bluetooth permissions before start()
class BleLink {
    static final UUID SVC = UUID.fromString("6E400001-B5A3-F393-E0A9-E50E24DCCA9E");
    static final UUID RX  = UUID.fromString("6E400002-B5A3-F393-E0A9-E50E24DCCA9E");   // we write commands here
    static final UUID TX  = UUID.fromString("6E400003-B5A3-F393-E0A9-E50E24DCCA9E");   // replies are notified here
    static final UUID CCCD = UUID.fromString("00002902-0000-1000-8000-00805f9b34fb");
    static final long SCAN_MS = 12000, SETUP_MS = 30000, WRITE_MS = 6000, TICK_MS = 4000;
    // Each setup step has its own time limit (see stage()); the step that hangs is named in the log.
    static final long LINK_MS = 12000, DISCOVER_MS = 8000, MTU_MS = 2500, SUBSCRIBE_MS = 5000;

    /** What the page is told: state changes, and the reply lines that arrive. */
    interface Listener {
        void state(String s, boolean ready);   // s: a short description for the page log
        void lines(String text);               // one or more lines, '\n'-separated
    }

    final Context ctx;
    final Handler ui;
    final Listener out;
    final SharedPreferences prefs;
    BluetoothGatt gatt;
    BluetoothGattCharacteristic rx, txc;
    String stage = "";                       // the setup step in progress: link, discover, mtu, subscribe
    BluetoothLeScanner scanner;
    ScanCallback scanCb;
    boolean running, ready, writing;
    int mtu = 23, fails;
    long stepStart;                          // when the current scan/connect/write started (for timeouts)
    String step = "idle", lastState = "";
    final ArrayDeque<byte[]> writes = new ArrayDeque<>();
    final ByteArrayOutputStream inbox = new ByteArrayOutputStream();

    BleLink(Context c, Handler h, Listener l) {
        ctx = c.getApplicationContext(); ui = h; out = l;
        prefs = ctx.getSharedPreferences("rl", Context.MODE_PRIVATE);
    }

    BluetoothAdapter adapter() {
        BluetoothManager m = (BluetoothManager) ctx.getSystemService(Context.BLUETOOTH_SERVICE);
        return m == null ? null : m.getAdapter();
    }

    void start() { if (running) return; running = true; ui.post(tick); }
    void stop() { running = false; ui.removeCallbacks(tick); stopScan(); drop("stopped"); }

    /** The page reports the controller's Bluetooth address (learned over Wi-Fi): later we connect without a scan. */
    void setAddress(String a) {
        if (a != null && BluetoothAdapter.checkBluetoothAddress(a.toUpperCase()) && !a.equalsIgnoreCase(prefs.getString("bleAddr", "")))
            prefs.edit().putString("bleAddr", a.toUpperCase()).apply();
    }

    /** The page saw no replies for too long: start the connection again. */
    void reset() { if (gatt != null) drop("no replies"); }

    /** Queues one command line (split into pieces that fit the link). */
    boolean send(String line) {
        if (!ready) return false;
        byte[] b = (line + "\n").getBytes(StandardCharsets.UTF_8);
        int n = Math.max(20, Math.min(mtu - 3, 244));
        for (int i = 0; i < b.length; i += n) {
            byte[] p = new byte[Math.min(n, b.length - i)];
            System.arraycopy(b, i, p, 0, p.length);
            writes.add(p);
        }
        pump();
        return true;
    }

    void report(String s) {
        Log.i("RoomLights", "BLE " + s + " (step " + step + ", fails " + fails + ")");
        if (s.equals(lastState)) return;
        lastState = s;
        out.state(s, ready);
    }

    // The heartbeat: start a scan or a connection when there is none, and catch anything that hangs.
    final Runnable tick = new Runnable() {
        @Override public void run() {
            if (!running) return;
            ui.removeCallbacks(tick);
            ui.postDelayed(tick, TICK_MS);
            long age = System.currentTimeMillis() - stepStart;
            BluetoothAdapter a = adapter();
            if (a == null) { report("This phone has no Bluetooth."); return; }
            if (!a.isEnabled()) {
                drop("off");
                try { a.enable(); } catch (Exception ignored) {}   // allowed for the kiosk (device owner); else the user turns it on
                report("Bluetooth is off.");
                return;
            }
            if (Build.VERSION.SDK_INT <= 30 && Build.VERSION.SDK_INT >= 23 && !locationOn()) {
                // Android 11 and older return NO scan results while the Location switch is off.
                if (prefs.getString("bleAddr", "").isEmpty()) { report("Turn on Location in the phone's settings: Android needs it to find Bluetooth devices."); return; }
            }
            switch (step) {
                case "scan": if (age > SCAN_MS) { stopScan(); fails++; step = "idle"; } break;
                case "connect": if (age > SETUP_MS) drop("setup took too long"); break;   // backstop; stage() times each step
                case "ready": if (writing && age > WRITE_MS) drop("write timed out"); break;
                default: begin(a);
            }
        }
    };

    boolean locationOn() {
        try {
            android.location.LocationManager lm = (android.location.LocationManager) ctx.getSystemService(Context.LOCATION_SERVICE);
            if (lm == null) return true;
            return lm.isProviderEnabled(android.location.LocationManager.GPS_PROVIDER) || lm.isProviderEnabled(android.location.LocationManager.NETWORK_PROVIDER);
        } catch (Exception e) { return true; }
    }

    boolean isController(ScanResult r) {
        android.bluetooth.le.ScanRecord sr = r.getScanRecord();
        if (sr == null) return false;
        if (sr.getServiceUuids() != null && sr.getServiceUuids().contains(new ParcelUuid(SVC))) return true;
        String n = sr.getDeviceName() != null ? sr.getDeviceName() : r.getDevice().getName();
        return "LathropLights".equals(n);
    }

    void begin(BluetoothAdapter a) {
        String addr = prefs.getString("bleAddr", "");
        // A known address connects directly (no scan, no location permission). Every third failure scans
        // instead, in case the controller was replaced.
        if (!addr.isEmpty() && fails % 3 != 2) { connect(a.getRemoteDevice(addr)); return; }
        scan(a);
    }

    void scan(BluetoothAdapter a) {
        scanner = a.getBluetoothLeScanner();
        if (scanner == null) return;
        scanCb = new ScanCallback() {
            @Override public void onScanResult(int type, ScanResult r) {
                if (!isController(r)) return;
                ui.post(() -> {
                    if (!"scan".equals(step)) return;
                    stopScan();
                    setAddress(r.getDevice().getAddress());
                    connect(r.getDevice());
                });
            }
            @Override public void onScanFailed(int code) { ui.post(() -> { if ("scan".equals(step)) { step = "idle"; fails++; } }); }
        };
        try {
            // Some Android 8 phones match 128-bit UUID filters badly: every other try scans with no filter (isController() checks).
            java.util.List<ScanFilter> filters = fails % 2 == 0
                ? Collections.singletonList(new ScanFilter.Builder().setServiceUuid(new ParcelUuid(SVC)).build()) : null;
            scanner.startScan(filters,
                new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(), scanCb);
            step = "scan"; stepStart = System.currentTimeMillis();
            report("Looking for the controller over Bluetooth…");
        } catch (Exception e) { scanCb = null; report("Bluetooth search not allowed (permission)."); }
    }

    void stopScan() {
        if (scanner != null && scanCb != null) try { scanner.stopScan(scanCb); } catch (Exception ignored) {}
        scanCb = null;
    }

    void connect(BluetoothDevice d) {
        Log.i("RoomLights", "BLE connect " + d.getAddress());
        step = "connect"; stepStart = System.currentTimeMillis();
        mtu = 23;
        try { gatt = d.connectGatt(ctx, false, cb, BluetoothDevice.TRANSPORT_LE); }
        catch (Exception e) { gatt = null; step = "idle"; fails++; return; }
        if (gatt == null) { step = "idle"; fails++; }
        else { stage("link", LINK_MS); report("Connecting over Bluetooth…"); }
    }

    // ---- setup after connecting: find the service, then a bigger packet size, then turn on replies ----
    // Service discovery comes first and the packet size second: that order works on the most phones.
    final Runnable stageTimeout = () -> {
        if (gatt == null || stage.isEmpty()) return;
        if ("mtu".equals(stage)) { Log.i("RoomLights", "BLE mtu: no answer, going on with small packets"); subscribe(); return; }
        drop(stage + " step timed out");
    };
    void stage(String s, long ms) {
        stage = s;
        ui.removeCallbacks(stageTimeout);
        if (!s.isEmpty()) ui.postDelayed(stageTimeout, ms);
        Log.i("RoomLights", "BLE setup: " + (s.isEmpty() ? "done" : s));
    }
    void discover(BluetoothGatt g, int tries) {
        if (g != gatt) return;
        if (g.discoverServices()) return;
        if (tries > 0) ui.postDelayed(() -> discover(g, tries - 1), 500);   // the stack was busy: try again
        else drop("could not start service discovery");
    }
    @SuppressWarnings("deprecation")
    void subscribe() {
        if (gatt == null || txc == null) return;
        stage("subscribe", SUBSCRIBE_MS);
        gatt.setCharacteristicNotification(txc, true);
        BluetoothGattDescriptor d = txc.getDescriptor(CCCD);
        boolean ok;
        if (d == null) ok = false;
        else if (Build.VERSION.SDK_INT >= 33) ok = gatt.writeDescriptor(d, BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE) == 0;
        else { d.setValue(BluetoothGattDescriptor.ENABLE_NOTIFICATION_VALUE); ok = gatt.writeDescriptor(d); }
        if (!ok) drop("could not turn on replies");
    }

    /** Ends the connection (if any) and lets the heartbeat start a new one. */
    void drop(String why) {
        boolean was = ready;
        stage("", 0);
        if (gatt != null || was) Log.i("RoomLights", "BLE drop: " + why + " (was ready " + was + ", step " + step + ")");
        ready = false; writing = false; rx = null; txc = null;
        writes.clear(); inbox.reset();
        if (gatt != null) { try { gatt.disconnect(); } catch (Exception ignored) {} try { gatt.close(); } catch (Exception ignored) {} }
        gatt = null;
        if ("connect".equals(step) || "ready".equals(step)) { if (!was) fails++; }
        step = "idle";
        if (was) { lastState = ""; report("Bluetooth link lost (" + why + ")."); }
    }

    @SuppressWarnings("deprecation")
    void pump() {
        if (!ready || writing || writes.isEmpty() || gatt == null || rx == null) return;
        byte[] p = writes.peek();
        boolean ok;
        try {
            if (Build.VERSION.SDK_INT >= 33) ok = gatt.writeCharacteristic(rx, p, BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT) == 0;
            else { rx.setWriteType(BluetoothGattCharacteristic.WRITE_TYPE_DEFAULT); rx.setValue(p); ok = gatt.writeCharacteristic(rx); }
        } catch (Exception e) { ok = false; }
        if (ok) { writing = true; stepStart = System.currentTimeMillis(); }
        else ui.postDelayed(this::pump, 50);   // the stack is busy for a moment: try again shortly
    }

    void received(byte[] v) {
        if (v == null) return;
        StringBuilder done = new StringBuilder();
        for (byte b : v) {
            if (b == '\n') { done.append(new String(inbox.toByteArray(), StandardCharsets.UTF_8)).append('\n'); inbox.reset(); }
            else if (inbox.size() < 32768) inbox.write(b);
        }
        if (done.length() > 0) out.lines(done.toString());
    }

    // Android calls these on a binder thread: hand everything to the main thread, and ignore an old connection.
    final BluetoothGattCallback cb = new BluetoothGattCallback() {
        @Override public void onConnectionStateChange(BluetoothGatt g, int status, int state) {
            ui.post(() -> {
                if (g != gatt) { try { g.close(); } catch (Exception ignored) {} return; }
                if (state == BluetoothProfile.STATE_CONNECTED && status == BluetoothGatt.GATT_SUCCESS) {
                    stage("discover", DISCOVER_MS);
                    ui.postDelayed(() -> discover(g, 3), 600);   // let the link settle first (some phones drop requests made at once)
                } else drop("disconnected, status " + status);
            });
        }
        @Override public void onServicesDiscovered(BluetoothGatt g, int status) {
            ui.post(() -> {
                if (g != gatt || !"discover".equals(stage)) return;
                BluetoothGattService s = status == BluetoothGatt.GATT_SUCCESS ? g.getService(SVC) : null;
                txc = s == null ? null : s.getCharacteristic(TX);
                rx = s == null ? null : s.getCharacteristic(RX);
                if (txc == null || rx == null) {
                    drop(status != BluetoothGatt.GATT_SUCCESS ? "service discovery failed, status " + status : "not a Room Lights controller");
                    if (status == BluetoothGatt.GATT_SUCCESS) prefs.edit().remove("bleAddr").apply();
                    return;
                }
                stage("mtu", MTU_MS);
                boolean asked;
                try { asked = g.requestMtu(247); } catch (Exception e) { asked = false; }
                if (!asked) subscribe();
            });
        }
        @Override public void onMtuChanged(BluetoothGatt g, int m, int status) {
            Log.i("RoomLights", "BLE mtu " + m + " status " + status);
            ui.post(() -> {
                if (g != gatt) return;
                if (status == BluetoothGatt.GATT_SUCCESS) mtu = m;
                if ("mtu".equals(stage)) subscribe();   // otherwise the timeout already moved on
            });
        }
        @Override public void onDescriptorWrite(BluetoothGatt g, BluetoothGattDescriptor d, int status) {
            ui.post(() -> {
                if (g != gatt || !"subscribe".equals(stage)) return;
                if (status != BluetoothGatt.GATT_SUCCESS) { drop("could not turn on replies, status " + status); return; }
                stage("", 0);
                // Normal priority: Wi-Fi shares the controller's radio, so Bluetooth should not hog it.
                g.requestConnectionPriority(BluetoothGatt.CONNECTION_PRIORITY_BALANCED);
                ready = true; fails = 0; step = "ready"; stepStart = System.currentTimeMillis();
                lastState = "";
                report("Bluetooth link ready.");
                pump();
            });
        }
        @Override public void onCharacteristicWrite(BluetoothGatt g, BluetoothGattCharacteristic c, int status) {
            ui.post(() -> {
                if (g != gatt) return;
                writing = false;
                if (status != BluetoothGatt.GATT_SUCCESS) { drop("write failed"); return; }
                writes.poll();
                pump();
            });
        }
        @Override public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c, byte[] v) {   // Android 13+
            final byte[] copy = v.clone();
            ui.post(() -> { if (g == gatt) received(copy); });
        }
        @SuppressWarnings("deprecation")
        @Override public void onCharacteristicChanged(BluetoothGatt g, BluetoothGattCharacteristic c) {              // Android 12 and older
            if (Build.VERSION.SDK_INT >= 33) return;   // the newer callback above handles it
            final byte[] copy = c.getValue() == null ? null : c.getValue().clone();
            ui.post(() -> { if (g == gatt) received(copy); });
        }
    };
}
