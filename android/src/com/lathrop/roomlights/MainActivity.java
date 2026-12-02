package com.lathrop.roomlights;

import android.app.Activity;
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
    static final String URL = "http://192.168.4.1/";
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

    void buildOverlays() {
        LinearLayout ld = overlay();
        ProgressBar pb = new ProgressBar(this);   // indeterminate spinning wheel
        pb.setIndeterminateTintList(ColorStateList.valueOf(Color.parseColor("#4FC3F7")));
        ld.addView(pb, new LinearLayout.LayoutParams(dp(56), dp(56)));
        TextView lt = label("Connecting to the controller…", 18, "#e0e3e7");
        lt.setPadding(0, dp(20), 0, 0);
        ld.addView(lt);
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

    @Override protected void onResume() { super.onResume(); web.onResume(); immersive(); if (state == ERROR) reload(); }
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
