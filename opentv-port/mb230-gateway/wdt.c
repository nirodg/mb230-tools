/* mb230-gateway/wdt.c — platform watchdog (PLAT_WDT) keeper for the Vestel MB230.
 *
 * Reverse-engineered from libNDAL_EX.so NDAL_VideoExt_STBC_FreshWDT and verified
 * on-device (see .session-guardian/CURRENT_STATE.md):
 *
 *   ioctl(fd, 0xc0185647 (G_EXT_CTRLS), {
 *       ctrl_class = 0x0f170000, count = 1,
 *       controls = [{ id = 0x0f170f0e (FreshWDT), size = 1, ptr -> 0 }]
 *   })
 *
 * on /dev/video28 (the real STBC node — /dev/ntkstbc and /dev/ndp_hwmem accept
 * the control but do NOT hold the WDT). Kicking it here keeps the kernel's
 * [PLAT_WDT] fed so the TV does not reset while OpenTV runs; this is the
 * replacement for aurora's own kick, needed for T6 (no stock ELF).
 *
 * The launcher calls gw_wdt_kick() ~1/s from its main loop (main.c). The fd is
 * opened lazily on first kick and kept open for the life of the process.
 */
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/ioctl.h>
#include "gateway/gateway.h"

typedef unsigned int u32;
typedef int s32;

/* v4l2_ext_control (20 bytes, standard __packed layout). */
struct v4l2_ext_control {
	u32 id; u32 size; u32 reserved2[1];
	union { s32 value; long long value64; void *ptr; };
};
/* v4l2_ext_controls (24 bytes, modern layout with request_fd). */
struct v4l2_ext_controls {
	u32 ctrl_class; u32 count; u32 error_idx; s32 request_fd;
	u32 reserved[1]; struct v4l2_ext_control *controls;
};

#define G_EXT_CTRLS    0xc0185647u   /* _IOWR('V', 71, 24) */
#define STBC_FRESH_WDT 0x0f170f0eu
#define STBC_CLASS     0x0f170000u
#define WDT_DEV        "/dev/video28"

static int wdt_fd = -1;

void gw_wdt_kick(void)
{
	if (wdt_fd < 0) {
		wdt_fd = open(WDT_DEV, O_RDWR | O_NONBLOCK);
		if (wdt_fd < 0) {
			fprintf(stderr, "otv: wdt: open %s: %s\n", WDT_DEV,
				strerror(errno));
			return;
		}
		fprintf(stderr, "otv: wdt: %s opened (fd %d)\n", WDT_DEV, wdt_fd);
	}

	unsigned char val = 0;
	struct v4l2_ext_control c; memset(&c, 0, sizeof(c));
	c.id = STBC_FRESH_WDT; c.size = 1; c.ptr = &val;
	struct v4l2_ext_controls ec; memset(&ec, 0, sizeof(ec));
	ec.ctrl_class = STBC_CLASS; ec.count = 1; ec.controls = &c;
	if (ioctl(wdt_fd, G_EXT_CTRLS, &ec) != 0)
		fprintf(stderr, "otv: wdt: kick failed: %s\n", strerror(errno));
}
