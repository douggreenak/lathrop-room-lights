package com.lathrop.roomlights;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.pm.PackageManager;
import android.app.admin.DevicePolicyManager;
import android.content.ComponentName;
import android.net.wifi.WifiConfiguration;
import android.net.wifi.WifiManager;
import android.net.wifi.WifiNetworkSuggestion;
import android.provider.Settings;
import android.view.MotionEvent;
import android.widget.Toast;
import java.util.Collections;
import android.content.Intent;
import android.graphics.Color;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.Uri;
import android.os.Bundle;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.util.Base64;
import android.util.TypedValue;
import android.view.Gravity;
import android.webkit.RenderProcessGoneDetail;
import android.webkit.ConsoleMessage;
import android.util.Log;
import android.webkit.WebResourceResponse;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import android.content.res.ColorStateList;
import android.view.View;
import android.view.Window;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.webkit.JavascriptInterface;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.FrameLayout;

import android.app.AlarmManager;
import android.app.PendingIntent;
import android.content.SharedPreferences;
import android.Manifest;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import org.json.JSONObject;

/**
 * Full-screen shell around the controller's web page: no status bar, no navigation bar.
 * The page itself ships inside the app (assets/web, served as http://192.168.4.1/ so its saved data stays
 * put), so it opens even with no link. It talks to the controller over Wi-Fi (WebSocket) and falls back to
 * Bluetooth (BleLink) when Wi-Fi is down. The page reports whether either link works; this shell shows the
 * "Can't reach the controller" screen only when neither has for a while.
 */
public class MainActivity extends Activity {
    static final String URL = "http://192.168.4.1/", SSID = "LathropLights";
    static final int PICK_FILE = 1, SAVE_FILE = 2, REQ_BLE = 3;
    byte[] pendingSave;

    WebView web;
    FrameLayout root;
    ConnectivityManager cm;
    ConnectivityManager.NetworkCallback netCb;
    final Handler ui = new Handler(Looper.getMainLooper());
    ValueCallback<Uri[]> chooser;
    static final int LOADING = 0, ERROR = 1, OK = 2;
    static final long RETRY_MS = 3000, LOST_GRACE_MS = 12000;
    int state = LOADING;
    View loadingView, errorView;
    TextView errorDetail;

    volatile Network wifi;                 // the controller's Wi-Fi network, once Android reports it
    long lastJoin;
    boolean resumed, pageReady, lostPending;
    BleLink ble;
    volatile boolean bleReady;
    String bleNote = "";

    // The page lost both links: give it a grace period (Wi-Fi roaming and Bluetooth reconnects usually take
    // a few seconds), then show the error screen with what to check. It goes away as soon as a link is back.
    final Runnable lostCheck = new Runnable() {
        @Override public void run() {
            lostPending = false;
            if (state != OK) return;
            showError(wifi == null ? "Wi-Fi is not connected to LathropLights, and " + (bleNote.isEmpty() ? "Bluetooth has no link." : bleNote)
                                   : "The controller isn’t answering over Wi-Fi or Bluetooth.");
        }
    };
    // While the error screen is up, keep trying for real (every RETRY_MS): rejoin the Wi-Fi, ask the controller directly,
    // restart the Bluetooth link, tell the page to reopen its connection, and as a last resort reload the page.
    int retryN = 0; volatile boolean probing;
    final Runnable retry = new Runnable() {
        @Override public void run() {
            if (state != ERROR) return;
            retryN++;
            if (retryN % 3 == 0) rejoinWifi();                                    // every ~9 s: push Android to (re)connect and renew the Wi-Fi request
            if (retryN % 4 == 0 && ble != null) ble.reset();                      // every ~12 s: restart the Bluetooth link
            probeController();                                                    // now: can we actually reach it?
            if (retryN % 10 == 0) quietReload();                                    // every ~30 s: the page itself may be stuck
            ui.postDelayed(retry, RETRY_MS);
        }
    };

    /** Asks the controller directly (over its Wi-Fi if Android gave us that network). If it answers, the page is told to retry at once. */
    void probeController() {
        if (probing) return;
        probing = true;
        new Thread(() -> {
            boolean ok = false;
            try {
                java.net.HttpURLConnection c = controller("/app-version");
                c.setConnectTimeout(2500); c.setReadTimeout(2500);
                ok = c.getResponseCode() == 200;
                c.disconnect();
            } catch (Exception ignored) {}
            probing = false;
            final boolean reached = ok;
            Log.i("RoomLights", "probe " + (reached ? "reached" : "no answer"));
            if (reached) ui.post(() -> { if (state == ERROR) { page("window.appNetChanged&&appNetChanged()"); retryReached++; if (retryReached >= 2) { retryReached = 0; quietReload(); } } });
            else retryReached = 0;
        }, "probe").start();
    }
    int retryReached = 0;

    /** Re-registers the Wi-Fi request and forces the phone to try the controller's network again. */
    void rejoinWifi() {
        try { cm.unregisterNetworkCallback(netCb); } catch (Exception ignored) {}
        try {
            NetworkRequest req = new NetworkRequest.Builder()
                .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
                .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).build();
            cm.requestNetwork(req, netCb);
        } catch (Exception ignored) {}
        joinWifi(true);
    }

    /** If the app ever crashes, start it again by itself (but not in a tight loop). */
    void installCrashRestart() {
        final android.content.Context app = getApplicationContext();
        Thread.setDefaultUncaughtExceptionHandler((t, e) -> {
            try {
                SharedPreferences sp = app.getSharedPreferences("rl", MODE_PRIVATE);
                long now = System.currentTimeMillis();
                if (now - sp.getLong("crash", 0) > 15000) {
                    PendingIntent pi = PendingIntent.getActivity(app, 0,
                        new Intent(app, MainActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK | Intent.FLAG_ACTIVITY_CLEAR_TASK),
                        PendingIntent.FLAG_IMMUTABLE | PendingIntent.FLAG_CANCEL_CURRENT);
                    ((AlarmManager) app.getSystemService(ALARM_SERVICE)).set(AlarmManager.RTC, now + 1500, pi);
                }
                sp.edit().putLong("crash", now).commit();
            } catch (Throwable ignored) {
            } finally { System.exit(10); }
        });
    }

    boolean askedBattery;
    android.os.PowerManager.WakeLock screenLock, cpuLock;
    android.net.wifi.WifiManager.WifiLock wifiLock;

    /** Keeps the screen lit, and the CPU and Wi-Fi awake, for as long as the app runs (Doze and idle timeouts otherwise stop it). */
    @SuppressWarnings("deprecation")
    void acquireLocks() {
        try {
            android.os.PowerManager pm = (android.os.PowerManager) getSystemService(POWER_SERVICE);
            if (screenLock == null) screenLock = pm.newWakeLock(android.os.PowerManager.SCREEN_BRIGHT_WAKE_LOCK | android.os.PowerManager.ACQUIRE_CAUSES_WAKEUP, "roomlights:screen");
            if (cpuLock == null) cpuLock = pm.newWakeLock(android.os.PowerManager.PARTIAL_WAKE_LOCK, "roomlights:cpu");
            if (!screenLock.isHeld()) screenLock.acquire();
            if (!cpuLock.isHeld()) cpuLock.acquire();
            if (wifiLock == null) wifiLock = ((WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE)).createWifiLock(WifiManager.WIFI_MODE_FULL_HIGH_PERF, "roomlights:wifi");
            if (!wifiLock.isHeld()) wifiLock.acquire();
            if (!askedBattery && !pm.isIgnoringBatteryOptimizations(getPackageName())) {
                askedBattery = true;
                if (dpm().isDeviceOwnerApp(getPackageName())) { /* owner: exempt below via lock task + wake locks */ }
                else startActivity(new Intent(Settings.ACTION_REQUEST_IGNORE_BATTERY_OPTIMIZATIONS, Uri.parse("package:" + getPackageName())));
            }
        } catch (Throwable t) { Log.w("RoomLights", "wake locks: " + t); }
    }

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        installCrashRestart();
        Window w = getWindow();
        w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON | WindowManager.LayoutParams.FLAG_DISMISS_KEYGUARD
            | WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED | WindowManager.LayoutParams.FLAG_TURN_SCREEN_ON);   // stay on, and wake/show over the lock screen
        if (Build.VERSION.SDK_INT >= 27) { setShowWhenLocked(true); setTurnScreenOn(true); }
        acquireLocks();
        registerReceiver(screenOff, new android.content.IntentFilter(Intent.ACTION_SCREEN_OFF));
        w.setBackgroundDrawable(new android.graphics.drawable.ColorDrawable(Color.parseColor("#101418")));
        if (Build.VERSION.SDK_INT >= 28) w.getAttributes().layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;

        root = new FrameLayout(this);
        createWebView();
        buildOverlays();
        setContentView(root);
        // The keyboard brings Android's status and navigation bars back, and they used to stay after it closed.
        // Whenever the system bars show up, put the full-screen mode back (a moment later, so the keyboard can finish).
        getWindow().getDecorView().setOnSystemUiVisibilityChangeListener(vis -> { ui.removeCallbacks(reImmerse); ui.postDelayed(reImmerse, 400); });
        root.getViewTreeObserver().addOnGlobalLayoutListener(() -> { ui.removeCallbacks(reImmerse); ui.postDelayed(reImmerse, 600); });

        // Draw edge to edge; only the on-screen keyboard shrinks the page.
        if (Build.VERSION.SDK_INT >= 30) {
            w.setDecorFitsSystemWindows(false);
            root.setOnApplyWindowInsetsListener((v, insets) -> {
                int ime = insets.isVisible(WindowInsets.Type.ime()) ? insets.getInsets(WindowInsets.Type.ime()).bottom : 0;
                v.setPadding(0, 0, 0, ime);
                return insets;
            });
        }   // older Android: adjustResize (manifest) shrinks the page for the keyboard

        // A Wi-Fi network with no internet (the controller's) is ignored by Android in favour of mobile data.
        // Pin this app to Wi-Fi so 192.168.4.1 is reachable.
        cm = (ConnectivityManager) getSystemService(CONNECTIVITY_SERVICE);
        netCb = new ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(final Network n) {
                Log.i("RoomLights", "wifi network available " + n);
                ui.post(() -> {
                    Network old = wifi;
                    wifi = n;
                    ui.removeCallbacks(lostCheck);
                    try { cm.bindProcessToNetwork(n); } catch (Exception ignored) {}
                    // Existing connections died with the old route: the page reconnects over the new one.
                    if (old == null || !old.equals(n)) page("window.appNetChanged&&appNetChanged()");
                });
            }
            @Override public void onLost(final Network n) {
                Log.i("RoomLights", "wifi network lost " + n);
                ui.post(() -> {
                    if (!n.equals(wifi)) return;      // some other Wi-Fi went away: not ours
                    wifi = null;
                    try { cm.bindProcessToNetwork(null); } catch (Exception ignored) {}
                    page("window.appNetChanged&&appNetChanged()");
                });
            }
        };
        NetworkRequest req = new NetworkRequest.Builder()
            .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
            .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).build();
        try { cm.requestNetwork(req, netCb); } catch (Exception ignored) {}
        joinWifi();
        ble = new BleLink(this, ui, new BleLink.Listener() {
            @Override public void state(String s, boolean ready) {
                bleReady = ready; bleNote = s;
                page("window.bleEvent&&bleEvent('state'," + JSONObject.quote(s) + "," + ready + ")");
            }
            @Override public void lines(String text) { page("window.bleEvent&&bleEvent('rx'," + JSONObject.quote(text) + ")"); }
        });
        startBle();
        reload();
    }

    @SuppressWarnings("SetJavaScriptEnabled")
    void createWebView() {
        WebView.setWebContentsDebuggingEnabled(true);   // lets chrome://inspect on a computer look at the page over USB
        web = new WebView(this);
        web.setBackgroundColor(Color.parseColor("#101418"));
        root.addView(web, 0, new FrameLayout.LayoutParams(-1, -1));
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setTextZoom(100);                    // ignore the phone's font-size setting: it made the page look zoomed and pushed the tab bar off
        s.setDomStorageEnabled(true);          // IndexedDB / localStorage (saved room model)
        s.setAllowFileAccess(false);
        s.setMediaPlaybackRequiresUserGesture(true);
        web.addJavascriptInterface(new Bridge(), "AndroidApp");
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                String h = r.getUrl().getHost();   // never navigate away from the controller (a stray link would strand the app)
                String sc = r.getUrl().getScheme();
                return ("http".equals(sc) || "https".equals(sc)) && !"192.168.4.1".equals(h);
            }
            // The page and its files come from the app itself, so they load with no link at all.
            @Override public WebResourceResponse shouldInterceptRequest(WebView v, WebResourceRequest r) {
                Uri u = r.getUrl();
                if (!"192.168.4.1".equals(u.getHost()) || !"GET".equals(r.getMethod())) return null;
                String path = u.getPath() == null || "/".equals(u.getPath()) ? "/index.html" : u.getPath();
                String type = path.endsWith(".html") ? "text/html" : path.endsWith(".png") ? "image/png"
                    : path.endsWith(".js") ? "application/javascript" : path.endsWith(".webmanifest") ? "application/manifest+json" : null;
                if (type == null || path.contains("..")) return null;
                try {
                    InputStream in = getAssets().open("web" + path);
                    Map<String, String> h = new HashMap<>();
                    h.put("Cache-Control", "no-cache");
                    return new WebResourceResponse(type, "utf-8", 200, "OK", h, in);
                } catch (Exception e) { return null; }   // not bundled: ask the controller
            }
            @Override public void onReceivedError(WebView v, WebResourceRequest r, WebResourceError e) {
                if (!r.isForMainFrame()) return;
                if (String.valueOf(e.getDescription()).contains("ERR_ABORTED")) return;
                ui.postDelayed(MainActivity.this::reload, RETRY_MS);   // only if the bundled page is missing: keep trying
            }
            @Override public void onPageFinished(WebView v, String url) {
                if (url == null || !url.startsWith("http")) return;
                pageReady = true;
                boolean stayOnError = quiet && state == ERROR;
                quiet = false;
                if (!stayOnError) {
                    showContent();
                    ui.removeCallbacks(lostCheck);
                    lostPending = true;
                    ui.postDelayed(lostCheck, LOST_GRACE_MS);   // cancelled when the page reports a link
                }
                page("window.bleEvent&&bleEvent('state'," + JSONObject.quote(bleNote) + "," + bleReady + ")");
            }
            @Override public boolean onRenderProcessGone(WebView v, RenderProcessGoneDetail d) {
                // The WebView's renderer died (out of memory etc.): that is a grey screen. Rebuild it.
                root.removeView(v);
                v.destroy();
                createWebView();
                reload();
                return true;
            }
        });
        web.setWebChromeClient(new WebChromeClient() {
            @Override public boolean onConsoleMessage(ConsoleMessage m) {   // page errors and log lines go to logcat
                Log.i("RoomLights", "page: " + m.message() + " (" + m.sourceId() + ":" + m.lineNumber() + ")");
                return true;
            }
            @Override public boolean onShowFileChooser(WebView v, ValueCallback<Uri[]> cb, FileChooserParams p) {
                if (chooser != null) chooser.onReceiveValue(null);
                chooser = cb;
                try { startActivityForResult(p.createIntent(), PICK_FILE); }
                catch (Exception e) { chooser = null; return false; }
                return true;
            }
        });
    }

    int dp(int v) { return (int) TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, v, getResources().getDisplayMetrics()); }

    TextView label(String text, int sp, String color) {
        TextView t = new TextView(this);
        t.setText(text);
        t.setTextSize(sp);
        t.setTextColor(Color.parseColor(color));
        t.setGravity(Gravity.CENTER);
        return t;
    }

    LinearLayout overlay() {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setGravity(Gravity.CENTER);
        l.setPadding(dp(32), dp(32), dp(32), dp(32));
        l.setBackgroundColor(Color.parseColor("#101418"));
        l.setClickable(true);                  // swallow touches so nothing underneath reacts
        l.setVisibility(View.GONE);
        root.addView(l, new FrameLayout.LayoutParams(-1, -1));
        return l;
    }

    Button homeButton() {
        Button b = new Button(this);
        b.setText("Return to normal launcher");
        b.setAllCaps(false);
        b.setOnClickListener(v -> exitKiosk());
        return b;
    }
    LinearLayout.LayoutParams homeLp() { LinearLayout.LayoutParams p = new LinearLayout.LayoutParams(-2, -2); p.topMargin = dp(28); return p; }

    void buildOverlays() {
        LinearLayout ld = overlay();
        ProgressBar pb = new ProgressBar(this);   // indeterminate spinning wheel
        pb.setIndeterminateTintList(ColorStateList.valueOf(Color.parseColor("#4FC3F7")));
        ld.addView(pb, new LinearLayout.LayoutParams(dp(56), dp(56)));
        TextView lt = label("Connecting to the controller…", 18, "#e0e3e7");
        lt.setPadding(0, dp(20), 0, 0);
        ld.addView(lt);
        ld.addView(homeButton(), homeLp());
        loadingView = ld;

        LinearLayout er = overlay();
        er.addView(label("Can’t reach the controller", 22, "#e0e3e7"));
        errorDetail = label("", 15, "#9aa3ad");
        errorDetail.setPadding(0, dp(12), 0, 0);
        er.addView(errorDetail);
        TextView help = label("Check that the controller has power. The phone reaches it over the Wi-Fi network LathropLights, or over Bluetooth (keep Bluetooth on).\nThis screen goes away by itself when either works.", 16, "#e0e3e7");
        help.setPadding(0, dp(16), 0, dp(24));
        er.addView(help);
        Button btn = new Button(this);
        btn.setText("Try again");
        btn.setOnClickListener(v -> { retryN = 0; rejoinWifi(); probeController(); if (ble != null) ble.reset(); page("window.appNetChanged&&appNetChanged()"); });
        er.addView(btn, new LinearLayout.LayoutParams(-2, -2));
        er.addView(homeButton(), homeLp());
        errorView = er;
    }

    void showContent() {
        state = OK;
        ui.removeCallbacks(retry);
        loadingView.setVisibility(View.GONE);
        errorView.setVisibility(View.GONE);
    }

    void showError(String detail) {
        state = ERROR;
        errorDetail.setText(detail);
        loadingView.setVisibility(View.GONE);
        errorView.setVisibility(View.VISIBLE);
        ui.removeCallbacks(retry);
        retryN = 0;
        ui.post(retry);   // first attempt now, not after the wait
    }

    boolean quiet;
    /** Reloads the page behind the error screen: the screen stays until a link really works (linkChanged(true)). */
    void quietReload() { quiet = true; pageReady = false; web.loadUrl(URL); }

    /** Loads the page (from the app). */
    void reload() {
        pageReady = false;
        ui.removeCallbacks(lostCheck); lostPending = false;
        state = LOADING;
        errorView.setVisibility(View.GONE);
        loadingView.setVisibility(View.VISIBLE);
        web.loadUrl(URL);
    }

    /** Runs a line of script in the page (any thread). */
    void page(String js) { ui.post(() -> { if (web != null && pageReady) web.evaluateJavascript(js, null); }); }

    /** The page says whether it can reach the controller (over Wi-Fi or Bluetooth). */
    void linkChanged(boolean up) {
        Log.i("RoomLights", "page link " + (up ? "up" : "down") + ", wifi " + (wifi != null));
        if (up) { ui.removeCallbacks(lostCheck); lostPending = false; if (state == ERROR) showContent(); }
        else if (state == OK && !lostPending) { lostPending = true; ui.postDelayed(lostCheck, LOST_GRACE_MS); }   // repeats keep the first deadline
    }

    // ---- Bluetooth: permissions, then the link runs in the background for as long as the app is open ----
    String[] blePerms() {
        return Build.VERSION.SDK_INT >= 31
            ? new String[]{ Manifest.permission.BLUETOOTH_SCAN, Manifest.permission.BLUETOOTH_CONNECT }
            : new String[]{ Manifest.permission.ACCESS_FINE_LOCATION };   // Android 11 and older: needed to search
    }

    void startBle() {
        List<String> missing = new ArrayList<>();
        DevicePolicyManager d = dpm();
        boolean owner = d.isDeviceOwnerApp(getPackageName());
        for (String p : blePerms()) {
            if (owner) try { d.setPermissionGrantState(admin(), getPackageName(), p, DevicePolicyManager.PERMISSION_GRANT_STATE_GRANTED); } catch (Exception ignored) {}
            if (checkSelfPermission(p) != PackageManager.PERMISSION_GRANTED) missing.add(p);
        }
        if (missing.isEmpty()) ble.start();
        else requestPermissions(missing.toArray(new String[0]), REQ_BLE);
    }

    @Override public void onRequestPermissionsResult(int req, String[] perms, int[] res) {
        if (req == REQ_BLE) ble.start();   // even if refused: a known controller address still connects on Android 11 and older
        else super.onRequestPermissionsResult(req, perms, res);
    }

    /** Saves the controller's Wi-Fi so the phone joins it by itself (no password: the controller's network is open). */
    @SuppressWarnings("deprecation")
    void joinWifi() { joinWifi(false); }

    @SuppressWarnings("deprecation")
    void joinWifi(boolean force) {
        long now = System.currentTimeMillis();
        if (!force && now - lastJoin < 20000) return;
        lastJoin = now;
        try {
            WifiManager wm = (WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
            if (!wm.isWifiEnabled()) wm.setWifiEnabled(true);   // only effective on Android 9 and older or as device owner
            if (Build.VERSION.SDK_INT >= 29) {
                wm.addNetworkSuggestions(Collections.singletonList(new WifiNetworkSuggestion.Builder().setSsid(SSID).build()));
                if (force) try { wm.reconnect(); } catch (Exception ignored) {}
            } else {
                for (WifiConfiguration k : wm.getConfiguredNetworks()) if (("\"" + SSID + "\"").equals(k.SSID)) { wm.enableNetwork(k.networkId, true); if (force) wm.reconnect(); return; }
                WifiConfiguration c = new WifiConfiguration();
                c.SSID = "\"" + SSID + "\"";
                c.allowedKeyManagement.set(WifiConfiguration.KeyMgmt.NONE);
                int id = wm.addNetwork(c);
                if (id >= 0) wm.enableNetwork(id, true);
            }
        } catch (Exception ignored) {}
    }

    // ---- kiosk mode: only when the app is the device owner (see kiosk-setup.sh) ----
    DevicePolicyManager dpm() { return (DevicePolicyManager) getSystemService(DEVICE_POLICY_SERVICE); }
    ComponentName admin() { return new ComponentName(this, AdminReceiver.class); }

    /** Packages the kiosk never hides: this app, the file picker, the WebView, and Settings (a way back in for a technician). */
    static final String[] KEEP = { "com.lathrop.roomlights", "com.android.settings", "com.android.documentsui", "com.google.android.documentsui",
        "com.google.android.webview", "com.android.webview", "com.android.chrome", "com.android.systemui", "com.android.bluetooth", "android" };

    /** Owner only: hides every other app that has a launcher icon or is a home screen, so nothing else on the phone can be opened. */
    void hideOtherApps(DevicePolicyManager d) {
        SharedPreferences sp = getSharedPreferences("rl", MODE_PRIVATE);
        if (System.currentTimeMillis() - sp.getLong("hiddenAt", 0) < 600000) return;
        java.util.Set<String> hidden = new java.util.HashSet<>(sp.getStringSet("hidden", new java.util.HashSet<String>()));
        PackageManager pm = getPackageManager();
        java.util.List<String> keep = java.util.Arrays.asList(KEEP);
        for (String cat : new String[]{ Intent.CATEGORY_LAUNCHER, Intent.CATEGORY_HOME }) {
            for (android.content.pm.ResolveInfo r : pm.queryIntentActivities(new Intent(Intent.ACTION_MAIN).addCategory(cat), 0)) {
                String pkg = r.activityInfo.packageName;
                if (keep.contains(pkg) || hidden.contains(pkg)) continue;
                try { if (d.setApplicationHidden(admin(), pkg, true)) hidden.add(pkg); } catch (Exception ignored) {}
            }
        }
        sp.edit().putStringSet("hidden", hidden).putLong("hiddenAt", System.currentTimeMillis()).apply();
    }

    void showOtherApps(DevicePolicyManager d) {
        SharedPreferences sp = getSharedPreferences("rl", MODE_PRIVATE);
        for (String pkg : sp.getStringSet("hidden", new java.util.HashSet<String>())) try { d.setApplicationHidden(admin(), pkg, false); } catch (Exception ignored) {}
        sp.edit().remove("hidden").remove("hiddenAt").apply();
    }

    void enterKiosk() {
        DevicePolicyManager d = dpm();
        SharedPreferences kp = getSharedPreferences("rl", MODE_PRIVATE);
        if (d.isDeviceOwnerApp(getPackageName())) kp.edit().remove("kioskOff").apply();   // kiosk-setup.sh was run again: kiosk is wanted
        else if (kp.getBoolean("kioskOff", false)) return;                                // the user left kiosk mode on purpose
        if (!d.isDeviceOwnerApp(getPackageName())) {
            // Not the device owner (kiosk-setup.sh was not run): the best Android allows is "screen pinning", which asks once.
            try { android.app.ActivityManager am = (android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE);
                  if (am.getLockTaskModeState() == android.app.ActivityManager.LOCK_TASK_MODE_NONE) startLockTask(); } catch (Exception ignored) {}
            return;
        }
        try {
            setHomeEnabled(true);
            // Each step is separate: one that this phone refuses must not stop the ones after it (Home, lock, hiding).
            // The file picker/saver must be allowed inside the lock, or "Save" in the page would be blocked.
            try { d.setLockTaskPackages(admin(), new String[]{ getPackageName(), "com.android.documentsui", "com.google.android.documentsui", "com.android.packageinstaller", "com.google.android.packageinstaller" }); } catch (Exception e) { Log.w("RoomLights", "lockTaskPackages: " + e); }
            try { if (Build.VERSION.SDK_INT >= 28) { d.setKeyguardDisabled(admin(), true); d.setLockTaskFeatures(admin(), 0); } } catch (Exception e) { Log.w("RoomLights", "keyguard: " + e); }
            try { d.setKeyguardDisabledFeatures(admin(), DevicePolicyManager.KEYGUARD_DISABLE_FEATURES_ALL); } catch (Exception e) { Log.w("RoomLights", "keyguard features: " + e); }
            try { d.setGlobalSetting(admin(), Settings.Global.STAY_ON_WHILE_PLUGGED_IN, "7"); } catch (Exception e) { Log.w("RoomLights", "stayOn: " + e); }   // screen never sleeps on a charger
            try { d.setStatusBarDisabled(admin(), true); } catch (Exception e) { Log.w("RoomLights", "statusBar: " + e); }
            // Home always means this app, whatever the phone's launcher says.
            try {
                android.content.IntentFilter f = new android.content.IntentFilter(Intent.ACTION_MAIN);
                f.addCategory(Intent.CATEGORY_HOME); f.addCategory(Intent.CATEGORY_DEFAULT);
                d.addPersistentPreferredActivity(admin(), f, new ComponentName(this, "com.lathrop.roomlights.HomeAlias"));
            } catch (Exception e) { Log.w("RoomLights", "home: " + e); }
            try { hideOtherApps(d); } catch (Exception e) { Log.w("RoomLights", "hide: " + e); }
            if (((android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE)).getLockTaskModeState() == android.app.ActivityManager.LOCK_TASK_MODE_NONE) startLockTask();
        } catch (Exception e) { Log.w("RoomLights", "kiosk: " + e); }
    }


    // ---- in-app update: the controller serves the newest APK at /RoomLights.apk and its version at /app-version ----
    int myVersion() { try { return getPackageManager().getPackageInfo(getPackageName(), 0).versionCode; } catch (Exception e) { return 0; } }

    java.net.HttpURLConnection controller(String path) throws java.io.IOException {
        java.net.URL u = new java.net.URL("http://192.168.4.1" + path);
        Network n = wifi;
        java.net.HttpURLConnection c = (java.net.HttpURLConnection) (n != null ? n.openConnection(u) : u.openConnection());
        c.setConnectTimeout(5000); c.setReadTimeout(15000);
        return c;
    }

    void updateSay(String state, String text) { page("window.appUpdate&&appUpdate(" + JSONObject.quote(state) + "," + JSONObject.quote(text) + ")"); }

    void checkUpdate() {
        new Thread(() -> {
            try {
                java.net.HttpURLConnection c = controller("/app-version");
                java.io.BufferedReader r = new java.io.BufferedReader(new java.io.InputStreamReader(c.getInputStream()));
                int v = Integer.parseInt(r.readLine().trim()); c.disconnect();
                if (v > myVersion()) updateSay("available", String.valueOf(v)); else updateSay("current", "");
            } catch (Exception e) { updateSay("error", "Could not reach the controller. Join its Wi-Fi (LathropLights) and try again."); }
        }).start();
    }

    void installUpdate() {
        DevicePolicyManager d = dpm();
        boolean owner = d.isDeviceOwnerApp(getPackageName());
        if (!owner && Build.VERSION.SDK_INT >= 26 && !getPackageManager().canRequestPackageInstalls()) {
            updateSay("error", "Allow this app to install apps (Android is opening that setting), then press Update again.");
            startActivity(new Intent(Settings.ACTION_MANAGE_UNKNOWN_APP_SOURCES, Uri.parse("package:" + getPackageName())));
            return;
        }
        // Screen pinning blocks Android's install screen (it looks like "the app can't close"): let go first.
        // The app reopens by itself after the update (ReplacedReceiver) and pins again.
        if (!owner) try { stopLockTask(); } catch (Exception ignored) {}
        new Thread(() -> {
            try {
                java.net.HttpURLConnection c = controller("/RoomLights.apk");
                int len = c.getContentLength();
                android.content.pm.PackageInstaller pi = getPackageManager().getPackageInstaller();
                int id = pi.createSession(new android.content.pm.PackageInstaller.SessionParams(android.content.pm.PackageInstaller.SessionParams.MODE_FULL_INSTALL));
                android.content.pm.PackageInstaller.Session ss = pi.openSession(id);
                try (InputStream in = c.getInputStream(); OutputStream o = ss.openWrite("app", 0, len > 0 ? len : -1)) {
                    byte[] buf = new byte[16384]; int n, got = 0;
                    while ((n = in.read(buf)) > 0) { o.write(buf, 0, n); got += n; }
                    ss.fsync(o);
                    if (got < 10000) throw new java.io.IOException("download too small");
                }
                c.disconnect();
                updateSay("busy", "Installing…");
                PendingIntent pe = PendingIntent.getBroadcast(this, id, new Intent(this, InstallReceiver.class),
                    PendingIntent.FLAG_UPDATE_CURRENT | (Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0));
                ss.commit(pe.getIntentSender());
                ss.close();
            } catch (Exception e) { Log.w("RoomLights", "update failed: " + e); updateSay("error", "The update failed (" + e.getMessage() + "). Check the Wi-Fi link and try again."); }
        }).start();
    }

    /** "owner" (fully locked), "pinned" (screen pinning only) or "none". */
    String kioskState() {
        if (dpm().isDeviceOwnerApp(getPackageName())) return "owner";
        try { return ((android.app.ActivityManager) getSystemService(ACTIVITY_SERVICE)).getLockTaskModeState() != android.app.ActivityManager.LOCK_TASK_MODE_NONE ? "pinned" : "none"; }
        catch (Exception e) { return "none"; }
    }

    // If the screen is switched off (power button, timeout), switch it straight back on.
    final android.content.BroadcastReceiver screenOff = new android.content.BroadcastReceiver() {
        @SuppressWarnings("deprecation")
        @Override public void onReceive(android.content.Context c, Intent i) {
            try {
                android.os.PowerManager pm = (android.os.PowerManager) getSystemService(POWER_SERVICE);
                pm.newWakeLock(android.os.PowerManager.SCREEN_BRIGHT_WAKE_LOCK | android.os.PowerManager.ACQUIRE_CAUSES_WAKEUP, "roomlights:wake").acquire(4000);
            } catch (Throwable ignored) {}
        }
    };

    // Hidden way out of kiosk mode: tap the top-left corner 7 times within 5 seconds.
    int cornerTaps = 0; long cornerFirst = 0;
    @Override public boolean dispatchTouchEvent(MotionEvent e) {
        if (e.getActionMasked() == MotionEvent.ACTION_DOWN && e.getX() < dp(90) && e.getY() < dp(90)) {
            long now = System.currentTimeMillis();
            if (now - cornerFirst > 5000) { cornerFirst = now; cornerTaps = 0; }
            if (++cornerTaps >= 7) { cornerTaps = 0; leaveKiosk(); }
        }
        return super.dispatchTouchEvent(e);
    }

    ComponentName homeAlias() { return new ComponentName(this, "com.lathrop.roomlights.HomeAlias"); }

    void setHomeEnabled(boolean on) {
        getPackageManager().setComponentEnabledSetting(homeAlias(),
            on ? PackageManager.COMPONENT_ENABLED_STATE_ENABLED : PackageManager.COMPONENT_ENABLED_STATE_DISABLED, PackageManager.DONT_KILL_APP);
    }

    /** Opens the phone's normal launcher. As device owner this is only temporary: the app stays the owner and the home app,
     *  so the Home button comes straight back here, and onResume locks the phone to the app again. Without device owner
     *  (screen pinning only) it turns kiosk mode off for good, as before. */
    void leaveKiosk() {
        DevicePolicyManager d = dpm();
        boolean owner = d.isDeviceOwnerApp(getPackageName());
        if (!owner) {
            // Remember the choice, or onResume would pin the app again straight away.
            getSharedPreferences("rl", MODE_PRIVATE).edit().putBoolean("kioskOff", true).apply();
            try { stopLockTask(); } catch (Exception ignored) {}
            try { setHomeEnabled(false); } catch (Exception ignored) {}
        } else {
            try {
                stopLockTask();
                showOtherApps(d);                        // the stock launcher was hidden: bring it back for now
                d.setStatusBarDisabled(admin(), false);
            } catch (Exception ignored) {}
        }
        ui.postDelayed(() -> {   // give Android a moment to finish leaving lock-task mode
            try {
                Intent home = new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                if (owner) {   // Home is pinned to this app, so name the phone's own launcher
                    for (android.content.pm.ResolveInfo r : getPackageManager().queryIntentActivities(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME), 0)) {
                        if (!getPackageName().equals(r.activityInfo.packageName)) { home.setComponent(new ComponentName(r.activityInfo.packageName, r.activityInfo.name)); break; }
                    }
                }
                startActivity(home);
            } catch (Exception e) { Toast.makeText(this, "Could not open the launcher", Toast.LENGTH_LONG).show(); }
        }, 400);
    }

    void exitKiosk() {   // asks first: this is reachable from the page and the error screens
        new AlertDialog.Builder(this)
            .setTitle("Return to normal launcher?")
            .setMessage("Opens the phone\u2019s normal launcher for now. Pressing Home returns to Room Lights and locks the phone to it again.")
            .setPositiveButton("Return", (dlg, w) -> leaveKiosk())
            .setNegativeButton("Cancel", null).show();
    }

    final Runnable reImmerse = this::immersive;

    @SuppressWarnings("deprecation")
    void immersive() {
        if (Build.VERSION.SDK_INT >= 30) {
            WindowInsetsController c = getWindow().getInsetsController();
            if (c == null) return;
            c.hide(WindowInsets.Type.systemBars());
            c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        } else {
            getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_FULLSCREEN | View.SYSTEM_UI_FLAG_LAYOUT_STABLE | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
        }
    }

    @Override public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) immersive();
    }

    @Override protected void onResume() {
        super.onResume();
        resumed = true;
        acquireLocks(); web.onResume(); immersive(); enterKiosk(); joinWifi();
        if (state == ERROR) { ui.removeCallbacks(retry); ui.post(retry); }
        page("window.appNetChanged&&appNetChanged()");   // after sleep: check the links at once
    }
    @Override protected void onPause() { resumed = false; web.onPause(); super.onPause(); }
    @Override protected void onDestroy() {
        ui.removeCallbacksAndMessages(null);
        try { unregisterReceiver(screenOff); } catch (Exception ignored) {}
        if (ble != null) ble.stop();
        try { if (screenLock != null && screenLock.isHeld()) screenLock.release(); if (cpuLock != null && cpuLock.isHeld()) cpuLock.release(); if (wifiLock != null && wifiLock.isHeld()) wifiLock.release(); } catch (Exception ignored) {}
        try { cm.unregisterNetworkCallback(netCb); } catch (Exception ignored) {}
        try { cm.bindProcessToNetwork(null); } catch (Exception ignored) {}
        web.destroy();
        super.onDestroy();
    }

    @Override public void onBackPressed() { if (web.canGoBack()) web.goBack(); else super.onBackPressed(); }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        if (req == PICK_FILE && chooser != null) {
            chooser.onReceiveValue(WebChromeClient.FileChooserParams.parseResult(res, data));
            chooser = null;
        } else if (req == SAVE_FILE) {
            if (res == RESULT_OK && data != null && data.getData() != null && pendingSave != null) {
                try (OutputStream o = getContentResolver().openOutputStream(data.getData())) { o.write(pendingSave); }
                catch (Exception e) { Toast.makeText(this, "Could not save the file", Toast.LENGTH_LONG).show(); }
            }
            pendingSave = null;
        } else super.onActivityResult(req, res, data);
    }

    /** Lets the page save files: Android's own "save as" picker (works on every version, needs no permission). */
    class Bridge {
        @JavascriptInterface public String appVersion() { return String.valueOf(myVersion()); }
        @JavascriptInterface public void checkUpdate() { MainActivity.this.checkUpdate(); }
        @JavascriptInterface public void installUpdate() { ui.post(MainActivity.this::installUpdate); }
        @JavascriptInterface public String kioskState() { return MainActivity.this.kioskState(); }
        @JavascriptInterface public void exitKiosk() { ui.post(MainActivity.this::exitKiosk); }
        // Bluetooth backup link (see BleLink and the page's "link" code)
        @JavascriptInterface public boolean bleReady() { return bleReady; }
        @JavascriptInterface public boolean bleSend(String line) {
            if (!bleReady) return false;
            ui.post(() -> ble.send(line));
            return true;
        }
        @JavascriptInterface public void bleReset() { ui.post(() -> ble.reset()); }
        @JavascriptInterface public void bleAddress(String a) { ui.post(() -> ble.setAddress(a)); }
        @JavascriptInterface public void linkState(boolean up) { ui.post(() -> linkChanged(up)); }
        // Clock "pull": set this phone's clock from the controller. Android allows that only for the device
        // owner (kiosk mode), and only with automatic (network) time off. Returns "" or what went wrong.
        @JavascriptInterface public String setPhoneTime(double ms) {
            if (Build.VERSION.SDK_INT < 28) return "This phone’s Android version does not let apps set the clock. Set it in the phone’s Settings.";
            DevicePolicyManager d = dpm();
            if (!d.isDeviceOwnerApp(getPackageName())) return "Only the kiosk-mode app can set this phone’s clock (see kiosk-setup.sh). Set it in the phone’s Settings instead.";
            try {
                if (Build.VERSION.SDK_INT >= 30) d.setAutoTimeEnabled(admin(), false);
                else d.setGlobalSetting(admin(), Settings.Global.AUTO_TIME, "0");
                return d.setTime(admin(), (long) ms) ? "" : "Android refused to change the clock.";
            } catch (Exception e) { return "Could not set this phone’s clock (" + e.getMessage() + ")."; }
        }
        /** Back to the phone's own automatic (network) time, when the page goes back to "this phone sets the controller". */
        @JavascriptInterface public void phoneAutoTime() {
            DevicePolicyManager d = dpm();
            if (Build.VERSION.SDK_INT < 28 || !d.isDeviceOwnerApp(getPackageName())) return;
            try {
                if (Build.VERSION.SDK_INT >= 30) d.setAutoTimeEnabled(admin(), true);
                else d.setGlobalSetting(admin(), Settings.Global.AUTO_TIME, "1");
            } catch (Exception ignored) {}
        }
        @JavascriptInterface public void save(String name, String mime, String base64) {
            final byte[] bytes;
            try { bytes = Base64.decode(base64, Base64.DEFAULT); } catch (Exception e) { return; }
            final String n = name, m = mime;
            ui.post(() -> {
                pendingSave = bytes;
                Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(m).putExtra(Intent.EXTRA_TITLE, n);
                try { startActivityForResult(i, SAVE_FILE); } catch (Exception e) { pendingSave = null; }
            });
        }
    }
}
