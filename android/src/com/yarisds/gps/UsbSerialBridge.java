package com.yarisds.gps;

import android.hardware.usb.UsbConstants;
import android.hardware.usb.UsbDevice;
import android.hardware.usb.UsbDeviceConnection;
import android.hardware.usb.UsbEndpoint;
import android.hardware.usb.UsbInterface;
import android.hardware.usb.UsbManager;

/**
 * Minimal zero-dependency USB-Serial driver for ESP32 boards:
 * supports Silicon Labs CP210x (0x10C4), WCH CH340 (0x1A86), and CDC-ACM.
 */
public class UsbSerialBridge {
    public static final int VID_CP210X = 0x10C4;
    public static final int VID_CH340  = 0x1A86;
    public static final int VID_FTDI   = 0x0403;
    public static final int VID_ESP    = 0x303A;

    private UsbDevice device;
    private UsbDeviceConnection conn;
    private UsbInterface usbInterface;
    private UsbEndpoint epOut;
    private String chipLabel = "NINGUNO";

    public static boolean isSupported(UsbDevice dev) {
        if (dev == null) return false;
        int vid = dev.getVendorId();
        return vid == VID_CP210X || vid == VID_CH340 || vid == VID_FTDI || vid == VID_ESP;
    }

    public synchronized boolean isOpen() {
        return conn != null && epOut != null;
    }

    public synchronized String getChipLabel() {
        return chipLabel;
    }

    public synchronized boolean open(UsbManager mgr, UsbDevice dev, int baud) {
        close();
        if (mgr == null || dev == null || !mgr.hasPermission(dev)) return false;

        UsbDeviceConnection c = mgr.openDevice(dev);
        if (c == null) return false;

        // Find bulk OUT endpoint
        UsbInterface chosenIface = null;
        UsbEndpoint chosenOut = null;
        for (int i = 0; i < dev.getInterfaceCount(); i++) {
            UsbInterface iface = dev.getInterface(i);
            for (int e = 0; e < iface.getEndpointCount(); e++) {
                UsbEndpoint ep = iface.getEndpoint(e);
                if (ep.getType() == UsbConstants.USB_ENDPOINT_XFER_BULK &&
                    ep.getDirection() == UsbConstants.USB_DIR_OUT) {
                    chosenIface = iface;
                    chosenOut = ep;
                    break;
                }
            }
            if (chosenOut != null) break;
        }

        if (chosenIface == null || chosenOut == null || !c.claimInterface(chosenIface, true)) {
            c.close();
            return false;
        }

        int ifaceNum = chosenIface.getId();
        int vid = dev.getVendorId();
        if (vid == VID_CP210X) {
            initCp210x(c, ifaceNum, baud);
            chipLabel = "CP210x";
        } else if (vid == VID_CH340) {
            initCh340(c, baud);
            chipLabel = "CH340";
        } else {
            initCdcAcm(c, ifaceNum, baud);
            chipLabel = "USB-SER";
        }

        this.device = dev;
        this.conn = c;
        this.usbInterface = chosenIface;
        this.epOut = chosenOut;
        return true;
    }

    private void initCp210x(UsbDeviceConnection c, int iface, int baud) {
        // 1. IFC_ENABLE = 1
        c.controlTransfer(0x41, 0x00, 0x0001, iface, null, 0, 500);
        // 2. SET_LINE_CTL = 8N1 (0x0800)
        c.controlTransfer(0x41, 0x03, 0x0800, iface, null, 0, 500);
        // 3. SET_BAUDRATE (4-byte little-endian)
        byte[] b = new byte[] {
            (byte)(baud & 0xFF),
            (byte)((baud >> 8) & 0xFF),
            (byte)((baud >> 16) & 0xFF),
            (byte)((baud >> 24) & 0xFF)
        };
        c.controlTransfer(0x41, 0x1E, 0x0000, iface, b, 4, 500);
        // 4. Keep DTR=0, RTS=0 so ESP32 does not reset
        c.controlTransfer(0x41, 0x07, 0x0300, iface, null, 0, 500);
    }

    private void initCh340(UsbDeviceConnection c, int baud) {
        c.controlTransfer(0x40, 0xA1, 0x0000, 0x0000, null, 0, 500);
        // 115200 baud divisor for CH340: factor=0xCC03, idx=0x0000
        int factor = (baud == 115200) ? 0xCC03 : 0xB202;
        c.controlTransfer(0x40, 0x9A, 0x1312, factor, null, 0, 500);
        c.controlTransfer(0x40, 0x9A, 0x0F2C, 0x0008, null, 0, 500);
        // Keep DTR/RTS inactive
        c.controlTransfer(0x40, 0xA4, 0x00FF, 0x0000, null, 0, 500);
    }

    private void initCdcAcm(UsbDeviceConnection c, int iface, int baud) {
        byte[] lineCoding = new byte[] {
            (byte)(baud & 0xFF),
            (byte)((baud >> 8) & 0xFF),
            (byte)((baud >> 16) & 0xFF),
            (byte)((baud >> 24) & 0xFF),
            0, 0, 8
        };
        c.controlTransfer(0x21, 0x20, 0, iface, lineCoding, 7, 500);
    }

    public synchronized boolean writeLine(String line) {
        if (conn == null || epOut == null) return false;
        byte[] data = line.getBytes();
        int sent = conn.bulkTransfer(epOut, data, data.length, 300);
        if (sent < 0) {
            close();
            return false;
        }
        return sent == data.length;
    }

    public synchronized void close() {
        if (conn != null) {
            try {
                if (usbInterface != null) conn.releaseInterface(usbInterface);
            } catch (Exception ignored) {}
            try {
                conn.close();
            } catch (Exception ignored) {}
        }
        conn = null;
        usbInterface = null;
        epOut = null;
        device = null;
        chipLabel = "DESCONECTADO";
    }
}
