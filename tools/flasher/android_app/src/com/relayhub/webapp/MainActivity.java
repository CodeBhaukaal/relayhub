package com.relayhub.webapp;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.graphics.Color;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.webkit.CookieManager;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceError;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.util.Locale;

/**
 * RelayHub web app: shows the RelayHub website full-screen like a native app.
 * The start URL comes from assets/config.json, written by RelayHub Flasher when
 * it builds the APK, so one compiled template serves every installation.
 */
public class MainActivity extends Activity {
    private static final int BG = Color.rgb(15, 17, 21);

    private WebView web;
    private ProgressBar bar;
    private LinearLayout offline;
    private String startUrl = "about:blank";
    private String host = "";
    private boolean failed;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        readConfig();

        Window w = getWindow();
        w.setStatusBarColor(BG);
        w.setNavigationBarColor(BG);

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(BG);

        web = new WebView(this);
        web.setBackgroundColor(BG);
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setDatabaseEnabled(true);
        s.setLoadWithOverviewMode(true);
        s.setUseWideViewPort(true);
        s.setSupportZoom(false);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setMixedContentMode(WebSettings.MIXED_CONTENT_NEVER_ALLOW);
        s.setUserAgentString(s.getUserAgentString() + " RelayHubApp/1");
        CookieManager cm = CookieManager.getInstance();
        cm.setAcceptCookie(true);
        cm.setAcceptThirdPartyCookies(web, false);

        web.setWebViewClient(new Client());
        web.setWebChromeClient(new WebChromeClient() {
            @Override
            public void onProgressChanged(WebView v, int p) {
                bar.setProgress(p);
                bar.setVisibility(p < 100 ? View.VISIBLE : View.GONE);
            }
        });
        web.setDownloadListener(new android.webkit.DownloadListener() {
            @Override
            public void onDownloadStart(String url, String ua, String cd, String mime, long len) {
                openExternal(Uri.parse(url));
            }
        });
        root.addView(web, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        bar = new ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal);
        bar.setMax(100);
        root.addView(bar, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(3), Gravity.TOP));

        offline = buildOfflineView();
        offline.setVisibility(View.GONE);
        root.addView(offline, new FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));

        setContentView(root);

        if (saved != null) web.restoreState(saved);
        else web.loadUrl(startUrl);

        // reload automatically when the phone gets network back
        try {
            ConnectivityManager c = getSystemService(ConnectivityManager.class);
            c.registerDefaultNetworkCallback(new ConnectivityManager.NetworkCallback() {
                @Override
                public void onAvailable(Network n) {
                    runOnUiThread(new Runnable() {
                        @Override
                        public void run() {
                            if (failed) retry();
                        }
                    });
                }
            });
        } catch (Exception ignored) {
        }
    }

    private void readConfig() {
        try {
            InputStream in = getAssets().open("config.json");
            ByteArrayOutputStream b = new ByteArrayOutputStream();
            byte[] buf = new byte[4096];
            int n;
            while ((n = in.read(buf)) > 0) b.write(buf, 0, n);
            in.close();
            JSONObject o = new JSONObject(b.toString("UTF-8"));
            startUrl = o.getString("url");
            host = Uri.parse(startUrl).getHost();
        } catch (Exception e) {
            startUrl = "about:blank";
        }
    }

    private LinearLayout buildOfflineView() {
        LinearLayout l = new LinearLayout(this);
        l.setOrientation(LinearLayout.VERTICAL);
        l.setGravity(Gravity.CENTER);
        l.setBackgroundColor(BG);
        l.setPadding(dp(32), dp(32), dp(32), dp(32));
        TextView icon = new TextView(this);
        icon.setText("📡");
        icon.setTextSize(48);
        icon.setGravity(Gravity.CENTER);
        TextView msg = new TextView(this);
        msg.setText(offlineText());
        msg.setTextColor(Color.rgb(220, 224, 232));
        msg.setTextSize(16);
        msg.setGravity(Gravity.CENTER);
        msg.setPadding(0, dp(12), 0, dp(20));
        Button retry = new Button(this);
        retry.setText("⟳");
        retry.setTextSize(20);
        retry.setOnClickListener(new View.OnClickListener() {
            @Override
            public void onClick(View v) {
                retry();
            }
        });
        l.addView(icon);
        l.addView(msg);
        l.addView(retry, new LinearLayout.LayoutParams(dp(120), ViewGroup.LayoutParams.WRAP_CONTENT));
        return l;
    }

    private String offlineText() {
        String lang = Locale.getDefault().getLanguage();
        if ("hi".equals(lang) || "mr".equals(lang)) return "सर्वर से कनेक्ट नहीं हो पाया।\nइंटरनेट जाँचें और फिर से कोशिश करें।";
        if ("zh".equals(lang)) return "无法连接服务器。\n请检查网络后重试。";
        return "Can't reach the server.\nCheck your internet connection and try again.";
    }

    private void retry() {
        failed = false;
        offline.setVisibility(View.GONE);
        String cur = web.getUrl();
        if (cur == null || cur.startsWith("about:") || cur.startsWith("data:")) web.loadUrl(startUrl);
        else web.reload();
    }

    private void openExternal(Uri uri) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, uri));
        } catch (ActivityNotFoundException ignored) {
        }
    }

    private int dp(int v) {
        return (int) (v * getResources().getDisplayMetrics().density + 0.5f);
    }

    private class Client extends WebViewClient {
        @Override
        public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
            Uri u = r.getUrl();
            String scheme = u.getScheme() == null ? "" : u.getScheme();
            if ((scheme.equals("http") || scheme.equals("https")) && host.equalsIgnoreCase(u.getHost())) return false;
            openExternal(u); // other sites, tel:, mailto:, intent: …
            return true;
        }

        @Override
        public void onReceivedError(WebView v, WebResourceRequest r, WebResourceError e) {
            if (r.isForMainFrame()) {
                failed = true;
                offline.setVisibility(View.VISIBLE);
            }
        }

        @Override
        public void onPageFinished(WebView v, String url) {
            CookieManager.getInstance().flush();
        }
    }

    @Override
    public void onBackPressed() {
        if (web.canGoBack()) web.goBack();
        else super.onBackPressed();
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        web.saveState(out);
    }

    @Override
    protected void onPause() {
        super.onPause();
        CookieManager.getInstance().flush();
        web.onPause();
    }

    @Override
    protected void onStop() {
        // persist the login cookie to disk before Android may kill the process
        CookieManager.getInstance().flush();
        super.onStop();
    }

    @Override
    protected void onResume() {
        super.onResume();
        web.onResume();
    }

    @Override
    protected void onDestroy() {
        web.destroy();
        super.onDestroy();
    }
}
