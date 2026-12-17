package com.yarisds.gps;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Color;
import android.graphics.Typeface;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.Gravity;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

public class MainActivity extends Activity {
    private TextView tvGps, tvUsb, tvStats;
    private Button btnUdp;
    private final Handler uiHandler = new Handler(Looper.getMainLooper());

    private final Runnable refreshUi = new Runnable() {
        @Override
        public void run() {
            if (tvGps != null) {
                tvGps.setText("GPS: " + GpsBridgeService.gpsStatus +
                    "\n" + GpsBridgeService.gpsDiag +
                    String.format(Locale.US, "\nRUMBO: %.0f deg   VEL: %.0f km/h",
                        GpsBridgeService.lastHeading, GpsBridgeService.lastSpeedKmh));
                tvGps.setTextColor(GpsBridgeService.gpsFix ? Color.rgb(52, 225, 110) : Color.rgb(250, 180, 45));
            }
            if (tvUsb != null) {
                tvUsb.setText("ESP32 USB: " + GpsBridgeService.usbStatus);
                boolean ok = GpsBridgeService.usbStatus.startsWith("CONECTADO");
                tvUsb.setTextColor(ok ? Color.rgb(52, 225, 110) : Color.rgb(40, 195, 245));
            }
            if (tvStats != null) {
                tvStats.setText("PAQUETES ENVIADOS: " + GpsBridgeService.packetsSent);
            }
            uiHandler.postDelayed(this, 500);
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        boolean launchedByUsb = getIntent() != null &&
            UsbManager.ACTION_USB_DEVICE_ATTACHED.equals(getIntent().getAction());

        buildUi();
        requestNeededPermissions();
        startBridgeService(true);

        // If auto-launched by USB attach when turning on the car, stay invisible in background
        if (launchedByUsb && hasLocationPermission()) {
            moveTaskToBack(true);
            finish();
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        startBridgeService(true);
        if (intent != null && UsbManager.ACTION_USB_DEVICE_ATTACHED.equals(intent.getAction()) && hasLocationPermission()) {
            moveTaskToBack(true);
            finish();
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        uiHandler.post(refreshUi);
    }

    @Override
    protected void onPause() {
        uiHandler.removeCallbacks(refreshUi);
        super.onPause();
    }

    private boolean hasLocationPermission() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) return true;
        return checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    private void requestNeededPermissions() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) return;
        List<String> req = new ArrayList<>();
        if (checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) != PackageManager.PERMISSION_GRANTED) {
            req.add(Manifest.permission.ACCESS_FINE_LOCATION);
        }
        if (checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) != PackageManager.PERMISSION_GRANTED) {
            req.add(Manifest.permission.ACCESS_COARSE_LOCATION);
        }
        if (Build.VERSION.SDK_INT >= 33 &&
            checkSelfPermission("android.permission.POST_NOTIFICATIONS") != PackageManager.PERMISSION_GRANTED) {
            req.add("android.permission.POST_NOTIFICATIONS");
        }
        if (!req.isEmpty()) {
            requestPermissions(req.toArray(new String[0]), 101);
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        startBridgeService(true);
    }

    private void startBridgeService(boolean requestUsb) {
        startBridgeService(requestUsb, false);
    }

    private void startBridgeService(boolean requestUsb, boolean sendTestGps) {
        Intent svc = new Intent(this, GpsBridgeService.class);
        svc.putExtra(GpsBridgeService.EXTRA_REQUEST_USB, requestUsb);
        svc.putExtra(GpsBridgeService.EXTRA_SEND_TEST_GPS, sendTestGps);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            startForegroundService(svc);
        } else {
            startService(svc);
        }
    }

    private void buildUi() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackgroundColor(Color.rgb(11, 14, 20));
        scroll.setFillViewport(true);

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setBackgroundColor(Color.rgb(11, 14, 20));
        root.setPadding(36, 28, 36, 28);
        root.setGravity(Gravity.CENTER_HORIZONTAL);

        TextView title = new TextView(this);
        title.setText("YARIS DS  //  GPS BRIDGE");
        title.setTextColor(Color.rgb(232, 168, 40));
        title.setTextSize(22);
        title.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        title.setPadding(0, 0, 0, 18);
        root.addView(title);

        tvGps = makeCardText("GPS: INICIANDO...");
        root.addView(tvGps);

        tvUsb = makeCardText("ESP32 USB: BUSCANDO...");
        root.addView(tvUsb);

        tvStats = makeCardText("PAQUETES ENVIADOS: 0");
        tvStats.setTextColor(Color.rgb(220, 230, 242));
        root.addView(tvStats);

        Button btnConnect = makeButton("CONECTAR USB ESP32 / PERMISOS", Color.rgb(232, 168, 40), Color.BLACK);
        btnConnect.setOnClickListener(v -> {
            requestNeededPermissions();
            startBridgeService(true);
        });
        root.addView(btnConnect);

        Button btnTest = makeButton("PROBAR GPS EN DS (VALENCIA)", Color.rgb(34, 92, 64), Color.WHITE);
        btnTest.setOnClickListener(v -> startBridgeService(false, true));
        root.addView(btnTest);

        btnUdp = makeButton("RESPALDO WIFI UDP: ACTIVO", Color.rgb(28, 36, 48), Color.WHITE);
        btnUdp.setOnClickListener(v -> {
            GpsBridgeService.udpFallbackEnabled = !GpsBridgeService.udpFallbackEnabled;
            btnUdp.setText(GpsBridgeService.udpFallbackEnabled
                ? "RESPALDO WIFI UDP: ACTIVO"
                : "RESPALDO WIFI UDP: OFF");
        });
        root.addView(btnUdp);

        TextView hint = new TextView(this);
        hint.setText("Puedes salir de esta pantalla: YarisGPS sigue corriendo en segundo plano y arranca solo al encender la radio.");
        hint.setTextColor(Color.rgb(138, 150, 168));
        hint.setTextSize(13);
        hint.setPadding(0, 14, 0, 0);
        hint.setGravity(Gravity.CENTER);
        root.addView(hint);

        scroll.addView(root);
        setContentView(scroll);
    }

    private TextView makeCardText(String text) {
        TextView tv = new TextView(this);
        tv.setText(text);
        tv.setTextColor(Color.WHITE);
        tv.setTextSize(16);
        tv.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        tv.setBackgroundColor(Color.rgb(20, 25, 34));
        tv.setPadding(24, 20, 24, 20);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.setMargins(0, 0, 0, 16);
        tv.setLayoutParams(lp);
        return tv;
    }

    private Button makeButton(String text, int bg, int fg) {
        Button b = new Button(this);
        b.setText(text);
        b.setBackgroundColor(bg);
        b.setTextColor(fg);
        b.setTypeface(Typeface.MONOSPACE, Typeface.BOLD);
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            LinearLayout.LayoutParams.MATCH_PARENT, LinearLayout.LayoutParams.WRAP_CONTENT);
        lp.setMargins(0, 8, 0, 12);
        b.setLayoutParams(lp);
        return b;
    }
}
