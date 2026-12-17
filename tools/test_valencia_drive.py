#!/usr/bin/env python3
"""
Realistic Valencia driving test over COM15 (5 Hz GPS):
Reads the exact road-snapped Valencia route from tools/valencia_map_preview.js,
simulates:
  1. City driving (Av. Bolivar Norte, ~35 km/h)
  2. Braking & 3-second stop at traffic light (0 km/h)
  3. Merging through Distribuidor Guaparo / Naguanagua (~50 km/h)
  4. Accelerating onto Autopista del Este (~105 km/h)
"""

import json
import math
import os
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
PREVIEW_JS = os.path.join(ROOT, "tools", "valencia_map_preview.js")

ORIGIN_LAT = 10.1900
ORIGIN_LON = -68.0000
M_PER_DEG_LAT = 110600.0
M_PER_DEG_LON = 111320.0 * math.cos(math.radians(ORIGIN_LAT))


def load_route():
    with open(PREVIEW_JS, "r", encoding="utf-8") as f:
        text = f.read()
    m = re.search(r"VALENCIA_DEMO_ROUTE\s*=\s*(\[.*?\]);", text)
    if not m:
        raise RuntimeError("Could not find VALENCIA_DEMO_ROUTE in valencia_map_preview.js")
    return json.loads(m.group(1))


def xy_to_latlon(x, y):
    lat = ORIGIN_LAT + (y / M_PER_DEG_LAT)
    lon = ORIGIN_LON + (x / M_PER_DEG_LON)
    return lat, lon


def main():
    route = load_route()
    # Build cumulative segment distances
    segs = []
    total = 0.0
    for i in range(len(route) - 1):
        x0, y0 = route[i]
        x1, y1 = route[i + 1]
        dx, dy = x1 - x0, y1 - y0
        L = math.hypot(dx, dy)
        if L > 0.1:
            hdg = math.degrees(math.atan2(dx, dy)) % 360.0
            segs.append((x0, y0, dx, dy, L, total, hdg))
            total += L

    # Generate ~26 seconds of 5 Hz GPS frames (130 frames)
    dt = 0.20  # 5 Hz
    dist = 0.0
    lines = []
    t = 0.0
    for step in range(130):
        # Realistic speed profile (km/h):
        # 0-4s: city cruise 40 km/h
        # 4-6s: braking to traffic light
        # 6-9s: stopped at red light (0 km/h)
        # 9-14s: accelerating through distribuidor 0 -> 65 km/h
        # 14-26s: merging onto Autopista del Este 65 -> 110 km/h
        if t < 4.0:
            spd_kmh = 40.0
        elif t < 6.0:
            spd_kmh = 40.0 * (1.0 - (t - 4.0) / 2.0)
        elif t < 9.0:
            spd_kmh = 0.0
        elif t < 14.0:
            spd_kmh = 65.0 * ((t - 9.0) / 5.0)
        else:
            spd_kmh = min(110.0, 65.0 + (t - 14.0) * 6.0)

        # Slightly scale speed x2.2 so we cover Av. Bolivar -> Distribuidor -> Autopista in 26s
        dist = (dist + (spd_kmh / 3.6) * dt * 2.2) % total
        seg = segs[0]
        for s in segs:
            if dist <= s[5] + s[4]:
                seg = s
                break
        f = (dist - seg[5]) / seg[4]
        x = seg[0] + seg[2] * f
        y = seg[1] + seg[3] * f
        lat, lon = xy_to_latlon(x, y)
        lines.append(f"GPS,{lat:.6f},{lon:.6f},{seg[6]:.1f}")
        t += dt

    # Stream via PowerShell SerialPort (no pyserial dependency needed)
    ps = r"""
$p = New-Object System.IO.Ports.SerialPort COM15,115200,None,8,one
$p.DtrEnable = $false; $p.RtsEnable = $false
$p.Open()
try {
    $lines = [Console]::In.ReadToEnd().Split("`n")
    $n = 0
    foreach ($ln in $lines) {
        $s = $ln.Trim()
        if ($s.Length -gt 0) {
            $p.WriteLine($s)
            $n++
            Start-Sleep -Milliseconds 200
        }
    }
    Write-Output "Enviados $n frames GPS (5 Hz) por calles reales de Valencia."
} finally {
    $p.Close()
}
"""
    proc = subprocess.run(
        ["powershell", "-NoProfile", "-Command", ps],
        input="\n".join(lines),
        text=True,
    )
    sys.exit(proc.returncode)


if __name__ == "__main__":
    main()
