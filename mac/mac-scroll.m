/*
 * mac-scroll: a guided recording of two-finger scrolling on a Mac.
 *
 * A window walks you through seven short exercises (slow drags, medium scrolls, short flicks,
 * long fast flicks, catching a glide, tiny nudges, rapid repeated flicks). The content in the window moves as you
 * scroll, so you can see the Mac reacting, and the top shows what to do and the time left.
 * It saves
 *   /tmp/scroll-events.csv   every scroll event the system delivered: delta, phase, momentum phase
 *   /tmp/scroll-frames.csv   every raw finger frame (positions), for replay on Linux
 *   /tmp/scroll-phases.csv   which exercise ran when
 *
 *   clang -O2 -o mac-scroll mac-scroll.m -framework Cocoa -framework ApplicationServices
 *   ./mac-scroll
 *
 * Uses the private MultitouchSupport framework to read finger positions, like mac-trace.c.
 */
#import <Cocoa/Cocoa.h>
#include <dlfcn.h>
#include <mach/mach_time.h>
#include <pthread.h>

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

#define MAXR 3000000
struct fr { uint64_t t; int n, id; float x, y; int w, h; };
struct sc { uint64_t t; double ev_ts, dx, dy, ddx, ddy; int phase, mphase, precise, exercise; };
static struct fr *frs; static struct sc *scs; static int nfr, nsc;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static mach_timebase_info_data_t tb;
static uint64_t now_ns(void) { return mach_absolute_time() * tb.numer / tb.denom; }

struct exercise { const char *title, *how; int secs; };
static struct exercise EX[] = {
	{ "1 / 7   SLOW DRAGS", "Two fingers, slow and steady, like reading a page. 3-5 seconds each.\nPause with your fingers STILL for a moment, then lift. Up and down.", 25 },
	{ "2 / 7   MEDIUM SCROLLS", "About 1 second each, at a normal speed. Stop before you lift,\nso nothing keeps gliding. Up and down.", 25 },
	{ "3 / 7   SHORT FLICKS", "Quick little flicks of two fingers, about 2-3 cm. Let the glide finish\nby itself each time. Mix up and down.", 25 },
	{ "4 / 7   LONG FAST FLICKS", "Big, fast flicks across the whole pad. Let the glide run all the way out.", 25 },
	{ "5 / 7   CATCH THE GLIDE", "Flick, then put two fingers back on the pad while it is still gliding\nto stop it. Repeat.", 25 },
	{ "6 / 7   TINY NUDGES", "Very small, slow two-finger movements, about 5 mm.", 20 },
	{ "7 / 7   RAPID REPEATED FLICKS", "Flick in the SAME direction 5-6 times in a row, as fast as you can, without waiting\nfor the glide to stop. Then wait for it to finish. Repeat, up and down.", 30 },
};
#define NEX ((int)(sizeof EX / sizeof EX[0]))
#define READY 4.0
static uint64_t ex_t0[8], ex_t1[8];
static int cur_ex = -1;          /* -1 = getting ready */
static double offset_y = 0, last_dy = 0; static int last_phase = 0, last_mphase = 0, nevents_ex = 0;
static uint64_t t_start;

static int mt_cb(MTDeviceRef dev, MTTouch *t, int n, double ts, int frame)
{
	int w = 0, h = 0;
	MTDeviceGetSensorSurfaceDimensions(dev, &w, &h);
	uint64_t now = now_ns();
	pthread_mutex_lock(&mu);
	if (n == 0 && nfr < MAXR) frs[nfr++] = (struct fr){ now, 0, -1, 0, 0, w, h };
	for (int i = 0; i < n && nfr < MAXR; i++)
		frs[nfr++] = (struct fr){ now, n, t[i].identifier, t[i].normalized.position.x, t[i].normalized.position.y, w, h };
	pthread_mutex_unlock(&mu);
	return 0;
}

@interface V : NSView @end
@implementation V
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)isFlipped { return YES; }
- (void)drawRect:(NSRect)r {
	double now = (now_ns() - t_start) / 1e9, left = 0, frac = 0;
	const char *title = "GET READY", *how = "Put both hands where you normally scroll. Starting soon.";
	/* background and moving ruler (the scrolling feedback) */
	[[NSColor colorWithCalibratedWhite:0.12 alpha:1] setFill]; NSRectFill(r);
	NSDictionary *tiny = @{ NSForegroundColorAttributeName: [NSColor colorWithCalibratedWhite:0.55 alpha:1], NSFontAttributeName: [NSFont monospacedSystemFontOfSize:14 weight:NSFontWeightRegular] };
	double step = 60;
	double base = fmod(offset_y, step); if (base < 0) base += step;
	for (double y = base - step; y < r.size.height + step; y += step) {
		[[NSColor colorWithCalibratedWhite:0.3 alpha:1] setStroke];
		NSBezierPath *p = [NSBezierPath bezierPath]; [p moveToPoint:NSMakePoint(0, y)]; [p lineToPoint:NSMakePoint(r.size.width, y)]; [p stroke];
		[[NSString stringWithFormat:@"%.0f", y] drawAtPoint:NSMakePoint(r.size.width - 70, y + 4) withAttributes:tiny];
	}
	/* phase text */
	int ex = cur_ex;
	if (ex >= 0 && ex < NEX) { title = EX[ex].title; how = EX[ex].how; left = (ex_t0[ex] - t_start) / 1e9 + EX[ex].secs - now; frac = left / EX[ex].secs; }
	else if (ex == -1) { left = 0; }
	else if (ex == NEX) { title = "DONE"; how = "Saving. You can stop looking at this window."; }
	[[NSColor colorWithCalibratedWhite:0.05 alpha:0.88] setFill];
	NSRectFill(NSMakeRect(0, 0, r.size.width, 250));
	NSDictionary *big = @{ NSForegroundColorAttributeName: NSColor.whiteColor, NSFontAttributeName: [NSFont boldSystemFontOfSize:44] };
	NSDictionary *mid = @{ NSForegroundColorAttributeName: [NSColor colorWithCalibratedRed:0.8 green:0.9 blue:1 alpha:1], NSFontAttributeName: [NSFont systemFontOfSize:22] };
	[[NSString stringWithUTF8String:title] drawAtPoint:NSMakePoint(40, 24) withAttributes:big];
	[[NSString stringWithUTF8String:how] drawInRect:NSMakeRect(40, 90, r.size.width - 320, 100) withAttributes:mid];
	if (ex >= 0 && ex < NEX) {
		[[NSString stringWithFormat:@"%.0f s", ceil(left)] drawAtPoint:NSMakePoint(r.size.width - 200, 24) withAttributes:big];
		[[NSColor colorWithCalibratedRed:0.3 green:0.8 blue:0.4 alpha:1] setFill];
		NSRectFill(NSMakeRect(40, 215, (r.size.width - 80) * MAX(0, MIN(1, frac)), 14));
	}
	NSString *live = [NSString stringWithFormat:@"last scroll event: %+.0f px   phase %d   glide %d   events this exercise: %d", last_dy, last_phase, last_mphase, nevents_ex];
	[live drawAtPoint:NSMakePoint(40, 232 - 0) withAttributes:tiny];
	(void)title;
}
- (void)scrollWheel:(NSEvent *)e {
	pthread_mutex_lock(&mu);
	if (nsc < MAXR)
		scs[nsc++] = (struct sc){ now_ns(), e.timestamp, e.scrollingDeltaX, e.scrollingDeltaY, e.deltaX, e.deltaY,
			(int)e.phase, (int)e.momentumPhase, e.hasPreciseScrollingDeltas, cur_ex };
	pthread_mutex_unlock(&mu);
	offset_y += e.scrollingDeltaY; last_dy = e.scrollingDeltaY; last_phase = (int)e.phase; last_mphase = (int)e.momentumPhase; nevents_ex++;
}
@end

int main(int argc, char **argv)
{
	@autoreleasepool {
		mach_timebase_info(&tb);
		frs = calloc(MAXR, sizeof *frs); scs = calloc(MAXR, sizeof *scs);
		void *h = dlopen("/System/Library/PrivateFrameworks/MultitouchSupport.framework/MultitouchSupport", RTLD_NOW);
		if (!h) { fprintf(stderr, "cannot load MultitouchSupport\n"); return 1; }
		*(void **)&MTDeviceCreateList = dlsym(h, "MTDeviceCreateList");
		*(void **)&MTRegisterContactFrameCallback = dlsym(h, "MTRegisterContactFrameCallback");
		*(void **)&MTDeviceStart = dlsym(h, "MTDeviceStart");
		*(void **)&MTDeviceGetSensorSurfaceDimensions = dlsym(h, "MTDeviceGetSensorSurfaceDimensions");
		CFArrayRef devs = MTDeviceCreateList();
		for (CFIndex i = 0; devs && i < CFArrayGetCount(devs); i++) {
			MTDeviceRef d = (MTDeviceRef)CFArrayGetValueAtIndex(devs, i);
			MTRegisterContactFrameCallback(d, mt_cb); MTDeviceStart(d, 0);
		}
		NSApplication *app = [NSApplication sharedApplication];
		[app setActivationPolicy:NSApplicationActivationPolicyRegular];
		NSRect fr = [[NSScreen mainScreen] frame];
		NSWindow *w = [[NSWindow alloc] initWithContentRect:NSInsetRect(fr, 60, 60)
			styleMask:NSWindowStyleMaskTitled backing:NSBackingStoreBuffered defer:NO];
		V *view = [[V alloc] initWithFrame:fr];
		w.title = @"mac-scroll"; w.contentView = view;
		[w makeKeyAndOrderFront:nil]; [w makeFirstResponder:view];
		[app activateIgnoringOtherApps:YES];
		t_start = now_ns();
		double total = 0; for (int i = 0; i < NEX; i++) total += READY + EX[i].secs;
		printf("Guided recording, about %.0f s. Watch the window on the Mac.\n", total + READY); fflush(stdout);
		double sched = READY; int phase = -1; uint64_t phase_end = 0;
		(void)sched; (void)phase_end;
		/* timeline: READY, ex0, READY, ex1, ... */
		double t_edge[16]; int n_edge = 0; double acc = 0;
		for (int i = 0; i < NEX; i++) { acc += READY; t_edge[n_edge++] = acc; acc += EX[i].secs; t_edge[n_edge++] = acc; }
		int last_phase_idx = -2; (void)phase;
		for (;;) {
			NSEvent *ev = [app nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.016]
				inMode:NSDefaultRunLoopMode dequeue:YES];
			if (ev) [app sendEvent:ev];
			double el = (now_ns() - t_start) / 1e9;
			int idx = -1;                               /* -1 ready */
			double a = 0;
			for (int i = 0; i < NEX; i++) {
				if (el >= a + READY && el < a + READY + EX[i].secs) { idx = i; ex_t0[i] = t_start + (uint64_t)((a + READY) * 1e9); }
				a += READY + EX[i].secs;
			}
			if (el >= a) idx = NEX;
			if (idx != cur_ex) {
				if (cur_ex >= 0 && cur_ex < NEX) ex_t1[cur_ex] = now_ns();
				cur_ex = idx; nevents_ex = 0; last_phase_idx = idx;
				[[NSSound soundNamed:@"Pop"] play];
			}
			(void)last_phase_idx;
			[view setNeedsDisplay:YES];
			if (idx == NEX) break;
		}
		pthread_mutex_lock(&mu);
		FILE *f = fopen("/tmp/scroll-events.csv", "w");
		fprintf(f, "t_ns,event_ts,dy,dx,deltaY,deltaX,phase,momentum_phase,precise,exercise\n");
		for (int i = 0; i < nsc; i++)
			fprintf(f, "%llu,%.6f,%.4f,%.4f,%.4f,%.4f,%d,%d,%d,%d\n", (unsigned long long)scs[i].t, scs[i].ev_ts, scs[i].dy, scs[i].dx,
				scs[i].ddy, scs[i].ddx, scs[i].phase, scs[i].mphase, scs[i].precise, scs[i].exercise);
		fclose(f);
		f = fopen("/tmp/scroll-frames.csv", "w");
		fprintf(f, "t_ns,n,id,x,y,w,h\n");
		for (int i = 0; i < nfr; i++)
			fprintf(f, "%llu,%d,%d,%.5f,%.5f,%d,%d\n", (unsigned long long)frs[i].t, frs[i].n, frs[i].id, frs[i].x, frs[i].y, frs[i].w, frs[i].h);
		fclose(f);
		f = fopen("/tmp/scroll-phases.csv", "w");
		fprintf(f, "exercise,name,t0_ns,t1_ns\n");
		for (int i = 0; i < NEX; i++) fprintf(f, "%d,%s,%llu,%llu\n", i, EX[i].title, (unsigned long long)ex_t0[i], (unsigned long long)ex_t1[i]);
		fclose(f);
		printf("Saved %d scroll events and %d finger rows\n", nsc, nfr);
	}
	return 0;
}
