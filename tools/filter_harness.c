#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include "libinput-private.h"
#include "filter.h"

int main(int argc, char **argv)
{
	int dpi = argc > 1 ? atoi(argv[1]) : 2489; /* device units per inch; this touchpad: 98/mm */
	double speeds[] = {0.0, -1.0, 1.0};
	double fingers[] = {0.1, 0.25, 0.5, 1, 2, 4, 8, 12, 20, 40};
	for (size_t s = 0; s < 3; s++) {
		printf("# device %d units/inch, libinput speed %+.1f\n", dpi, speeds[s]);
		for (size_t f = 0; f < sizeof fingers / sizeof *fingers; f++) {
			struct motion_filter *flt = create_macos_accelerator_filter(dpi);
			if (!flt || !filter_set_speed(flt, speeds[s])) { puts("FAILED"); return 1; }
			double dt_ms = 1000.0 / 120.0;
			double dx = fingers[f] * dpi * dt_ms / 1000.0; /* raw device units per frame */
			uint64_t t = 1000000;
			struct normalized_coords out = {0};
			for (int i = 0; i < 120; i++) {
				struct device_float_coords in = { dx, 0 };
				out = filter_dispatch(flt, &in, NULL, usec_from_uint64_t(t));
				t += (uint64_t)(dt_ms * 1000);
			}
			printf("finger %6.2f in/s -> pointer %8.4f px/ms  (%7.1f px/s, gain %5.2f px/inch %6.1f)\n",
			       fingers[f], out.x / dt_ms, out.x / dt_ms * 1000, out.x / dx, out.x / dx * dpi);
			filter_destroy(flt);
		}
	}
	return 0;
}
