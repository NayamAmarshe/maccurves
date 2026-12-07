/*
 * mac-measure: checks the macOS trackpad curve against a real Mac.
 *
 * While you swipe with ONE finger, it records how far the finger moves (raw
 * trackpad data, converted to inches with the trackpad's physical size) and
 * how far the pointer moves (points). It then compares the two with the curve
 * the maccurves libinput patch uses, and fits the one unknown constant: how many
 * driver counts Apple's trackpad reports per real inch (we assume 400).
 *
 * Build and run on the Mac (needs Xcode command line tools):
 *   clang -O2 -o mac-measure mac-measure.c -framework ApplicationServices -framework CoreFoundation
 *   ./mac-measure [seconds]        (default 45)
 *
 * Uses the private MultitouchSupport framework to read finger positions.
 */
#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <math.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- curve under test: default slider position (0.6875), x = in/s ---- */
static const double CURVE[][2] = {
	{0.5, 0.5}, {1.0, 1.625}, {1.5, 3.0}, {2.0, 5.0}, {2.5, 7.25}, {3.0, 9.75}, {4.0, 16.25},
	{5.0, 23.5}, {6.0, 31.75}, {8.0, 50.0}, {10.75, 74.0}, {13.0, 92.5}, {14.75, 105.0},
	{16.25, 114.75}, {17.75, 122.75},
};
#define NCURVE ((int)(sizeof(CURVE) / sizeof(CURVE[0])))
#define KCURSOR (96.0 / 67.0)
#define RATE 120.0

/* predicted pointer speed in points/s for finger speed x (in/s), with ratio c */
static double predict(double x, double c)
{
	double xs = x * c, x0 = 0, y0 = 0;
	for (int i = 0; i < NCURVE; i++) {
		double x1 = CURVE[i][0], y1 = CURVE[i][1];
		/* first segment that reaches xs; past the end, the last segment continues */
		if (!(xs > x1) || i == NCURVE - 1)
			return (y0 + (xs - x0) * (y1 - y0) / (x1 - x0)) * KCURSOR * RATE;
		x0 = x1; y0 = y1;
	}
	return 0;
}

/* ---- private multitouch API ---- */
typedef void *MTDeviceRef;
typedef struct { float x, y; } MTPoint;
typedef struct { MTPoint position, velocity; } MTReadout;
typedef struct {
	int32_t frame; double timestamp; int32_t identifier, state, fingerNumber, handId;
	MTReadout normalized; float size; int32_t pressure; float angle, majorAxis, minorAxis;
	MTReadout absolute; int32_t unknown[2]; float density;
} MTTouch;
typedef int (*MTCallback)(MTDeviceRef, MTTouch *, int, double, int);
static CFArrayRef (*MTDeviceCreateList)(void);
static void (*MTRegisterContactFrameCallback)(MTDeviceRef, MTCallback);
static int (*MTDeviceStart)(MTDeviceRef, int);
static int (*MTDeviceGetSensorSurfaceDimensions)(MTDeviceRef, int *, int *);

/* ---- samples ---- */
struct sample { uint64_t t_ns; float dist; unsigned char multi; };
#define MAXS 400000
static struct sample *fs, *ps;
static int nfs, nps;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static mach_timebase_info_data_t tb;
static uint64_t now_ns(void) { return mach_absolute_time() * tb.numer / tb.denom; }

static int mt_cb(MTDeviceRef dev, MTTouch *t, int n, double ts, int frame)
{
	static MTDeviceRef pdev; static int pid = -1, pn; static float px, py;
	int w = 0, h = 0;
	MTDeviceGetSensorSurfaceDimensions(dev, &w, &h); /* 1/100 mm */
	if (w <= 0 || h <= 0) return 0;
	double W = w / 100.0 / 25.4, H = h / 100.0 / 25.4;
	pthread_mutex_lock(&mu);
	if (nfs < MAXS) {
		struct sample s = { now_ns(), 0, n != 1 };
		if (n == 1) {
			if (pdev == dev && pn == 1 && pid == t[0].identifier)
				s.dist = hypot((t[0].normalized.position.x - px) * W, (t[0].normalized.position.y - py) * H);
			px = t[0].normalized.position.x; py = t[0].normalized.position.y; pid = t[0].identifier;
		}
		pdev = dev; pn = n;
		fs[nfs++] = s;
	}
	pthread_mutex_unlock(&mu);
	return 0;
}

static CGRect screen;
/* Polls the pointer position about 1000 times a second. Unlike an event tap this needs
 * no Input Monitoring permission and works when started over ssh. */
static void *poll_thread(void *arg)
{
	int have = 0; CGPoint last = {0, 0};
	for (;;) {
		CGEventRef e = CGEventCreate(NULL);
		CGPoint loc = CGEventGetLocation(e);
		CFRelease(e);
		int edge = loc.x < screen.origin.x + 2 || loc.y < screen.origin.y + 2 ||
			   loc.x > screen.origin.x + screen.size.width - 3 || loc.y > screen.origin.y + screen.size.height - 3;
		if (have && !edge && (loc.x != last.x || loc.y != last.y)) {
			pthread_mutex_lock(&mu);
			if (nps < MAXS) ps[nps++] = (struct sample){ now_ns(), hypot(loc.x - last.x, loc.y - last.y), 0 };
			pthread_mutex_unlock(&mu);
		}
		have = !edge; last = loc;
		usleep(1000);
	}
	return NULL;
}

static int cmpd(const void *a, const void *b) { double d = *(double *)a - *(double *)b; return (d > 0) - (d < 0); }
static double median(double *v, int n) { qsort(v, n, sizeof *v, cmpd); return n ? v[n / 2] : 0; }

#define BIN_MS 10
int main(int argc, char **argv)
{
	int secs = argc > 1 ? atoi(argv[1]) : 45;
	mach_timebase_info(&tb);
	fs = calloc(MAXS, sizeof *fs); ps = calloc(MAXS, sizeof *ps);
	void *h = dlopen("/System/Library/PrivateFrameworks/MultitouchSupport.framework/MultitouchSupport", RTLD_NOW);
	if (!h) { fprintf(stderr, "cannot load MultitouchSupport\n"); return 1; }
	*(void **)&MTDeviceCreateList = dlsym(h, "MTDeviceCreateList");
	*(void **)&MTRegisterContactFrameCallback = dlsym(h, "MTRegisterContactFrameCallback");
	*(void **)&MTDeviceStart = dlsym(h, "MTDeviceStart");
	*(void **)&MTDeviceGetSensorSurfaceDimensions = dlsym(h, "MTDeviceGetSensorSurfaceDimensions");
	if (!MTDeviceCreateList || !MTRegisterContactFrameCallback || !MTDeviceStart || !MTDeviceGetSensorSurfaceDimensions) {
		fprintf(stderr, "MultitouchSupport functions missing on this macOS\n"); return 1; }

	screen = CGDisplayBounds(CGMainDisplayID());
	CFArrayRef devs = MTDeviceCreateList();
	for (CFIndex i = 0; devs && i < CFArrayGetCount(devs); i++) {
		MTDeviceRef d = (MTDeviceRef)CFArrayGetValueAtIndex(devs, i);
		int w = 0, hh = 0; MTDeviceGetSensorSurfaceDimensions(d, &w, &hh);
		printf("trackpad %ld: %.1f x %.1f mm\n", (long)i, w / 100.0, hh / 100.0);
		MTRegisterContactFrameCallback(d, mt_cb); MTDeviceStart(d, 0);
	}
	pthread_t th; pthread_create(&th, NULL, poll_thread, NULL);

	printf("\nRecording for %d s. Use ONE finger, in the middle of the screen, lifting between strokes.\n"
	       "Mix: very slow drags, medium strokes, fast flicks. Do not click. Go!\n", secs);
	for (int s = 0; s < secs; s++) {
		CFRunLoopRunInMode(kCFRunLoopDefaultMode, 1.0, false);
		if (s % 10 == 9) printf("  %d s... (%d finger frames, %d pointer events)\n", s + 1, nfs, nps);
	}
	printf("Done. Analysing.\n");

	/* 10 ms bins */
	uint64_t t0 = ~0ULL, t1 = 0;
	for (int i = 0; i < nfs; i++) { if (fs[i].t_ns < t0) t0 = fs[i].t_ns; if (fs[i].t_ns > t1) t1 = fs[i].t_ns; }
	if (nfs < 100 || nps < 100) { puts("Too little data. Did you swipe, and did the pointer move?"); return 1; }
	int nb = (int)((t1 - t0) / (BIN_MS * 1000000ULL)) + 2;
	double *fb = calloc(nb, sizeof(double)), *pb = calloc(nb, sizeof(double));
	unsigned char *mb = calloc(nb, 1); int *cb = calloc(nb, sizeof(int));
	for (int i = 0; i < nfs; i++) { int b = (fs[i].t_ns - t0) / (BIN_MS * 1000000ULL); fb[b] += fs[i].dist; mb[b] |= fs[i].multi; cb[b]++; }
	/* pointer bins, with lag search: pointer events follow finger frames by a few ms */
	int best = 0; double bestc = -2;
	for (int lag = -2; lag <= 8; lag++) {
		double sf = 0, sp = 0, sff = 0, spp = 0, sfp = 0; int n = 0;
		double *tmp = calloc(nb, sizeof(double));
		for (int i = 0; i < nps; i++) { long b = (long)((ps[i].t_ns - t0) / (BIN_MS * 1000000ULL)) - lag; if (b >= 0 && b < nb) tmp[b] += ps[i].dist; }
		for (int b = 0; b < nb; b++) { sf += fb[b]; sp += tmp[b]; sff += fb[b]*fb[b]; spp += tmp[b]*tmp[b]; sfp += fb[b]*tmp[b]; n++; }
		double c = (n*sfp - sf*sp) / sqrt((n*sff - sf*sf) * (n*spp - sp*sp) + 1e-12);
		if (c > bestc) { bestc = c; best = lag; }
		free(tmp);
	}
	for (int i = 0; i < nps; i++) { long b = (long)((ps[i].t_ns - t0) / (BIN_MS * 1000000ULL)) - best; if (b >= 0 && b < nb) pb[b] += ps[i].dist; }
	printf("pointer lags the finger by %d ms (correlation %.2f)\n", best * BIN_MS, bestc);

	/* 100 ms windows */
	int W = 100 / BIN_MS, nw = nb / W;
	double *wf = calloc(nw, sizeof(double)), *wp = calloc(nw, sizeof(double)); unsigned char *ok = calloc(nw, 1);
	for (int w = 0; w < nw; w++) {
		int multi = 0, frames = 0;
		for (int b = w * W; b < (w + 1) * W; b++) { wf[w] += fb[b]; wp[w] += pb[b]; multi |= mb[b]; frames += cb[b]; }
		ok[w] = !multi && frames >= 8;
	}
	FILE *csv = fopen("/tmp/maccurves-measure.csv", "w"); fprintf(csv, "finger_in_per_s,pointer_pt_per_s\n");
	static const double edges[] = {0.1, 0.2, 0.4, 0.7, 1, 1.5, 2, 3, 4, 6, 8, 12, 16, 1e9};
	int nbins = sizeof(edges) / sizeof(edges[0]) - 1;
	double **bs = calloc(nbins, sizeof(double *)), **bg = calloc(nbins, sizeof(double *)); int *bn = calloc(nbins, sizeof(int));
	for (int i = 0; i < nbins; i++) { bs[i] = calloc(nw, sizeof(double)); bg[i] = calloc(nw, sizeof(double)); }
	int used = 0; double *sx = calloc(nw, sizeof(double)), *sy = calloc(nw, sizeof(double));
	for (int w = 1; w < nw - 1; w++) {
		if (!ok[w] || !ok[w-1] || !ok[w+1] || wf[w-1] < 0.002 || wf[w+1] < 0.002 || wp[w] <= 0) continue;
		double x = wf[w] / 0.1, y = wp[w] / 0.1;
		fprintf(csv, "%.4f,%.2f\n", x, y);
		sx[used] = x; sy[used] = y; used++;
		for (int i = 0; i < nbins; i++) if (x >= edges[i] && x < edges[i+1]) { bs[i][bn[i]] = x; bg[i][bn[i]] = y / x; bn[i]++; }
	}
	fclose(csv);
	printf("usable 100 ms windows: %d  (raw data in /tmp/maccurves-measure.csv)\n\n", used);
	if (used < 30) { puts("Not enough clean single-finger motion. Try again."); return 1; }

	/* fit c by minimising |log(measured / predicted)| */
	double bc = 1, bl = 1e30;
	for (double c = 0.3; c <= 3.0; c += 0.005) {
		double l = 0;
		for (int i = 0; i < used; i++) l += fabs(log(sy[i] / predict(sx[i], c)));
		if (l < bl) { bl = l; bc = c; }
	}
	double l1 = 0; for (int i = 0; i < used; i++) l1 += fabs(log(sy[i] / predict(sx[i], 1.0)));

	printf("finger speed (in/s)   windows   measured pt/inch   predicted (c=1)   predicted (c=%.2f)\n", bc);
	for (int i = 0; i < nbins; i++) {
		if (bn[i] < 3) continue;
		double xs = median(bs[i], bn[i]), g = median(bg[i], bn[i]);
		printf("%6.2f - %-6.2f   %7d   %16.0f   %15.0f   %17.0f\n", edges[i], edges[i+1] > 1e8 ? 99.0 : edges[i+1], bn[i], g,
		       predict(xs, 1.0) / xs, predict(xs, bc) / xs);
	}
	printf("\nmean error with c=1.00: %.1f%%   best fit c=%.3f: %.1f%%\n", 100 * (exp(l1 / used) - 1), bc, 100 * (exp(bl / used) - 1));
	printf("c is how many times more real counts per inch the trackpad reports than the 400 assumed.\n"
	       "If c is close to 1.0 and the fit error is small, the Linux curve is right as it stands.\n");
	return 0;
}
