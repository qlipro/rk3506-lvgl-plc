#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static int fd = -1;
static uint32_t fb_id = 0;
static void *map = NULL;
static size_t map_size = 0;
static drmModeRes *res = NULL;
static drmModeConnector *conn = NULL;
static uint32_t dumb_handle = 0;

static void cleanup(void)
{
    if (fb_id) drmModeRmFB(fd, fb_id);
    if (map && map_size) munmap(map, map_size);
    if (dumb_handle) {
        struct drm_mode_destroy_dumb d = { .handle = dumb_handle };
        ioctl(fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d);
    }
    if (conn) drmModeFreeConnector(conn);
    if (res) drmModeFreeResources(res);
    if (fd >= 0) { drmDropMaster(fd); close(fd); }
}

int main(int argc, char **argv)
{
    int secs = argc > 1 ? atoi(argv[1]) : 120;
    int bpp = 32;

    fd = open("/dev/dri/card0", O_RDWR);
    if (fd < 0) { perror("open /dev/dri/card0"); return 1; }
    if (drmSetMaster(fd) != 0)
        fprintf(stderr, "drmSetMaster: %s\n", strerror(errno));

    res = drmModeGetResources(fd);
    if (!res) { perror("drmModeGetResources"); return 1; }

    for (int i = 0; i < res->count_connectors; i++) {
        drmModeConnector *c = drmModeGetConnector(fd, res->connectors[i]);
        if (!c) continue;
        if (c->connection == DRM_MODE_CONNECTED && c->count_modes > 0) { conn = c; break; }
        drmModeFreeConnector(c);
    }
    if (!conn) { fprintf(stderr, "no connected connector\n"); return 1; }

    drmModeModeInfo mode = conn->modes[0];
    uint32_t crtc_id = 0;
    for (int i = 0; i < res->count_encoders; i++) {
        drmModeEncoder *e = drmModeGetEncoder(fd, res->encoders[i]);
        if (!e) continue;
        if (e->encoder_id == conn->encoder_id) { crtc_id = e->crtc_id; drmModeFreeEncoder(e); break; }
        drmModeFreeEncoder(e);
    }
    if (!crtc_id && res->count_crtcs) crtc_id = res->crtcs[0];

    printf("connector=%u mode=%dx%d crtc=%u\n",
           conn->connector_id, mode.hdisplay, mode.vdisplay, crtc_id);

    struct drm_mode_create_dumb creq;
    memset(&creq, 0, sizeof(creq));
    creq.width = mode.hdisplay;
    creq.height = mode.vdisplay;
    creq.bpp = bpp;
    if (ioctl(fd, DRM_IOCTL_MODE_CREATE_DUMB, &creq) != 0) {
        perror("CREATE_DUMB"); return 1;
    }
    dumb_handle = creq.handle;
    printf("dumb handle=%u pitch=%u size=%u bpp=%u\n", creq.handle, creq.pitch, creq.size, bpp);

    struct drm_mode_map_dumb mreq;
    memset(&mreq, 0, sizeof(mreq));
    mreq.handle = creq.handle;
    if (ioctl(fd, DRM_IOCTL_MODE_MAP_DUMB, &mreq) != 0) { perror("MAP_DUMB"); return 1; }
    map_size = creq.size;
    map = mmap(NULL, creq.size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, mreq.offset);
    if (map == MAP_FAILED) { perror("mmap"); return 1; }

    /* XRGB8888 test pattern: 8 vertical color bars + top/bottom gradient marks */
    uint8_t *p = (uint8_t *)map;
    for (uint32_t y = 0; y < mode.vdisplay; y++) {
        uint8_t *row = p + (size_t)y * creq.pitch;
        for (uint32_t x = 0; x < mode.hdisplay; x++) {
            int bar = (int)((uint64_t)x * 8 / mode.hdisplay);
            uint8_t r, g, b;
            switch (bar) {
            case 0: r = 255; g = 255; b = 255; break; /* white */
            case 1: r = 255; g = 255; b = 0;   break; /* yellow */
            case 2: r = 0;   g = 255; b = 255; break; /* cyan */
            case 3: r = 0;   g = 255; b = 0;   break; /* green */
            case 4: r = 255; g = 0;   b = 255; break; /* magenta */
            case 5: r = 255; g = 0;   b = 0;   break; /* red */
            case 6: r = 0;   g = 0;   b = 255; break; /* blue */
            default: r = 0; g = 0; b = 0; break;     /* black */
            }
            /* 顶部 40 行做白色边框，便于确认整屏点亮 */
            if (y < 40 || y >= mode.vdisplay - 40) { r = g = b = 255; }
            uint8_t *px = row + (size_t)x * 4;
            px[0] = b; px[1] = g; px[2] = r; px[3] = 0;
        }
    }

    if (drmModeAddFB(fd, mode.hdisplay, mode.vdisplay, 24, 32, creq.pitch, creq.handle, &fb_id) != 0) {
        perror("drmModeAddFB"); return 1;
    }
    if (drmModeSetCrtc(fd, crtc_id, fb_id, 0, 0, &conn->connector_id, 1, &mode) != 0) {
        perror("drmModeSetCrtc"); return 1;
    }

    printf("PATTERN ON (holding %d s)\n", secs);
    fflush(stdout);
    sleep(secs);
    printf("done, restoring\n");
    cleanup();
    return 0;
}
