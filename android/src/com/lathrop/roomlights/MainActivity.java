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

import java.io.OutputStream;
import java.io.IOException;

/** Full-screen shell around the controller's web page: no status bar, no navigation bar. */
public class MainActivity extends Activity {
    static final String URL = "http://192.168.4.1/", SSID = "LathropLights";
    static final int PICK_FILE = 1, SAVE_FILE = 2;
    byte[] pendingSave;

    WebView web;
    FrameLayout root;
    ConnectivityManager cm;
    ConnectivityManager.NetworkCallback netCb;
    final Handler ui = new Handler(Looper.getMainLooper());
    ValueCallback<Uri[]> chooser;
    static final int LOADING = 0, ERROR = 1, OK = 2;
    static final long LOAD_TIMEOUT_MS = 20000, RETRY_MS = 3000;
    int state = LOADING;
    View loadingView, errorView;
    TextView errorDetail;

    final Runnable retry = new Runnable() {
        @Override public void run() { if (state == ERROR) reload(); }
    };
    // A page that never finishes (controller accepts the connection but stalls) would otherwise sit on a blank screen forever.
    final Runnable watchdog = new Runnable() {
        @Override public void run() { if (state == LOADING) showError("The controller isn’t responding."); }
    };

    @Override protected void onCreate(Bundle b) {
        super.onCreate(b);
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
            @Override public void onAvailable(Network n) { cm.bindProcessToNetwork(n); ui.post(() -> { if (state != OK) reload(); }); }
            @Override public void onLost(Network n) { cm.bindProcessToNetwork(null); ui.post(() -> showError("Lost the Wi-Fi connection.")); }
        };
        NetworkRequest req = new NetworkRequest.Builder()
            .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
            .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).build();
        cm.requestNetwork(req, netCb);
        joinWifi();
        showLoading();
        web.loadUrl(URL);
    }

    @SuppressWarnings("SetJavaScriptEnabled")
    void createWebView() {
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
            @Override public void onPageStarted(WebView v, String url, android.graphics.Bitmap icon) {
                if (state != ERROR) showLoading();
            }
            @Override public void onReceivedError(WebView v, WebResourceRequest r, WebResourceError e) {
                if (r.isForMainFrame()) showError("Can’t reach the controller.");
            }
            @Override public void onReceivedHttpError(WebView v, WebResourceRequest r, WebResourceResponse e) {
                if (r.isForMainFrame() && e.getStatusCode() >= 400) showError("The controller returned an error (" + e.getStatusCode() + ").");
            }
            @Override public void onPageFinished(WebView v, String url) {
                if (state == LOADING) showContent();   // an error already reported for this load keeps its screen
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
        TextView help = label("Join the Wi-Fi network LathropLights.\nThis screen retries by itself.", 16, "#e0e3e7");
        help.setPadding(0, dp(16), 0, dp(24));
        er.addView(help);
        Button btn = new Button(this);
        btn.setText("Try again");
        btn.setOnClickListener(v -> reload());
        er.addView(btn, new LinearLayout.LayoutParams(-2, -2));
        er.addView(homeButton(), homeLp());
        errorView = er;
    }

    void showLoading() {
        state = LOADING;
        errorView.setVisibility(View.GONE);
        loadingView.setVisibility(View.VISIBLE);
        ui.removeCallbacks(retry);
        ui.removeCallbacks(watchdog);
        ui.postDelayed(watchdog, LOAD_TIMEOUT_MS);
    }

    void showContent() {
        state = OK;
        ui.removeCallbacks(retry);
        ui.removeCallbacks(watchdog);
        loadingView.setVisibility(View.GONE);
        errorView.setVisibility(View.GONE);
    }

    void showError(String detail) {
        state = ERROR;
        web.stopLoading();
        ui.removeCallbacks(watchdog);
        errorDetail.setText(detail);
        loadingView.setVisibility(View.GONE);
        errorView.setVisibility(View.VISIBLE);
        ui.removeCallbacks(retry);
        ui.postDelayed(retry, RETRY_MS);
    }

    void reload() {
        showLoading();
        web.loadUrl(URL);
    }

    /** Saves the controller's Wi-Fi so the phone joins it by itself (no password: the controller's network is open). */
    @SuppressWarnings("deprecation")
    void joinWifi() {
        try {
            WifiManager wm = (WifiManager) getApplicationContext().getSystemService(WIFI_SERVICE);
            if (!wm.isWifiEnabled()) wm.setWifiEnabled(true);   // only effective on Android 9 and older or as device owner
            if (Build.VERSION.SDK_INT >= 29) {
                wm.addNetworkSuggestions(Collections.singletonList(new WifiNetworkSuggestion.Builder().setSsid(SSID).build()));
            } else {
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

    @Override protected void onResume() { super.onResume(); web.onResume(); immersive(); enterKiosk(); if (state == ERROR) reload(); }
    @Override protected void onPause() { web.onPause(); super.onPause(); }
    @Override protected void onDestroy() { ui.removeCallbacksAndMessages(null); try { cm.unregisterNetworkCallback(netCb); } catch (Exception ignored) {} web.destroy(); super.onDestroy(); }

    @Override public void onBackPressed() { if (web.canGoBack()) web.goBack(); else super.onBackPressed(); }

    @Override protected void onActivityResult(int req, int res, Intent data) {
        if (req == PICK_FILE && chooser != null) {
            chooser.onReceiveValue(WebChromeClient.FileChooserParams.parseResult(res, data));
            chooser = null;
        } else if (req == SAVE_FILE) {
            if (res == RESULT_OK && data != null && data.getData() != null && pendingSave != null) {
                try (OutputStream o = getContentResolver().openOutputStream(data.getData())) { o.write(pendingSave); } catch (IOException ignored) {}
            }
            pendingSave = null;
        } else super.onActivityResult(req, res, data);
    }

    /** Lets the page save files: Android's own "save as" picker (works on every version, needs no permission). */
    class Bridge {
        @JavascriptInterface public void exitKiosk() { ui.post(MainActivity.this::exitKiosk); }
        @JavascriptInterface public void save(String name, String mime, String base64) {
            final byte[] bytes = Base64.decode(base64, Base64.DEFAULT);
            final String n = name, m = mime;
            ui.post(() -> {
                pendingSave = bytes;
                Intent i = new Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType(m).putExtra(Intent.EXTRA_TITLE, n);
                try { startActivityForResult(i, SAVE_FILE); } catch (Exception e) { pendingSave = null; }
            });
        }
    }
}
