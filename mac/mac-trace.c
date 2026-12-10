/*
 * mac-trace: records raw finger frames and the pointer path on a real Mac, for replay on Linux.
 *
 * While you swipe with ONE finger it saves every raw finger frame (position, device
 * timestamp) and the pointer position polled at 1 kHz. Whenever your finger is lifted
 * it moves the cursor back to the screen centre, so strokes never hit a screen edge.
 * tools/trace_tools.py then turns the finger frames into a recording for the
 * Linux touchpad, and compares the pointer paths.
 *
 * Build and run on the Mac (needs Xcode command line tools):
 *   clang -O2 -o mac-trace mac-trace.c -framework ApplicationServices -framework CoreFoundation
 *   ./mac-trace [seconds]        (default 90)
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

#define MAXF 600000
struct frame { uint64_t arrival_ns; double mt_ts; int n, id; float x, y; int w, h; };
struct ptr { uint64_t t_ns; double x, y; };
static struct frame *fr; static struct ptr *pr;
static int nfr, npr;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static mach_timebase_info_data_t tb;
static volatile uint64_t last_warp_ns, last_touch_ns;
static uint64_t now_ns(void) { return mach_absolute_time() * tb.numer / tb.denom; }

static int mt_cb(MTDeviceRef dev, MTTouch *t, int n, double ts, int frame)
{
	int w = 0, h = 0;
	MTDeviceGetSensorSurfaceDimensions(dev, &w, &h); /* 1/100 mm */
	pthread_mutex_lock(&mu);
	if (nfr < MAXF) {
		struct frame f = { now_ns(), ts, n, n ? t[0].identifier : -1, n ? t[0].normalized.position.x : 0,
				   n ? t[0].normalized.position.y : 0, w, h };
		fr[nfr++] = f;
		if (n) last_touch_ns = f.arrival_ns;
	}
	pthread_mutex_unlock(&mu);
	return 0;
}

/* Polls the pointer about 1000 times a second; no permission needed, works over ssh. */
static void *poll_thread(void *arg)
{
	for (;;) {
		CGEventRef e = CGEventCreate(NULL);
		CGPoint loc = CGEventGetLocation(e);
		CFRelease(e);
		uint64_t t = now_ns();
		pthread_mutex_lock(&mu);
		if (npr < MAXF) pr[npr++] = (struct ptr){ t, loc.x, loc.y };
		pthread_mutex_unlock(&mu);
		usleep(1000);
	}
	return NULL;
}

int main(int argc, char **argv)
{
	int secs = argc > 1 ? atoi(argv[1]) : 90;
	mach_timebase_info(&tb);
	fr = calloc(MAXF, sizeof *fr); pr = calloc(MAXF, sizeof *pr);
	void *h = dlopen("/System/Library/PrivateFrameworks/MultitouchSupport.framework/MultitouchSupport", RTLD_NOW);
	if (!h) { fprintf(stderr, "cannot load MultitouchSupport\n"); return 1; }
	*(void **)&MTDeviceCreateList = dlsym(h, "MTDeviceCreateList");
	*(void **)&MTRegisterContactFrameCallback = dlsym(h, "MTRegisterContactFrameCallback");
	*(void **)&MTDeviceStart = dlsym(h, "MTDeviceStart");
	*(void **)&MTDeviceGetSensorSurfaceDimensions = dlsym(h, "MTDeviceGetSensorSurfaceDimensions");
	if (!MTDeviceCreateList || !MTRegisterContactFrameCallback || !MTDeviceStart || !MTDeviceGetSensorSurfaceDimensions) {
		fprintf(stderr, "MultitouchSupport functions missing on this macOS\n"); return 1; }

	CGRect screen = CGDisplayBounds(CGMainDisplayID());
	CGPoint centre = { screen.origin.x + screen.size.width / 2, screen.origin.y + screen.size.height / 2 };
	CFArrayRef devs = MTDeviceCreateList();
	for (CFIndex i = 0; devs && i < CFArrayGetCount(devs); i++) {
		MTDeviceRef d = (MTDeviceRef)CFArrayGetValueAtIndex(devs, i);
		int w = 0, hh = 0; MTDeviceGetSensorSurfaceDimensions(d, &w, &hh);
		printf("trackpad %ld: %.1f x %.1f mm\n", (long)i, w / 100.0, hh / 100.0);
		MTRegisterContactFrameCallback(d, mt_cb); MTDeviceStart(d, 0);
	}
	pthread_t th; pthread_create(&th, NULL, poll_thread, NULL);
	CGWarpMouseCursorPosition(centre);
	last_warp_ns = now_ns();

	printf("\nRecording for %d s. ONE finger, lifting between strokes. The cursor jumps back to the\n"
	       "screen centre whenever you lift. Keep each stroke short (about 2-6 cm), in every direction,\n"
	       "from very slow drags to fast flicks. Do not click. Go!\n", secs);
	for (int s = 0; s < secs * 20; s++) {
		usleep(50000);
		uint64_t t = now_ns();
		if (t - last_touch_ns > 350000000ULL && t - last_warp_ns > 350000000ULL) {
			CGEventRef e = CGEventCreate(NULL); CGPoint p = CGEventGetLocation(e); CFRelease(e);
			if (hypot(p.x - centre.x, p.y - centre.y) > 40) {
				CGWarpMouseCursorPosition(centre); last_warp_ns = now_ns();
				pthread_mutex_lock(&mu); /* marker: x = y = -1 */
				if (npr < MAXF) pr[npr++] = (struct ptr){ last_warp_ns, -1, -1 };
				pthread_mutex_unlock(&mu);
			}
		}
		if (s % 200 == 199) printf("  %d s... (%d finger frames, %d pointer samples)\n", (s + 1) / 20, nfr, npr);
	}
	pthread_mutex_lock(&mu);
	FILE *f1 = fopen("/tmp/maccurves-trace-frames.csv", "w");
	fprintf(f1, "arrival_ns,mt_ts,n,id,x,y,w,h\n");
	for (int i = 0; i < nfr; i++)
		fprintf(f1, "%llu,%.6f,%d,%d,%.6f,%.6f,%d,%d\n", (unsigned long long)fr[i].arrival_ns, fr[i].mt_ts, fr[i].n,
			fr[i].id, fr[i].x, fr[i].y, fr[i].w, fr[i].h);
	fclose(f1);
	FILE *f2 = fopen("/tmp/maccurves-trace-pointer.csv", "w");
	fprintf(f2, "t_ns,x,y\n");
	for (int i = 0; i < npr; i++) fprintf(f2, "%llu,%.4f,%.4f\n", (unsigned long long)pr[i].t_ns, pr[i].x, pr[i].y);
	fclose(f2);
	printf("Saved %d finger frames and %d pointer samples to /tmp/maccurves-trace-*.csv\n", nfr, npr);
	return 0;
}
