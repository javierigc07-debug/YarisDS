package com.yarisds.gps;

import android.Manifest;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.PackageManager;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbManager;
import android.location.GnssStatus;
import android.location.Location;
import android.location.LocationListener;
import android.location.LocationManager;
import android.location.OnNmeaMessageListener;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;

import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public class GpsBridgeService extends Service implements LocationListener {
    public static final String ACTION_USB_PERMISSION = "com.yarisds.gps.USB_PERMISSION";
    public static final String EXTRA_REQUEST_USB = "request_usb";
    public static final String EXTRA_SEND_TEST_GPS = "send_test_gps";
    private static final String CHANNEL_ID = "yaris_gps_bridge";

    // Live shared status read by MainActivity
    public static volatile boolean running = false;
    public static volatile boolean gpsFix = false;
    public static volatile double lastLat = 0.0;
    public static volatile double lastLon = 0.0;
    public static volatile float lastHeading = 0.0f;
    public static volatile float lastSpeedKmh = 0.0f;
    public static volatile long packetsSent = 0;
    public static volatile boolean udpFallbackEnabled = true;
    public static volatile String usbStatus = "BUSCANDO ESP32...";
    public static volatile String gpsStatus = "ESPERANDO GPS...";
    public static volatile String gpsDiag = "SAT: --/-- | NMEA: 0 | PROV: --";
    public static volatile String lastProvider = "--";
    public static volatile int satVisible = 0;
    public static volatile int satUsed = 0;
    public static volatile long nmeaCount = 0;

    private LocationManager locMgr;
    private UsbManager usbMgr;
    private final UsbSerialBridge usb = new UsbSerialBridge();
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final ExecutorService ioExec = Executors.newSingleThreadExecutor();
    private DatagramSocket udpSock;
    private InetAddress espAddr;
    private Location prevLoc;
    private boolean locStarted = false;
    private long lastRealGpsMs = 0;
    private int testStep = 0;
    private Object gnssCallbackObj = null;
    private Object nmeaListenerObj = null;
    private boolean agpsRequested = false;

    private final Runnable periodicTask = new Runnable() {
        @Override
        public void run() {
            ensureLocationListening();
            ensureUsbConnected(false);
            if (gpsFix) {
                sendCurrentGps();
            }
            handler.postDelayed(this, 1000);
        }
    };

    private final BroadcastReceiver usbReceiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context context, Intent intent) {
            if (intent == null) return;
            String act = intent.getAction();
            if (ACTION_USB_PERMISSION.equals(act)) {
                UsbDevice dev = intent.getParcelableExtra(UsbManager.EXTRA_DEVICE);
                if (intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false) && dev != null) {
                    connectDevice(dev);
                } else {
                    usbStatus = "PERMISO USB DENEGADO";
                }
            } else if (UsbManager.ACTION_USB_DEVICE_ATTACHED.equals(act)) {
                ensureUsbConnected(true);
            } else if (UsbManager.ACTION_USB_DEVICE_DETACHED.equals(act)) {
                usb.close();
                usbStatus = "USB DESCONECTADO";
            }
        }
    };

    @Override
    public void onCreate() {
        super.onCreate();
        running = true;
        locMgr = (LocationManager) getSystemService(Context.LOCATION_SERVICE);
        usbMgr = (UsbManager) getSystemService(Context.USB_SERVICE);

        startAsForeground();

        IntentFilter f = new IntentFilter();
        f.addAction(ACTION_USB_PERMISSION);
        f.addAction(UsbManager.ACTION_USB_DEVICE_ATTACHED);
        f.addAction(UsbManager.ACTION_USB_DEVICE_DETACHED);
        if (Build.VERSION.SDK_INT >= 33) {
            registerReceiver(usbReceiver, f, Context.RECEIVER_EXPORTED);
        } else {
            registerReceiver(usbReceiver, f);
        }

        ioExec.execute(() -> {
            try {
                udpSock = new DatagramSocket();
                espAddr = InetAddress.getByName("192.168.4.1");
            } catch (Exception ignored) {}
        });

        ensureLocationListening();
        ensureUsbConnected(false);
        handler.postDelayed(periodicTask, 1000);
    }

    @Override
    public int onStartCommand(Intent intent, int flags, int startId) {
        ensureLocationListening();
        boolean askUsb = intent != null && intent.getBooleanExtra(EXTRA_REQUEST_USB, false);
        ensureUsbConnected(askUsb);
        if (intent != null && intent.getBooleanExtra(EXTRA_SEND_TEST_GPS, false)) {
            sendTestGpsPacket();
        }
        return START_STICKY;
    }

    private void sendTestGpsPacket() {
        // Valencia Centro test point, stepping north-east slightly on each tap
        lastLat = 10.180600 + (testStep * 0.000400);
        lastLon = -68.003900 + (testStep * 0.000250);
        lastHeading = (testStep * 30.0f) % 360.0f;
        lastSpeedKmh = 35.0f;
        testStep = (testStep + 1) % 12;
        gpsFix = true;
        lastProvider = "TEST";
        gpsStatus = String.format(Locale.US, "TEST OK (%.5f, %.5f)", lastLat, lastLon);
        updateDiagText();
        sendCurrentGps();
    }

    private void startAsForeground() {
        NotificationManager nm = (NotificationManager) getSystemService(Context.NOTIFICATION_SERVICE);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O && nm != null) {
            NotificationChannel ch = new NotificationChannel(
                CHANNEL_ID, "YarisDS GPS Bridge", NotificationManager.IMPORTANCE_LOW
            );
            nm.createNotificationChannel(ch);
        }

        Intent openIntent = new Intent(this, MainActivity.class);
        int piFlags = PendingIntent.FLAG_UPDATE_CURRENT |
            (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M ? PendingIntent.FLAG_IMMUTABLE : 0);
        PendingIntent pi = PendingIntent.getActivity(this, 0, openIntent, piFlags);

        Notification.Builder nb = (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O)
            ? new Notification.Builder(this, CHANNEL_ID)
            : new Notification.Builder(this);

        Notification notif = nb
            .setContentTitle("YarisGPS activo")
            .setContentText("Enviando GPS al ESP32 de YarisDS")
            .setSmallIcon(android.R.drawable.ic_menu_mylocation)
            .setContentIntent(pi)
            .setOngoing(true)
            .build();

        startForeground(1, notif);
    }

    private boolean hasLocationPermission() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.M) return true;
        return checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION) == PackageManager.PERMISSION_GRANTED
            || checkSelfPermission(Manifest.permission.ACCESS_COARSE_LOCATION) == PackageManager.PERMISSION_GRANTED;
    }

    private void updateDiagText() {
        String provs = "--";
        if (locMgr != null) {
            try {
                List<String> enabled = locMgr.getProviders(true);
                if (enabled != null && !enabled.isEmpty()) {
                    StringBuilder sb = new StringBuilder();
                    for (int i = 0; i < enabled.size(); i++) {
                        if (i > 0) sb.append(",");
                        sb.append(enabled.get(i));
                    }
                    provs = sb.toString();
                } else {
                    provs = "NINGUNO";
                }
            } catch (Exception ignored) {}
        }
        gpsDiag = String.format(Locale.US, "SAT: %d/%d | NMEA: %d | SRC: %s\nAPI: %d | PROV: %s",
                satUsed, satVisible, nmeaCount, lastProvider, Build.VERSION.SDK_INT, provs);
    }

    private static double parseNmeaCoord(String raw, String hemi) {
        if (raw == null || raw.isEmpty() || hemi == null || hemi.isEmpty()) return Double.NaN;
        try {
            double v = Double.parseDouble(raw);
            int deg = (int) (v / 100.0);
            double min = v - (deg * 100.0);
            double dec = deg + (min / 60.0);
            if ("S".equalsIgnoreCase(hemi) || "W".equalsIgnoreCase(hemi)) dec = -dec;
            return dec;
        } catch (Exception e) {
            return Double.NaN;
        }
    }

    private void handleNmeaMessage(String msg) {
        if (msg == null || msg.isEmpty()) return;
        nmeaCount++;
        try {
            int star = msg.indexOf('*');
            String body = (star > 0) ? msg.substring(0, star) : msg.trim();
            String[] p = body.split(",");
            if (p.length < 4) return;
            String tag = p[0];

            if ((tag.endsWith("GSV")) && p.length >= 4 && !p[3].isEmpty()) {
                int vis = Integer.parseInt(p[3]);
                if (vis > satVisible) satVisible = vis;
            } else if ((tag.endsWith("GGA")) && p.length >= 8) {
                int fixQ = p[6].isEmpty() ? 0 : Integer.parseInt(p[6]);
                if (!p[7].isEmpty()) {
                    int used = Integer.parseInt(p[7]);
                    if (used > 0) satUsed = used;
                }
                if (fixQ > 0) {
                    double lat = parseNmeaCoord(p[2], p[3]);
                    double lon = parseNmeaCoord(p[4], p[5]);
                    if (!Double.isNaN(lat) && !Double.isNaN(lon) && (lat != 0.0 || lon != 0.0)) {
                        applyNmeaFix(lat, lon, -1f, -1f);
                    }
                }
            } else if ((tag.endsWith("RMC")) && p.length >= 9) {
                if ("A".equalsIgnoreCase(p[2])) {
                    double lat = parseNmeaCoord(p[3], p[4]);
                    double lon = parseNmeaCoord(p[5], p[6]);
                    float spd = -1f;
                    float hdg = -1f;
                    if (!p[7].isEmpty()) spd = Float.parseFloat(p[7]) * 1.852f;
                    if (!p[8].isEmpty()) hdg = Float.parseFloat(p[8]);
                    if (!Double.isNaN(lat) && !Double.isNaN(lon) && (lat != 0.0 || lon != 0.0)) {
                        applyNmeaFix(lat, lon, spd, hdg);
                    }
                }
            }
        } catch (Exception ignored) {}
        if ((nmeaCount % 5) == 1) updateDiagText();
    }

    private void applyNmeaFix(double lat, double lon, float spdKmh, float hdg) {
        long now = System.currentTimeMillis();
        // Only use direct NMEA fix if LocationManager GPS hasn't delivered in the last 3s
        if (now - lastRealGpsMs < 3000L) return;
        Location fake = new Location("nmea");
        fake.setLatitude(lat);
        fake.setLongitude(lon);
        if (spdKmh >= 0f) fake.setSpeed(spdKmh / 3.6f);
        if (hdg >= 0f) fake.setBearing(hdg);
        onLocationChanged(fake);
    }

    private void registerNmeaListener() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N || locMgr == null || nmeaListenerObj != null) return;
        try {
            OnNmeaMessageListener nl = new OnNmeaMessageListener() {
                @Override
                public void onNmeaMessage(String message, long timestamp) {
                    handleNmeaMessage(message);
                }
            };
            locMgr.addNmeaListener(nl, handler);
            nmeaListenerObj = nl;
        } catch (SecurityException ignored) {
        } catch (Exception ignored) {}
    }

    private void requestAgpsKick() {
        if (agpsRequested || locMgr == null) return;
        agpsRequested = true;
        try {
            Bundle extras = new Bundle();
            locMgr.sendExtraCommand(LocationManager.GPS_PROVIDER, "force_xtra_injection", extras);
            locMgr.sendExtraCommand(LocationManager.GPS_PROVIDER, "force_time_injection", extras);
        } catch (Exception ignored) {}
    }

    private void registerGnssCallback() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.N || locMgr == null || gnssCallbackObj != null) return;
        try {
            GnssStatus.Callback cb = new GnssStatus.Callback() {
                @Override
                public void onSatelliteStatusChanged(GnssStatus status) {
                    if (status == null) return;
                    int total = status.getSatelliteCount();
                    int used = 0;
                    for (int i = 0; i < total; i++) {
                        if (status.usedInFix(i)) used++;
                    }
                    satVisible = total;
                    satUsed = used;
                    updateDiagText();
                }
            };
            locMgr.registerGnssStatusCallback(cb, handler);
            gnssCallbackObj = cb;
        } catch (SecurityException ignored) {
        } catch (Exception ignored) {}
    }

    private void ensureLocationListening() {
        if (locMgr == null) return;
        updateDiagText();
        if (locStarted) return;
        if (!hasLocationPermission()) {
            gpsStatus = "FALTA PERMISO GPS";
            return;
        }
        try {
            List<String> candidates = new ArrayList<>();
            candidates.add(LocationManager.GPS_PROVIDER);
            candidates.add("fused");
            candidates.add(LocationManager.NETWORK_PROVIDER);
            candidates.add(LocationManager.PASSIVE_PROVIDER);

            List<String> allProviders = locMgr.getAllProviders();
            int subscribed = 0;
            Location bestLast = null;

            for (String p : candidates) {
                if (allProviders == null || !allProviders.contains(p)) continue;
                boolean enabled = false;
                try {
                    enabled = locMgr.isProviderEnabled(p);
                } catch (Exception ignored) {}
                if (!enabled && !LocationManager.PASSIVE_PROVIDER.equals(p)) continue;

                try {
                    long minTime = LocationManager.GPS_PROVIDER.equals(p) ? 400L : 1000L;
                    locMgr.requestLocationUpdates(p, minTime, 0f, this, Looper.getMainLooper());
                    subscribed++;
                } catch (Exception ignored) {}

                try {
                    Location last = locMgr.getLastKnownLocation(p);
                    if (last != null) {
                        if (bestLast == null || last.getTime() > bestLast.getTime()) {
                            bestLast = last;
                        }
                    }
                } catch (Exception ignored) {}
            }

            registerGnssCallback();
            registerNmeaListener();
            requestAgpsKick();

            if (bestLast != null && !gpsFix) {
                onLocationChanged(bestLast);
            }

            if (subscribed > 0) {
                locStarted = true;
                if (!gpsFix) gpsStatus = "BUSCANDO SATELITES...";
            } else {
                gpsStatus = "UBICACION APAGADA EN AJUSTES";
            }
            updateDiagText();
        } catch (SecurityException se) {
            gpsStatus = "SIN PERMISO GPS";
        } catch (Exception ex) {
            gpsStatus = "ERR GPS: " + ex.getMessage();
        }
    }

    private void ensureUsbConnected(boolean requestPermission) {
        if (usb.isOpen()) return;
        if (usbMgr == null) {
            usbStatus = "SIN USB HOST";
            return;
        }
        Map<String, UsbDevice> list = usbMgr.getDeviceList();
        UsbDevice found = null;
        for (UsbDevice d : list.values()) {
            if (UsbSerialBridge.isSupported(d)) {
                found = d;
                break;
            }
        }
        if (found == null) {
            usbStatus = "ESP32 NO DETECTADO";
            return;
        }
        if (usbMgr.hasPermission(found)) {
            connectDevice(found);
        } else if (requestPermission) {
            usbStatus = "PIDIENDO PERMISO USB...";
            int flags = (Build.VERSION.SDK_INT >= 31) ? PendingIntent.FLAG_MUTABLE : 0;
            PendingIntent pi = PendingIntent.getBroadcast(this, 0, new Intent(ACTION_USB_PERMISSION), flags);
            usbMgr.requestPermission(found, pi);
        } else {
            usbStatus = "FALTA PERMISO USB (ABRIR APP)";
        }
    }

    private void connectDevice(UsbDevice dev) {
        ioExec.execute(() -> {
            boolean ok = usb.open(usbMgr, dev, 115200);
            if (ok) {
                usbStatus = "CONECTADO (" + usb.getChipLabel() + ")";
            } else {
                usbStatus = "ERROR ABRIR USB";
            }
        });
    }

    @Override
    public void onLocationChanged(Location loc) {
        if (loc == null) return;
        String prov = loc.getProvider() != null ? loc.getProvider() : "gps";
        long now = System.currentTimeMillis();

        // Keep real GPS priority over coarser network fixes when GPS is fresh
        if (LocationManager.GPS_PROVIDER.equals(prov)) {
            lastRealGpsMs = now;
        } else if (now - lastRealGpsMs < 8000L) {
            return;
        }

        lastLat = loc.getLatitude();
        lastLon = loc.getLongitude();
        lastSpeedKmh = loc.hasSpeed() ? (loc.getSpeed() * 3.6f) : 0.0f;

        if (loc.hasBearing() && loc.getBearing() != 0.0f) {
            lastHeading = loc.getBearing();
        } else if (prevLoc != null && prevLoc.distanceTo(loc) >= 3.0f) {
            float b = prevLoc.bearingTo(loc);
            if (b < 0.0f) b += 360.0f;
            lastHeading = b;
        }
        prevLoc = loc;
        gpsFix = true;
        lastProvider = prov.toUpperCase(Locale.US);
        gpsStatus = String.format(Locale.US, "GPS OK [%s] (%.5f, %.5f)", lastProvider, lastLat, lastLon);
        updateDiagText();
        sendCurrentGps();
    }

    private void sendCurrentGps() {
        final String line = String.format(Locale.US, "GPS,%.6f,%.6f,%.1f\n",
                lastLat, lastLon, lastHeading);
        ioExec.execute(() -> {
            boolean sentAny = false;
            if (usb.isOpen()) {
                if (usb.writeLine(line)) {
                    sentAny = true;
                } else {
                    usbStatus = "USB DESCONECTADO";
                }
            }
            if (udpFallbackEnabled && udpSock != null && espAddr != null) {
                try {
                    byte[] data = line.getBytes();
                    udpSock.send(new DatagramPacket(data, data.length, espAddr, 4210));
                    sentAny = true;
                } catch (Exception ignored) {}
            }
            if (sentAny) {
                packetsSent++;
            }
        });
    }

    @Override public void onStatusChanged(String provider, int status, Bundle extras) {}
    @Override public void onProviderEnabled(String provider) {
        locStarted = false;
        ensureLocationListening();
    }
    @Override public void onProviderDisabled(String provider) {
        updateDiagText();
    }

    @Override
    public void onDestroy() {
        running = false;
        handler.removeCallbacks(periodicTask);
        try { unregisterReceiver(usbReceiver); } catch (Exception ignored) {}
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && locMgr != null && gnssCallbackObj != null) {
                locMgr.unregisterGnssStatusCallback((GnssStatus.Callback) gnssCallbackObj);
                gnssCallbackObj = null;
            }
        } catch (Exception ignored) {}
        try {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N && locMgr != null && nmeaListenerObj != null) {
                locMgr.removeNmeaListener((OnNmeaMessageListener) nmeaListenerObj);
                nmeaListenerObj = null;
            }
        } catch (Exception ignored) {}
        try { if (locMgr != null) locMgr.removeUpdates(this); } catch (Exception ignored) {}
        usb.close();
        try { if (udpSock != null) udpSock.close(); } catch (Exception ignored) {}
        ioExec.shutdownNow();
        super.onDestroy();
    }

    @Override
    public IBinder onBind(Intent intent) {
        return null;
    }
}
