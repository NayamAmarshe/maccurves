/* Checks that the macOS filter changes pointer motion only. Scrolling and "unaccelerated" motion
 * must come out exactly as in stock libinput's touchpad filter. Build it inside the libinput source tree, like filter_harness.c (link it with the filter and util sources). */
#include "config.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "libinput-private.h"
#include "filter.h"

int main(void)
{
	int dpis[] = { 1000, 1500, 2489 };
	double fingers[] = { 0.1, 1, 4, 12 }; /* inch/s */
	int bad = 0;

	for (size_t d = 0; d < 3; d++) {
		for (size_t f = 0; f < 4; f++) {
			int dpi = dpis[d];
			struct motion_filter *mac = create_macos_accelerator_filter(dpi);
			struct motion_filter *stock = create_pointer_accelerator_filter_touchpad(
				dpi, usec_from_uint64_t(0), usec_from_uint64_t(0), false);
			double dt = 1000.0 / 120.0, dx = fingers[f] * dpi * dt / 1000.0;
			uint64_t t = 1000000;
			struct normalized_coords ms = {0}, ss = {0}, mc = {0}, sc = {0};
			for (int i = 0; i < 60; i++) {
				struct device_float_coords in = { dx, 0.3 * dx };
				ms = filter_dispatch_scroll(mac, &in, NULL, usec_from_uint64_t(t), FILTER_SCROLL_TYPE_FINGER);
				ss = filter_dispatch_scroll(stock, &in, NULL, usec_from_uint64_t(t), FILTER_SCROLL_TYPE_FINGER);
				mc = filter_dispatch_constant(mac, &in, NULL, usec_from_uint64_t(t));
				sc = filter_dispatch_constant(stock, &in, NULL, usec_from_uint64_t(t));
				t += (uint64_t)(dt * 1000);
			}
			int ok = fabs(ms.x - ss.x) < 1e-6 && fabs(ms.y - ss.y) < 1e-6 &&
				 fabs(mc.x - sc.x) < 1e-6 && fabs(mc.y - sc.y) < 1e-6;
			if (!ok) bad++;
			printf("%4d units/in, finger %5.1f in/s | scroll mac %.4f stock %.4f | unaccel mac %.4f stock %.4f %s\n",
			       dpi, fingers[f], ms.x, ss.x, mc.x, sc.x, ok ? "OK " : "DIFF");
			filter_destroy(mac); filter_destroy(stock);
		}
	}
	puts(bad ? "FAIL: scroll or unaccelerated motion differs from stock" : "PASS: scroll and unaccelerated motion identical to stock; pointer motion is covered by filter_harness.c");
	return bad != 0;
}
