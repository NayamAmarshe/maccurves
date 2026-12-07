#!/usr/bin/env python3
"""Mirror test: replay a Mac's finger motion on Linux and compare the pointer paths.

  trace_tools.py convert FRAMES.csv TEMPLATE.yml OUT.yml
      Turns the finger frames recorded by mac-trace into a libinput-record file for this
      laptop's touchpad. TEMPLATE.yml is any recording of this touchpad (device header is reused).

  trace_tools.py compare FRAMES.csv POINTER.csv EVENTS_STOCK.txt EVENTS_PATCHED.txt
      Compares pointer travel on the Mac with what each libinput build produced for the same
      finger frames.

Run python3 with -I.
"""
import csv, math, re, statistics as st, sys

# ---- this laptop's touchpad (Apple MTP multi-touch), from its evdev description ----
LIN_X_MID, LIN_Y_MID = 260, -3600       # centre of ABS_X / ABS_Y ranges
LIN_RES_X, LIN_RES_Y = 98, 97           # units per mm
TOUCH = dict(major=324, minor=650, wmajor=1688, wminor=1498, orient=0, pressure=47)


def load_frames(path):
    rows = []
    for r in csv.DictReader(open(path)):
        rows.append(dict(a=int(r["arrival_ns"]) / 1e9, t=float(r["mt_ts"]), n=int(r["n"]), id=int(r["id"]),
                         x=float(r["x"]), y=float(r["y"]), w=int(r["w"]), h=int(r["h"])))
    rows.sort(key=lambda r: r["a"])
    return rows


def strokes_from(frames):
    """Single-finger touches. Each stroke: list of frames; adds 'd' = finger path in inches since previous frame."""
    out, cur = [], []
    def flush():
        nonlocal cur
        if len(cur) >= 5 and sum(f["d"] for f in cur) > 0.01:
            out.append(cur)
        cur = []
    for f in frames:
        if f["n"] != 1 or f["w"] <= 0:
            flush(); continue
        if cur and (f["id"] != cur[-1]["id"] or f["a"] - cur[-1]["a"] > 0.1):
            flush()
        if cur:
            p = cur[-1]
            f["d"] = math.hypot((f["x"] - p["x"]) * f["w"] / 100 / 25.4, (f["y"] - p["y"]) * f["h"] / 100 / 25.4)
        else:
            f["d"] = 0.0
        cur.append(f)
    flush()
    return out


def schedule(strokes, lead=0.5, gap=0.45):
    """Replay start time of each stroke. Idle time between strokes is squeezed to `gap` seconds."""
    starts, t = [], lead
    for st_ in strokes:
        starts.append(t)
        t += (st_[-1]["t"] - st_[0]["t"]) + 0.008 + gap
    return starts


# ------------------------------------------------------------------ convert
def convert(frames_csv, template, out):
    strokes = strokes_from(load_frames(frames_csv))
    head = open(template).read().split("\n  events:\n")[0] + "\n  events:\n"
    starts = schedule(strokes)
    lines, tid = [], 1000
    def ev(t, items):
        sec, usec = int(t), int(round((t - int(t)) * 1e6))
        lines.append("  - evdev:")
        for typ, code, val in items:
            lines.append("    - [%3d, %6d, %3d, %3d, %7d]" % (sec, usec, typ, code, val))
        lines.append("    - [%3d, %6d,   0,   0,       0]" % (sec, usec))
    for si, s in enumerate(strokes):
        tid += 1
        px = py = None
        for i, f in enumerate(s):
            t = starts[si] + (f["t"] - s[0]["t"])
            ax = round(LIN_X_MID + (f["x"] - 0.5) * f["w"] / 100 * LIN_RES_X)
            ay = round(LIN_Y_MID + (0.5 - f["y"]) * f["h"] / 100 * LIN_RES_Y)  # Mac y grows upward
            items = []
            if i == 0:
                items += [(3, 57, tid), (3, 48, TOUCH["major"]), (3, 49, TOUCH["minor"]), (3, 50, TOUCH["wmajor"]),
                          (3, 51, TOUCH["wminor"]), (3, 52, TOUCH["orient"]), (3, 58, TOUCH["pressure"]),
                          (3, 53, ax), (3, 54, ay), (1, 330, 1), (1, 325, 1), (3, 0, ax), (3, 1, ay),
                          (3, 24, TOUCH["pressure"])]
            else:
                if ax != px: items += [(3, 53, ax)]
                if ay != py: items += [(3, 54, ay)]
                if ax != px: items += [(3, 0, ax)]
                if ay != py: items += [(3, 1, ay)]
                if not items:
                    items = [(3, 58, TOUCH["pressure"]), (3, 24, TOUCH["pressure"])]
            ev(t, items)
            px, py = ax, ay
        tl = starts[si] + (s[-1]["t"] - s[0]["t"]) + 0.008
        ev(tl, [(3, 57, -1), (1, 330, 0), (1, 325, 0)])
    open(out, "w").write(head + "\n".join(lines) + "\n")
    print("wrote %s: %d strokes, %d frames" % (out, len(strokes), sum(len(s) for s in strokes)))


# ------------------------------------------------------------------ compare
def load_linux(path):
    ev = []
    for l in open(path):
        m = re.search(r"POINTER_MOTION\s+(?:\d+\s+)?\+?([\d.]+)s\s+(-?[\d.]+)/\s*(-?[\d.]+)\s+\(\s*([+-]?[\d.]+)/\s*([+-]?[\d.]+)\)", l)
        if m:
            t, ax, ay, ux, uy = map(float, m.groups())
            ev.append((t, math.hypot(ax, ay), math.hypot(ux, uy) / (LIN_RES_X * 25.4)))  # raw device units -> inches
    return ev


def bins(items, width, key=0):
    d = {}
    for t, v in items:
        b = int(math.floor(t / width)); d[b] = d.get(b, 0.0) + v
    return d


def best_lag(a, b, lags, step):
    """lag (in bins) maximising sum a[k] * b[k+lag] (normalised)"""
    na = math.sqrt(sum(v * v for v in a.values())) or 1
    nb = math.sqrt(sum(v * v for v in b.values())) or 1
    best, bl = -1, 0
    for lag in lags:
        s = sum(v * b.get(k + lag, 0.0) for k, v in a.items()) / (na * nb)
        if s > best: best, bl = s, lag
    return bl * step, best


def mac_pointer_steps(csv_path):
    rows = [(int(r["t_ns"]) / 1e9, float(r["x"]), float(r["y"])) for r in csv.DictReader(open(csv_path))]
    warps = [t for t, x, y in rows if x < 0]
    pts = [r for r in rows if r[1] >= 0]
    steps, last, wi = [], None, 0
    warps.sort()
    for t, x, y in pts:
        near = any(w - 0.03 <= t <= w + 0.10 for w in warps if abs(w - t) < 0.2)
        if last and not near and t - last[0] < 0.02:
            d = math.hypot(x - last[1], y - last[2])
            if d < 150: steps.append((t, d))
        last = (t, x, y)
    return steps


def pointer_edges(csv_path):
    """Times at which the Mac pointer was within 3 pt of the display edge (strokes there are cut short)."""
    pts = [(int(r["t_ns"]) / 1e9, float(r["x"]), float(r["y"])) for r in csv.DictReader(open(csv_path))]
    pts = [p for p in pts if p[1] >= 0]
    x0, x1 = min(p[1] for p in pts), max(p[1] for p in pts)
    y0, y1 = min(p[2] for p in pts), max(p[2] for p in pts)
    print("Mac display bounds seen: x %.0f..%.0f  y %.0f..%.0f" % (x0, x1, y0, y1))
    return [t for t, x, y in pts if x < x0 + 3 or x > x1 - 3 or y < y0 + 3 or y > y1 - 3]


def compare(frames_csv, pointer_csv, stock_txt, patched_txt):
    frames = load_frames(frames_csv)
    strokes = strokes_from(frames)
    psteps = mac_pointer_steps(pointer_csv)
    edge_t = sorted(pointer_edges(pointer_csv))
    import bisect
    def hit_edge(a0, a1):
        i = bisect.bisect_left(edge_t, a0)
        return i < len(edge_t) and edge_t[i] < a1
    fin_arr = [(f["a"], f["d"]) for s in strokes for f in s]
    starts = schedule(strokes)
    fin_mt = [(starts[i] + f["t"] - s[0]["t"], f["d"]) for i, s in enumerate(strokes) for f in s]
    # Mac: pointer follows the finger by a small lag
    mlag, mcorr = best_lag(bins(fin_arr, 0.005), bins(psteps, 0.005), range(-4, 20), 0.005)
    print("Mac: pointer lags finger by %.0f ms (correlation %.2f)" % (mlag * 1000, mcorr))
    res = {}
    for name, path in (("stock", stock_txt), ("patched", patched_txt)):
        lev = load_linux(path)
        u = [(t, uu) for t, a, uu in lev]
        # Linux event clock vs finger clock (replay schedule used by 'convert')
        off, corr = best_lag(bins(fin_mt, 0.01), bins(u, 0.01), range(-300, 800), 0.01)
        tot_f = sum(d for _, d in fin_mt); tot_u = sum(uu for _, uu in u)
        print("Linux %-7s: clock offset %+.2f s (corr %.2f); finger path %.2f in, libinput saw %.2f in (%.0f%%)" %
              (name, off, corr, tot_f, tot_u, 100 * tot_u / tot_f))
        res[name] = (lev, off)

    def mac_path(a0, a1):
        return sum(d for t, d in psteps if a0 <= t < a1)
    def lin_path(name, m0, m1):
        lev, off = res[name]
        return sum(a for t, a, uu in lev if m0 <= t - off < m1)

    # ---- per stroke ----
    rows = []
    for si, s in enumerate(strokes):
        F = sum(f["d"] for f in s)
        dur = s[-1]["t"] - s[0]["t"]
        if dur <= 0.03: continue
        a0, a1 = s[0]["a"] + mlag, s[-1]["a"] + mlag + 0.04
        if hit_edge(a0 - 0.05, a1 + 0.05): continue
        m0, m1 = starts[si], starts[si] + dur + 0.04
        rows.append((F / dur, F, mac_path(a0, a1), lin_path("stock", m0, m1), lin_path("patched", m0, m1)))
    edges = [0, 0.3, 0.7, 1.2, 2, 3.5, 6, 10, 1e9]
    print("\nPER STROKE   pointer travel for identical finger motion")
    print("%-14s %3s | %9s %9s %9s | %-18s %-18s" % ("finger in/s", "n", "Mac pt", "stock px", "patch px", "stock/Mac", "patched/Mac"))
    tot = [0, 0, 0]
    for lo, hi in zip(edges, edges[1:]):
        r = [x for x in rows if lo <= x[0] < hi and x[2] > 0]
        if not r: continue
        m, s_, p = (sum(x[i] for x in r) for i in (2, 3, 4))
        per = [x[4] / x[2] for x in r]
        tot = [tot[0] + m, tot[1] + s_, tot[2] + p]
        print("%5.1f - %-6s %3d | %9.0f %9.0f %9.0f | %5.2f              %5.2f  (median %.2f, spread %.2f-%.2f)" % (
            lo, "up" if hi > 1e8 else "%.1f" % hi, len(r), m, s_, p, s_ / m, p / m, st.median(per),
            sorted(per)[len(per) // 10], sorted(per)[9 * len(per) // 10]))
    print("ALL            %3d | %9.0f %9.0f %9.0f | %5.2f              %5.2f" % (len(rows), tot[0], tot[1], tot[2], tot[1] / tot[0], tot[2] / tot[0]))

    # ---- 100 ms windows ----
    print("\nPER 100 ms WINDOW (same time slices on both machines)")
    win = []
    for si, s in enumerate(strokes):
        t = s[0]["t"]
        while t + 0.1 <= s[-1]["t"]:
            fr = [f for f in s if t <= f["t"] < t + 0.1]
            F = sum(f["d"] for f in fr)
            if len(fr) >= 4 and F > 0:
                a0 = fr[0]["a"] + mlag
                a1 = a0 + 0.1
                if hit_edge(a0 - 0.05, a1 + 0.05):
                    t += 0.1; continue
                m0 = starts[si] + (t - s[0]["t"])
                mp, sp, pp = mac_path(a0, a1), lin_path("stock", m0, m0 + 0.1), lin_path("patched", m0, m0 + 0.1)
                if mp > 0: win.append((F / 0.1, mp, sp, pp))
            t += 0.1
    print("%-14s %4s | %-22s %-22s" % ("finger in/s", "n", "stock/Mac (median)", "patched/Mac (median, 10-90%)"))
    for lo, hi in zip(edges, edges[1:]):
        r = [x for x in win if lo <= x[0] < hi]
        if len(r) < 5: continue
        a = [x[2] / x[1] for x in r]; b = sorted(x[3] / x[1] for x in r)
        print("%5.1f - %-6s %4d | %5.2f                  %5.2f  (%.2f-%.2f)" % (
            lo, "up" if hi > 1e8 else "%.1f" % hi, len(r), st.median(a), st.median(b), b[len(b) // 10], b[9 * len(b) // 10]))
    print("\n1.00 means identical pointer travel to the Mac.")


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "convert" and len(sys.argv) == 5: convert(*sys.argv[2:])
    elif cmd == "compare" and len(sys.argv) == 6: compare(*sys.argv[2:])
    else: print(__doc__); sys.exit(2)
