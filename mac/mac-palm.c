/*
 * mac-palm: records every contact the trackpad sees (position, size, pressure, state), plus
 * what the Mac decided to do about it: pointer position, clicks, scrolls, and key presses.
 * Run it, then type normally on the Mac with your palms resting the way they do on Linux.
 *
 *   clang -O2 -o mac-palm mac-palm.c -framework ApplicationServices -framework CoreFoundation
 *   ./mac-palm [seconds]       writes /tmp/palm-contacts.csv and /tmp/palm-events.csv
 *
 * Uses the private MultitouchSupport framework, like mac-trace.c.
 */
#include <ApplicationServices/ApplicationServices.h>
#include <CoreFoundation/CoreFoundation.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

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

#define MAXC 3000000
struct contact { uint64_t t; int id, state, finger, hand; float x, y, size, angle, major, minor, density; int pressure; };
struct ev { uint64_t t; float px, py; unsigned char key, lmb, rmb, scroll; };
static struct contact *ct; static struct ev *ev;
static int nct, nev;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static mach_timebase_info_data_t tb;
static uint64_t now_ns(void) { return mach_absolute_time() * tb.numer / tb.denom; }

static int mt_cb(MTDeviceRef dev, MTTouch *t, int n, double ts, int frame)
{
	uint64_t now = now_ns();
	pthread_mutex_lock(&mu);
	for (int i = 0; i < n && nct < MAXC; i++)
		ct[nct++] = (struct contact){ now, t[i].identifier, t[i].state, t[i].fingerNumber, t[i].handId,
			t[i].normalized.position.x, t[i].normalized.position.y, t[i].size, t[i].angle,
			t[i].majorAxis, t[i].minorAxis, t[i].density, t[i].pressure };
	pthread_mutex_unlock(&mu);
	return 0;
}

static void *poll_thread(void *arg)
{
	CGEventSourceStateID s = kCGEventSourceStateHIDSystemState;
	for (;;) {
		CGEventRef e = CGEventCreate(NULL);
		CGPoint p = CGEventGetLocation(e);
		CFRelease(e);
		struct ev v = { now_ns(), p.x, p.y,
			CGEventSourceSecondsSinceLastEventType(s, kCGEventKeyDown) < 0.0015,
			CGEventSourceSecondsSinceLastEventType(s, kCGEventLeftMouseDown) < 0.0015,
			CGEventSourceSecondsSinceLastEventType(s, kCGEventRightMouseDown) < 0.0015,
			CGEventSourceSecondsSinceLastEventType(s, kCGEventScrollWheel) < 0.0015 };
		pthread_mutex_lock(&mu);
		if (nev < MAXC) ev[nev++] = v;
		pthread_mutex_unlock(&mu);
		usleep(1000);
	}
	return NULL;
}

int main(int argc, char **argv)
{
	int secs = argc > 1 ? atoi(argv[1]) : 90;
	mach_timebase_info(&tb);
	ct = calloc(MAXC, sizeof *ct); ev = calloc(MAXC, sizeof *ev);
	void *h = dlopen("/System/Library/PrivateFrameworks/MultitouchSupport.framework/MultitouchSupport", RTLD_NOW);
	if (!h) { fprintf(stderr, "cannot load MultitouchSupport\n"); return 1; }
	*(void **)&MTDeviceCreateList = dlsym(h, "MTDeviceCreateList");
	*(void **)&MTRegisterContactFrameCallback = dlsym(h, "MTRegisterContactFrameCallback");
	*(void **)&MTDeviceStart = dlsym(h, "MTDeviceStart");
	CFArrayRef devs = MTDeviceCreateList();
	for (CFIndex i = 0; devs && i < CFArrayGetCount(devs); i++) {
		MTDeviceRef d = (MTDeviceRef)CFArrayGetValueAtIndex(devs, i);
		MTRegisterContactFrameCallback(d, mt_cb); MTDeviceStart(d, 0);
	}
	pthread_t th; pthread_create(&th, NULL, poll_thread, NULL);
	printf("Recording %d s. Type normally on the Mac keyboard. Let your palms touch the trackpad\n"
	       "the way they do on the Linux laptop. Do not worry if nothing happens.\n", secs);
	fflush(stdout);
	for (int s = 0; s < secs; s++) { sleep(1); if (s % 15 == 14) { printf("  %d s\n", s + 1); fflush(stdout); } }
	pthread_mutex_lock(&mu);
	FILE *f = fopen("/tmp/palm-contacts.csv", "w");
	fprintf(f, "t_ns,id,state,finger,hand,x,y,size,angle,major,minor,density,pressure\n");
	for (int i = 0; i < nct; i++)
		fprintf(f, "%llu,%d,%d,%d,%d,%.4f,%.4f,%.4f,%.3f,%.3f,%.3f,%.4f,%d\n", (unsigned long long)ct[i].t, ct[i].id,
			ct[i].state, ct[i].finger, ct[i].hand, ct[i].x, ct[i].y, ct[i].size, ct[i].angle, ct[i].major,
			ct[i].minor, ct[i].density, ct[i].pressure);
	fclose(f);
	f = fopen("/tmp/palm-events.csv", "w");
	fprintf(f, "t_ns,px,py,key,lmb,rmb,scroll\n");
	for (int i = 0; i < nev; i++)
		fprintf(f, "%llu,%.2f,%.2f,%d,%d,%d,%d\n", (unsigned long long)ev[i].t, ev[i].px, ev[i].py, ev[i].key, ev[i].lmb, ev[i].rmb, ev[i].scroll);
	fclose(f);
	printf("Saved %d contact rows and %d event samples\n", nct, nev);
	return 0;
}
