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
    final Runnable retry = new Runnable() {
        @Override public void run() {
            if (state != ERROR) return;
            joinWifi();
            ui.postDelayed(retry, RETRY_MS);
        }
    };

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

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
        installCrashRestart();
        Window w = getWindow();
        w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);   // keep the screen on while the app is open
        w.setBackgroundDrawable(new android.graphics.drawable.ColorDrawable(Color.parseColor("#101418")));
        if (Build.VERSION.SDK_INT >= 28) w.getAttributes().layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;

        root = new FrameLayout(this);
        createWebView();
        buildOverlays();
        setContentView(root);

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
                showContent();
                ui.removeCallbacks(lostCheck);
                lostPending = true;
                ui.postDelayed(lostCheck, LOST_GRACE_MS);   // cancelled when the page reports a link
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
        btn.setOnClickListener(v -> { lastJoin = 0; joinWifi(); if (ble != null) ble.reset(); page("window.appNetChanged&&appNetChanged()"); });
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
        ui.postDelayed(retry, RETRY_MS);
    }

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
    void joinWifi() {
        long now = System.currentTimeMillis();
        if (now - lastJoin < 20000) return;
        lastJoin = now;
        try {
            WifiManager wm = (WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
            if (!wm.isWifiEnabled()) wm.setWifiEnabled(true);   // only effective on Android 9 and older or as device owner
            if (Build.VERSION.SDK_INT >= 29) {
                wm.addNetworkSuggestions(Collections.singletonList(new WifiNetworkSuggestion.Builder().setSsid(SSID).build()));
            } else {
                for (WifiConfiguration k : wm.getConfiguredNetworks()) if (("\"" + SSID + "\"").equals(k.SSID)) { wm.enableNetwork(k.networkId, true); return; }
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

    void enterKiosk() {
        DevicePolicyManager d = dpm();
        if (!d.isDeviceOwnerApp(getPackageName())) return;
        try {
            setHomeEnabled(true);
            // The file picker/saver must be allowed inside the lock, or "Save" in the page would be blocked.
            d.setLockTaskPackages(admin(), new String[]{ getPackageName(), "com.android.documentsui", "com.google.android.documentsui" });
            if (Build.VERSION.SDK_INT >= 28) { d.setKeyguardDisabled(admin(), true); d.setLockTaskFeatures(admin(), 0); }
            d.setGlobalSetting(admin(), Settings.Global.STAY_ON_WHILE_PLUGGED_IN, "7");   // screen never sleeps on a charger
            d.setStatusBarDisabled(admin(), true);
            startLockTask();
        } catch (Exception ignored) {}
    }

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

    /** Turns kiosk mode off and opens the phone's normal launcher. Works whether or not this app is device owner. */
    void leaveKiosk() {
        try {
            DevicePolicyManager d = dpm();
            if (d.isDeviceOwnerApp(getPackageName())) {
                stopLockTask();
                d.setStatusBarDisabled(admin(), false);
                if (Build.VERSION.SDK_INT >= 28) d.setKeyguardDisabled(admin(), false);
                d.clearDeviceOwnerApp(getPackageName());
            }
        } catch (Exception ignored) {}
        try { setHomeEnabled(false); } catch (Exception ignored) {}   // we stop being the home app, so the normal launcher takes over
        try {
            startActivity(new Intent(Intent.ACTION_MAIN).addCategory(Intent.CATEGORY_HOME).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK));
        } catch (Exception e) { Toast.makeText(this, "Press the Home button", Toast.LENGTH_LONG).show(); }
    }

    void exitKiosk() {   // asks first: this is reachable from the page and the error screens
        new AlertDialog.Builder(this)
            .setTitle("Return to normal launcher?")
            .setMessage("This turns off kiosk mode. To lock the phone to Room Lights again, run kiosk-setup.sh.")
            .setPositiveButton("Return", (dlg, w) -> leaveKiosk())
            .setNegativeButton("Cancel", null).show();
    }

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
        web.onResume(); immersive(); enterKiosk(); joinWifi();
        if (state == ERROR) { ui.removeCallbacks(retry); ui.post(retry); }
        page("window.appNetChanged&&appNetChanged()");   // after sleep: check the links at once
    }
    @Override protected void onPause() { resumed = false; web.onPause(); super.onPause(); }
    @Override protected void onDestroy() {
        ui.removeCallbacksAndMessages(null);
        if (ble != null) ble.stop();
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
