#!/usr/bin/env python3
"""
Downloads real road network for Gran Valencia, Venezuela (Valencia, San Diego,
Naguanagua, Tocuyito, Los Guayos, Zona Industrial, Flor Amarillo, Barbula)
from the official OpenStreetMap 0.6 API, builds a real road-following demo
route via Dijkstra on the road graph, simplifies polylines, and exports:
  1. nds/source/valencia_map.h       (compact C header for Nintendo DS Lite)
  2. tools/valencia_map_preview.js   (JS data for preview.html)
"""

import heapq
import json
import math
import os
import sys
import urllib.request
import xml.etree.ElementTree as ET
from concurrent.futures import ThreadPoolExecutor

# Gran Valencia origin (central Valencia)
ORIGIN_LAT = 10.1900
ORIGIN_LON = -68.0000
METERS_PER_DEG_LAT = 110600.0
METERS_PER_DEG_LON = 111320.0 * math.cos(math.radians(ORIGIN_LAT))

# 13 tiles covering Valencia, San Diego, Naguanagua, Tocuyito, Los Guayos,
# Flor Amarillo, Zona Industrial, Barbula / UC
TILES = [
    # South row (Tocuyito, Valencia Sur, Zona Ind. Sur, Flor Amarillo, Los Guayos)
    (-68.095, 10.095, -68.045, 10.145),
    (-68.045, 10.095, -67.995, 10.145),
    (-67.995, 10.095, -67.945, 10.145),
    (-67.945, 10.095, -67.905, 10.145),
    # Middle row (Tocuyito Norte, Centro, Prebo, Camoruco, San Blas, Big Low, San Diego Sur, Los Guayos Norte)
    (-68.095, 10.145, -68.045, 10.195),
    (-68.045, 10.145, -67.995, 10.195),
    (-67.995, 10.145, -67.945, 10.195),
    (-67.945, 10.145, -67.905, 10.195),
    # North row (Guaparo, Naguanagua, El Trigal, La Trigalena, Manongo, San Diego)
    (-68.045, 10.195, -67.995, 10.245),
    (-67.995, 10.195, -67.945, 10.245),
    (-67.945, 10.195, -67.910, 10.245),
    # Far North row (Barbula / UC, San Diego Norte / La Esmeralda / El Remanso)
    (-68.045, 10.245, -67.995, 10.285),
    (-67.995, 10.245, -67.945, 10.285),
]

ROAD_CLASS = {
    "motorway": 0,
    "motorway_link": 0,
    "trunk": 0,
    "trunk_link": 0,
    "primary": 1,
    "primary_link": 1,
    "secondary": 2,
    "secondary_link": 2,
    "tertiary": 2,
    "tertiary_link": 2,
    "residential": 3,
    "unclassified": 3,
}

SIMPLIFY_TOL = {
    0: 4.5,
    1: 5.5,
    2: 7.0,
    3: 10.0,
}


def latlon_to_xy(lat, lon):
    x = int(round((lon - ORIGIN_LON) * METERS_PER_DEG_LON))
    y = int(round((lat - ORIGIN_LAT) * METERS_PER_DEG_LAT))
    return (max(-32000, min(32000, x)), max(-32000, min(32000, y)))


def point_line_dist(pt, a, b):
    dx = b[0] - a[0]
    dy = b[1] - a[1]
    if dx == 0 and dy == 0:
        return math.hypot(pt[0] - a[0], pt[1] - a[1])
    t = max(0.0, min(1.0, ((pt[0] - a[0]) * dx + (pt[1] - a[1]) * dy) / (dx * dx + dy * dy)))
    px = a[0] + t * dx
    py = a[1] + t * dy
    return math.hypot(pt[0] - px, pt[1] - py)


def simplify_rdp(pts, tol):
    if len(pts) <= 2:
        return pts
    max_d = -1.0
    idx = 0
    for i in range(1, len(pts) - 1):
        d = point_line_dist(pts[i], pts[0], pts[-1])
        if d > max_d:
            max_d = d
            idx = i
    if max_d > tol:
        left = simplify_rdp(pts[: idx + 1], tol)
        right = simplify_rdp(pts[idx:], tol)
        return left[:-1] + right
    return [pts[0], pts[-1]]


def download_one_tile(args):
    idx, (w, s, e, n), cache_dir, refresh = args
    tile_path = os.path.join(cache_dir, f"gran_valencia_{idx:02d}.osm")
    if os.path.exists(tile_path) and not refresh:
        with open(tile_path, "rb") as f:
            return idx, f.read()
    url = f"https://api.openstreetmap.org/api/0.6/map?bbox={w},{s},{e},{n}"
    req = urllib.request.Request(url, headers={"User-Agent": "YarisDS-MapBuilder/1.1"})
    with urllib.request.urlopen(req, timeout=35) as resp:
        raw = resp.read()
    with open(tile_path, "wb") as f:
        f.write(raw)
    print(f"  Tile {idx+1:2d}/{len(TILES)} downloaded ({len(raw)/1024:.0f} KB)", flush=True)
    return idx, raw


def fetch_tiles(cache_dir, refresh=False):
    os.makedirs(cache_dir, exist_ok=True)
    nodes = {}
    ways = {}

    tasks = [(i, TILES[i], cache_dir, refresh) for i in range(len(TILES))]
    print(f"Fetching {len(TILES)} OSM tiles for Gran Valencia...", flush=True)
    with ThreadPoolExecutor(max_workers=2) as pool:
        results = list(pool.map(download_one_tile, tasks))

    for idx, raw in sorted(results, key=lambda r: r[0]):
        root = ET.fromstring(raw)
        for el in root:
            if el.tag == "node":
                nid = el.attrib["id"]
                nodes[nid] = latlon_to_xy(float(el.attrib["lat"]), float(el.attrib["lon"]))
            elif el.tag == "way":
                wid = el.attrib["id"]
                if wid in ways:
                    continue
                hw = None
                name = ""
                nids = []
                for child in el:
                    if child.tag == "nd":
                        nids.append(child.attrib["ref"])
                    elif child.tag == "tag":
                        k = child.attrib.get("k")
                        if k == "highway":
                            hw = child.attrib.get("v")
                        elif k == "name":
                            name = child.attrib.get("v", "")
                if hw in ROAD_CLASS and len(nids) >= 2:
                    ways[wid] = (ROAD_CLASS[hw], name, nids)

    return nodes, ways


def build_road_demo_route(nodes, ways):
    """Build a realistic loop that follows actual OSM road geometry via Dijkstra."""
    adj = {}
    # Prefer major roads (class 0..2) so the demo drives on real avenues & highways
    for wid, (cls, name, nids) in ways.items():
        if cls > 2:
            continue
        weight_mul = 1.0 if cls == 0 else (1.15 if cls == 1 else 1.6)
        for a, b in zip(nids, nids[1:]):
            if a in nodes and b in nodes:
                pa, pb = nodes[a], nodes[b]
                d = math.hypot(pb[0] - pa[0], pb[1] - pa[1]) * weight_mul
                adj.setdefault(a, []).append((b, d))
                adj.setdefault(b, []).append((a, d))

    if not adj:
        return [(0, 0), (0, 1000)]

    graph_nodes = list(adj.keys())

    def nearest_node(lat, lon):
        tx, ty = latlon_to_xy(lat, lon)
        best_id, best_d = None, 1e18
        for nid in graph_nodes:
            nx, ny = nodes[nid]
            d = (nx - tx) ** 2 + (ny - ty) ** 2
            if d < best_d:
                best_d = d
                best_id = nid
        return best_id

    def shortest_path(src, dst):
        pq = [(0.0, src)]
        dist = {src: 0.0}
        prev = {}
        while pq:
            cd, u = heapq.heappop(pq)
            if u == dst:
                break
            if cd > dist.get(u, 1e18):
                continue
            for v, w in adj.get(u, ()):
                nd = cd + w
                if nd < dist.get(v, 1e18):
                    dist[v] = nd
                    prev[v] = u
                    heapq.heappush(pq, (nd, v))
        if dst not in prev and src != dst:
            return [nodes[src], nodes[dst]]
        path = []
        cur = dst
        while cur != src:
            path.append(nodes[cur])
            cur = prev[cur]
        path.append(nodes[src])
        path.reverse()
        return path

    # Real Valencia loop: Av. Bolivar Norte -> Guaparo -> Manongo/Sambil -> Autopista del Este -> Av. Cedeno -> Av. Bolivar
    targets = [
        (10.1815, -68.0040),  # Av. Bolivar Norte (Camoruco)
        (10.2070, -68.0068),  # Av. Bolivar Norte (Guaparo)
        (10.2225, -67.9970),  # Autopista del Este (Manongo / Sambil)
        (10.2010, -67.9918),  # Autopista del Este (El Trigal)
        (10.1825, -67.9985),  # Av. Cedeno / Paseo Cabriales
    ]
    snapped = [nearest_node(lat, lon) for lat, lon in targets]
    full_pts = []
    for i in range(len(snapped)):
        a = snapped[i]
        b = snapped[(i + 1) % len(snapped)]
        seg = shortest_path(a, b)
        if full_pts and seg and full_pts[-1] == seg[0]:
            full_pts.extend(seg[1:])
        else:
            full_pts.extend(seg)

    # Simplify slightly so it's smooth and compact (~150-250 pts)
    full_pts = simplify_rdp(full_pts, 6.0)
    print(f"Built road-snapped Valencia demo loop: {len(full_pts)} points")
    return full_pts


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    cache_dir = os.path.join(root, "tools", "osm_cache")
    refresh = "--refresh" in sys.argv

    nodes, ways = fetch_tiles(cache_dir, refresh=refresh)
    print(f"Total unique nodes: {len(nodes)}, road ways: {len(ways)}")

    demo_route = build_road_demo_route(nodes, ways)

    polylines = []
    for wid, (cls, name, nids) in ways.items():
        pts = [nodes[nid] for nid in nids if nid in nodes]
        if len(pts) < 2:
            continue
        pts = simplify_rdp(pts, SIMPLIFY_TOL[cls])
        clean = [pts[0]]
        for p in pts[1:]:
            if p != clean[-1]:
                clean.append(p)
        if len(clean) >= 2:
            polylines.append((cls, clean, name))

    # Draw residential underneath, then secondary, primary, highway on top
    polylines.sort(key=lambda r: -r[0])

    total_pts = sum(len(p[1]) for p in polylines)
    print(f"Simplified: {len(polylines)} polylines, {total_pts} points")

    # Export JS for preview.html
    js_roads = []
    for cls, pts, _ in polylines:
        arr = [cls]
        for x, y in pts:
            arr.append(x)
            arr.append(y)
        js_roads.append(arr)

    preview_js_path = os.path.join(root, "tools", "valencia_map_preview.js")
    with open(preview_js_path, "w", encoding="utf-8") as f:
        f.write("// Auto-generated from OpenStreetMap — Gran Valencia, Venezuela\n")
        f.write(f"const VALENCIA_ORIGIN = {{ lat: {ORIGIN_LAT}, lon: {ORIGIN_LON} }};\n")
        f.write("const VALENCIA_DEMO_ROUTE = " + json.dumps(demo_route, separators=(",", ":")) + ";\n")
        f.write("const VALENCIA_ROADS = " + json.dumps(js_roads, separators=(",", ":")) + ";\n")
    print(f"Wrote {preview_js_path} ({os.path.getsize(preview_js_path)/1024:.1f} KB)")

    # Export compact C header for NDS
    nds_h_path = os.path.join(root, "nds", "source", "valencia_map.h")
    pts_flat = []
    roads_meta = []
    for cls, pts, _ in polylines:
        i = 0
        while i < len(pts) - 1:
            chunk = pts[i : i + 32]
            if len(chunk) < 2:
                break
            start = len(pts_flat)
            xs = [p[0] for p in chunk]
            ys = [p[1] for p in chunk]
            roads_meta.append((cls, start, len(chunk), min(xs), min(ys), max(xs), max(ys)))
            pts_flat.extend(chunk)
            i += 31

    # Build 16x16 spatial grid over [-12000..+12000]m so NDS only checks ~3x3 cells (~400 roads) instead of 13,423!
    GRID_N = 16
    GRID_MIN = -12000
    GRID_MAX = 12000
    GRID_CELL = (GRID_MAX - GRID_MIN) // GRID_N  # 1500m per cell

    def cell_idx(v):
        c = (v - GRID_MIN) // GRID_CELL
        return max(0, min(GRID_N - 1, c))

    cells = [[] for _ in range(GRID_N * GRID_N)]
    for ridx, (cls, start, cnt, minx, miny, maxx, maxy) in enumerate(roads_meta):
        cx0, cx1 = cell_idx(minx), cell_idx(maxx)
        cy0, cy1 = cell_idx(miny), cell_idx(maxy)
        for cy in range(cy0, cy1 + 1):
            for cx in range(cx0, cx1 + 1):
                cells[cy * GRID_N + cx].append(ridx)

    grid_off = [0]
    grid_ids = []
    for bucket in cells:
        grid_ids.extend(bucket)
        grid_off.append(len(grid_ids))

    with open(nds_h_path, "w", encoding="utf-8") as f:
        f.write("#pragma once\n#include <stdint.h>\n\n")
        f.write("// Auto-generated from OpenStreetMap — Gran Valencia, Venezuela\n")
        f.write("// Coverage: Valencia, San Diego, Naguanagua, Tocuyito, Los Guayos, Zona Ind.\n")
        f.write(f"#define VMAP_ORIGIN_LAT_E6   {int(round(ORIGIN_LAT * 1e6))}\n")
        f.write(f"#define VMAP_ORIGIN_LON_E6   {int(round(ORIGIN_LON * 1e6))}\n")
        f.write(f"#define VMAP_M_PER_DEG_LON   {int(round(METERS_PER_DEG_LON))}\n")
        f.write(f"#define VMAP_M_PER_DEG_LAT   {int(round(METERS_PER_DEG_LAT))}\n")
        f.write(f"#define VMAP_ROAD_COUNT      {len(roads_meta)}\n")
        f.write(f"#define VMAP_PT_COUNT        {len(pts_flat)}\n")
        f.write(f"#define VMAP_DEMO_COUNT      {len(demo_route)}\n")
        f.write(f"#define VMAP_GRID_N          {GRID_N}\n")
        f.write(f"#define VMAP_GRID_MIN        {GRID_MIN}\n")
        f.write(f"#define VMAP_GRID_CELL       {GRID_CELL}\n")
        f.write(f"#define VMAP_GRID_ID_COUNT   {len(grid_ids)}\n\n")
        f.write("typedef struct {\n")
        f.write("    int16_t  minx, miny, maxx, maxy;\n")
        f.write("    uint32_t start;\n")
        f.write("    uint8_t  count;\n")
        f.write("    uint8_t  cls; // 0=highway, 1=primary, 2=secondary/tertiary, 3=residential\n")
        f.write("} VMapRoad;\n\n")
        f.write("static const VMapRoad VMAP_ROADS[VMAP_ROAD_COUNT] = {\n")
        for cls, start, cnt, minx, miny, maxx, maxy in roads_meta:
            f.write(f"    {{{minx},{miny},{maxx},{maxy},{start},{cnt},{cls}}},\n")
        f.write("};\n\n")
        f.write("static const int16_t VMAP_PTS[VMAP_PT_COUNT * 2] = {\n")
        for j in range(0, len(pts_flat), 8):
            chunk = pts_flat[j : j + 8]
            line = ",".join(f"{p[0]},{p[1]}" for p in chunk)
            f.write(f"    {line},\n")
        f.write("};\n\n")
        f.write("static const uint32_t VMAP_GRID_OFF[VMAP_GRID_N * VMAP_GRID_N + 1] = {\n")
        for j in range(0, len(grid_off), 16):
            f.write("    " + ",".join(str(v) for v in grid_off[j : j + 16]) + ",\n")
        f.write("};\n\n")
        f.write("static const uint16_t VMAP_GRID_IDS[VMAP_GRID_ID_COUNT] = {\n")
        for j in range(0, len(grid_ids), 16):
            f.write("    " + ",".join(str(v) for v in grid_ids[j : j + 16]) + ",\n")
        f.write("};\n\n")
        f.write("static const int16_t VMAP_DEMO_ROUTE[VMAP_DEMO_COUNT * 2] = {\n")
        for j in range(0, len(demo_route), 8):
            chunk = demo_route[j : j + 8]
            line = ",".join(f"{p[0]},{p[1]}" for p in chunk)
            f.write(f"    {line},\n")
        f.write("};\n")

    size_bytes = len(roads_meta) * 16 + len(pts_flat) * 4 + len(grid_ids) * 2 + len(demo_route) * 4
    print(f"Wrote {nds_h_path} (NDS RAM footprint: {size_bytes/1024:.1f} KB, grid entries: {len(grid_ids)})")


if __name__ == "__main__":
    main()
