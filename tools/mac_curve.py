"""Decode macOS HIDPointerAccelerationTable and evaluate it (port of Apple's IOHIDTableAcceleration::CreateWithTable)."""
import struct, math
KCURSOR = 96.0/67.0
def fx(v): return v/65536.0
def parse(h):
    b = bytes.fromhex(h); o = 0
    scale, sig, cnt = struct.unpack_from('>IIH', b, o); o += 10
    entries = []
    for _ in range(cnt):
        acc, n = struct.unpack_from('>IH', b, o); o += 6
        pts = []
        for _ in range(n):
            x, y = struct.unpack_from('>II', b, o); o += 8
            pts.append((fx(x), fx(y)))
        entries.append((fx(acc), pts))
    assert o == len(b), (o, len(b))
    return fx(scale), sig, entries
def _interp_point(p, p0, p1, ratio):
    m = (p1[1]-p0[1])/(p1[0]-p0[0]) if p1[0] != p0[0] else 0.0
    b = p1[1]-m*p1[0]
    ry = p[0]*m+b
    return (p[0], min(p[1], ry)+abs(p[1]-ry)*ratio)
def _interp_fn(lo, hi, ratio, out):
    hi_i = 0; ph0 = (0.0, 0.0); ph1 = hi[hi_i]
    for p in lo:
        while p[0] > ph1[0]:
            if hi_i < len(hi)-1:
                ph0 = ph1; hi_i += 1; ph1 = hi[hi_i]
            else: break
        out.setdefault(p[0], _interp_point(p, ph0, ph1, ratio))
def build(entries, accel):
    lo = hi = entries[0]
    for e in entries:
        lo = hi; hi = e
        if accel <= hi[0]:
            if accel == hi[0]: lo = hi
            break
    f = {}
    if hi is lo or accel > hi[0]:
        s = (accel+1)/(hi[0]+1)
        for x, y in hi[1]: f[x] = (x, y*s)
    else:
        ratio = (accel-lo[0])/(hi[0]-lo[0])
        _interp_fn(lo[1], hi[1], ratio, f)
        _interp_fn(hi[1], lo[1], ratio, f)
    return [f[k] for k in sorted(f)]   # points in (inch/s, speed) before kCursorScale
def evaluate(points, x):
    """pointer speed (macOS points... pre-resolution) for finger speed x (inch/s). Mirrors segment lookup."""
    p0 = (0.0, 0.0)
    for p1 in points:
        pp1 = (p1[0], p1[1]*KCURSOR)
        pp0 = (p0[0], p0[1]*KCURSOR)
        m = (pp1[1]-pp0[1])/(pp1[0]-pp0[0]); b = pp1[1]-m*pp1[0]
        if not (x > pp1[0]): return m*x+b
        last = (m, b)
        p0 = p1
    return last[0]*x+last[1]
if __name__ == '__main__':
    scale, sig, entries = parse(open(__import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__)), 'ptr_table.hex')).read().strip() + '00')
    print('scale', scale, 'sig', hex(sig), 'curves', len(entries))
    for a, pts in entries: print(' accel', a, 'points', len(pts), 'first', pts[:3], 'last', pts[-1])
    pts = build(entries, 45056/65536)
    print('slider 0.6875 -> %d points' % len(pts))
    for x in (0.05, 0.1, 0.25, 0.5, 1, 2, 4, 8, 16, 32):
        y = evaluate(pts, x); print('finger %6.2f in/s -> pointer %8.2f units/report (x120 per s)   gain %.2f' % (x, y, y/x))
