#!/usr/bin/env python3
"""Mirror test for scrolling: replay a Mac's two-finger scrolls on Linux and compare.

  scroll_tools.py convert FRAMES.csv[,FRAMES2.csv...] TEMPLATE.yml OUT.yml SCHEDULE.json
      Turns finger frames recorded by mac/mac-scroll.m into a libinput-record file.
  scroll_tools.py compare SCHEDULE.json EVENTS.csv[,EVENTS2.csv] STOCK.txt PATCHED.txt
      Per gesture: finger-phase distance, glide distance and glide length, Mac vs Linux.

Run python3 with -I.
"""
import csv, json, math, re, statistics as st, sys

LIN_X_MID, LIN_Y_MID = 260, -3600
LIN_RES_X, LIN_RES_Y = 98, 97
PRESSURE, MAJOR, MINOR = 40, 300, 700
GAP = 2.4


def load_gestures(path):
    frames = {}
    for r in csv.DictReader(open(path)):
        frames.setdefault(int(r["t_ns"]) / 1e9, []).append(r)
    ts = sorted(frames)
    out, cur, last = [], None, None
    for t in ts:
        rows = frames[t]
        n = int(rows[0]["n"])
        if n == 0 or (last is not None and t - last > 0.25):
            if cur and len(cur) > 3: out.append(cur)
            cur = None
            if n == 0: last = t; continue
        if cur is None: cur = []
        cur.append((t, [(int(r["id"]), float(r["x"]), float(r["y"]), int(r["w"]), int(r["h"])) for r in rows]))
        last = t
    if cur and len(cur) > 3: out.append(cur)
    return [g for g in out if max(len(f[1]) for f in g) >= 2]


def convert(frames_list, template, out, sched_path):
    gestures = []
    for p in frames_list.split(","):
        for g in load_gestures(p): gestures.append((p, g))
    # optional: SCROLL_PHASES=/path/scroll-phases.csv SCROLL_PER_EX=8 keeps the first N gestures of each exercise
    import os
    ph, per = os.environ.get("SCROLL_PHASES"), int(os.environ.get("SCROLL_PER_EX", "0"))
    ex_of = {}
    if ph:
        wins = [(int(r["exercise"]), int(r["t0_ns"]) / 1e9, int(r["t1_ns"]) / 1e9) for r in csv.DictReader(open(ph))]
        kept, count = [], {}
        for p, g in gestures:
            e = next((i for i, a, b in wins if a <= g[0][0] <= b), None)
            if e is None: continue
            count[e] = count.get(e, 0) + 1
            if per and count[e] > per: continue
            ex_of[id(g)] = e
            kept.append((p, g))
        gestures = kept
    head = open(template).read().split("\n  events:\n")[0] + "\n  events:\n"
    lines, sched, t0 = [], [], 0.5
    def ev(t, items):
        sec, usec = int(t), int(round((t - int(t)) * 1e6))
        lines.append("  - evdev:")
        for typ, code, val in items:
            lines.append("    - [%3d, %6d, %3d, %3d, %7d]" % (sec, usec, typ, code, val))
        lines.append("    - [%3d, %6d,   0,   0,       0]" % (sec, usec))
    tid = 2000
    for gi, (src, g) in enumerate(gestures):
        start = t0
        slots, tool = {}, 0
        for ft, contacts in g:
            t = start + (ft - g[0][0])
            items, seen = [], set()
            for cid, x, y, w, h in sorted(contacts):
                seen.add(cid)
                ax = round(LIN_X_MID + (x - 0.5) * w / 100 * LIN_RES_X)
                ay = round(LIN_Y_MID + (0.5 - y) * h / 100 * LIN_RES_Y)
                if cid not in slots:
                    slot = min(set(range(5)) - set(s for s, *_ in slots.values()))
                    tid += 1
                    slots[cid] = (slot, ax, ay)
                    items += [(3, 47, slot), (3, 57, tid), (3, 48, MAJOR), (3, 49, MINOR), (3, 58, PRESSURE),
                              (3, 53, ax), (3, 54, ay)]
                else:
                    slot, px, py = slots[cid]
                    mv = []
                    if ax != px: mv.append((3, 53, ax))
                    if ay != py: mv.append((3, 54, ay))
                    if mv: items += [(3, 47, slot)] + mv
                    slots[cid] = (slot, ax, ay)
            for cid in [c for c in slots if c not in seen]:
                items += [(3, 47, slots[cid][0]), (3, 57, -1)]
                del slots[cid]
            n = len(slots)
            want = {0: None, 1: 325, 2: 333, 3: 334}.get(n)
            if n != tool:
                if tool == 0 and n > 0: items.append((1, 330, 1))
                for code in (325, 333, 334):
                    if code != want and tool and {1: 325, 2: 333, 3: 334}.get(tool) == code: items.append((1, code, 0))
                if want: items.append((1, want, 1))
                if n == 0: items.append((1, 330, 0))
                tool = n
            if items: ev(t, items)
        tl = start + (g[-1][0] - g[0][0]) + 0.01
        if slots:
            items = []
            for cid, (slot, *_ ) in list(slots.items()): items += [(3, 47, slot), (3, 57, -1)]
            items += [(1, {1: 325, 2: 333, 3: 334}[len(slots)], 0), (1, 330, 0)]
            ev(tl, items)
        sched.append(dict(src=src, mac_t0=g[0][0], mac_t1=g[-1][0], lin_t0=start, lin_t1=tl, ex=ex_of.get(id(g), -1)))
        t0 = tl + GAP
    open(out, "w").write(head + "\n".join(lines) + "\n")
    json.dump(sched, open(sched_path, "w"))
    print("wrote %s: %d gestures, %.0f s" % (out, len(gestures), t0))


def mac_gestures(sched, events_csvs):
    ev = []
    for p in events_csvs.split(","):
        for r in csv.DictReader(open(p)):
            ev.append((p, int(r["t_ns"]) / 1e9, float(r["dy"]), int(r["phase"]), int(r["momentum_phase"])))
    res = []
    for i, s in enumerate(sched):
        nxt = next((x["mac_t0"] for x in sched[i + 1:] if x["src"] == s["src"]), 1e18)
        mine = [e for e in ev if e[0].replace("events", "frames") == s["src"] and s["mac_t0"] - 0.05 <= e[1] < nxt - 0.05]
        fing = [e[2] for e in mine if e[3] in (1, 4)]
        mom = [e for e in mine if e[3] == 0 and e[4] in (1, 4)]
        res.append(dict(f=abs(sum(fing)), m=abs(sum(e[2] for e in mom)),
                        mdur=(mom[-1][1] - mom[0][1]) if len(mom) > 1 else 0.0, first=abs(mom[0][2]) * 60 if mom else 0))
    return res


def linux_events(path):
    out = []
    for l in open(path):
        m = re.search(r"POINTER_SCROLL_FINGER\s+(?:\d+\s+)?\+?([\d.]+)s\s+vert\s+(-?[\d.]+)/", l)
        if m: out.append((float(m.group(1)), float(m.group(2))))
    return out


def lin_runs(path):
    ev = linux_events(path)
    runs, cur = [], []
    for e in ev:
        if cur and e[0] - cur[-1][0] > 0.3:
            runs.append(cur); cur = []
        cur.append(e)
    if cur: runs.append(cur)
    return runs


def lin_gestures(sched, path):
    runs = lin_runs(path)
    if not runs: return None
    best = (-1, 0)
    for k in range(-120, 20):
        off = k / 100.0
        score = sum(1 for r in runs for s in sched if 0.0 <= r[0][0] - (s["lin_t0"] + off) <= 0.45)
        if score > best[0]: best = (score, off)
    off = best[1]
    res = [dict(f=0.0, m=0.0, mdur=0.0) for _ in sched]
    for r in runs:
        before = [i for i, s in enumerate(sched) if s["lin_t0"] + off - 0.05 <= r[0][0]]
        if not before: continue
        gi = before[-1]
        if r[0][0] - (sched[gi]["lin_t0"] + off) > 2.0: continue
        lift = sched[gi]["lin_t1"] + off + 0.012
        fing = [d for t, d in r if t <= lift]
        mom = [(t, d) for t, d in r if t > lift and d != 0.0]
        res[gi] = dict(f=abs(sum(fing)), m=abs(sum(d for t, d in mom)),
                       mdur=(mom[-1][0] - mom[0][0]) if len(mom) > 1 else 0.0)
    return res


def compare(sched_path, events_csvs, stock, patched):
    sched = json.load(open(sched_path))
    mac = mac_gestures(sched, events_csvs)
    def run(path):
        return lin_gestures(sched, path)
    S, P = run(stock), run(patched)
    print("gesture |  Mac finger  glide  glide_s |  stock finger glide  glide_s |  patched finger glide glide_s")
    rf = [[], [], []]
    for i, m in enumerate(mac):
        s, p = (S[i] if S else None), (P[i] if P else None)
        print("%7d | %9.0f %7.0f %7.2f | %9.0f %7.0f %7.2f | %9.0f %7.0f %7.2f" % (i, m["f"], m["m"], m["mdur"],
              s["f"] if s else 0, s["m"] if s else 0, s["mdur"] if s else 0,
              p["f"] if p else 0, p["m"] if p else 0, p["mdur"] if p else 0))
    for name, L in (("stock", S), ("patched", P)):
        if not L: continue
        fr = [L[i]["f"] / mac[i]["f"] for i in range(len(mac)) if mac[i]["f"] > 20]
        mr = [L[i]["m"] / mac[i]["m"] for i in range(len(mac)) if mac[i]["m"] > 200 and L[i]["m"] > 0]
        print("%-8s finger-phase distance / Mac: median %.2f   glide distance / Mac: median %.2f (n=%d)" %
              (name, st.median(fr), st.median(mr) if mr else 0, len(mr)))


if __name__ == "__main__":
    c = sys.argv[1] if len(sys.argv) > 1 else ""
    if c == "convert" and len(sys.argv) == 6: convert(*sys.argv[2:])
    elif c == "compare" and len(sys.argv) == 6: compare(*sys.argv[2:])
    else: print(__doc__)
