package com.laserturret.radar;

import android.app.Activity;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.view.View;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.Button;
import android.widget.EditText;
import android.widget.TextView;

public class MainActivity extends Activity {
    private static final String PREFS = "lazer_radar_prefs";
    private static final String KEY_HOST = "host";

    private WebView webView;
    private View connectRow;
    private TextView changeIpButton;
    private EditText ipInput;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setContentView(R.layout.activity_main);

        webView = findViewById(R.id.webView);
        connectRow = findViewById(R.id.connectRow);
        changeIpButton = findViewById(R.id.changeIpButton);
        ipInput = findViewById(R.id.ipInput);
        Button connectButton = findViewById(R.id.connectButton);

        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        String savedHost = prefs.getString(KEY_HOST, "192.168.1.100");
        ipInput.setText(savedHost);

        WebSettings settings = webView.getSettings();
        settings.setJavaScriptEnabled(true);
        settings.setDomStorageEnabled(true);
        webView.setWebViewClient(new WebViewClient());

        connectButton.setOnClickListener(v -> connect());
        changeIpButton.setOnClickListener(v -> showConnectRow());
    }

    private void connect() {
        String host = ipInput.getText().toString().trim();
        if (host.isEmpty()) return;

        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        prefs.edit().putString(KEY_HOST, host).apply();

        String url = host.startsWith("http") ? host : "http://" + host + "/";
        webView.loadUrl(url);

        connectRow.setVisibility(View.GONE);
        webView.setVisibility(View.VISIBLE);
        changeIpButton.setVisibility(View.VISIBLE);
    }

    private void showConnectRow() {
        webView.setVisibility(View.GONE);
        changeIpButton.setVisibility(View.GONE);
        connectRow.setVisibility(View.VISIBLE);
    }

    @Override
    public void onBackPressed() {
        if (webView.getVisibility() == View.VISIBLE && webView.canGoBack()) {
            webView.goBack();
        } else if (webView.getVisibility() == View.VISIBLE) {
            showConnectRow();
        } else {
            super.onBackPressed();
        }
    }
}
