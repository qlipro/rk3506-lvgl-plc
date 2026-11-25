#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/mman.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

static uint32_t g_fmt = 0;

static int dump_one(int fd, uint32_t fb_id, const char *outpath)
{
    uint32_t w = 0, h = 0, pitch = 0, bpp = 0, handle = 0;
    int have = 0;

    drmModeFB2 *fb2 = drmModeGetFB2(fd, fb_id);
    if (fb2) {
        handle = fb2->handles[0];
        w = fb2->width; h = fb2->height; pitch = fb2->pitches[0];
        g_fmt = fb2->pixel_format;
        bpp = 32;
        printf("  FB2 id=%u %ux%u fmt=%08x handle=%u pitch=%u\n",
               fb2->fb_id, w, h, fb2->pixel_format, handle, pitch);
        drmModeFreeFB2(fb2);
        have = (handle != 0);
    }

    if (!have) {
        drmModeFB *fb = drmModeGetFB(fd, fb_id);
        if (!fb) { fprintf(stderr, "  drmModeGetFB(%u) failed: %s\n", fb_id, strerror(errno)); return -1; }
        handle = fb->handle;
        w = fb->width; h = fb->height; pitch = fb->pitch; bpp = fb->bpp;
        printf("  FB  id=%u %ux%u pitch=%u bpp=%u depth=%u handle=%u\n",
               fb->fb_id, w, h, pitch, bpp, fb->depth, handle);
        drmModeFreeFB(fb);
    }

    if (!handle || !w || !h) { fprintf(stderr, "  no usable buffer (handle=%u)\n", handle); return -1; }

    /* effective bytes-per-pixel from stride (most reliable) */
    uint32_t bytespp = (pitch && w) ? pitch / w : (bpp / 8);
    printf("  bytespp=%u fmt=%08x\n", bytespp, g_fmt);

    int dmafd = -1;
    if (drmPrimeHandleToFD(fd, handle, DRM_CLOEXEC, &dmafd) != 0) {
        fprintf(stderr, "  drmPrimeHandleToFD failed: %s\n", strerror(errno));
        return -1;
    }
    size_t sz = (size_t)pitch * h;
    void *p = mmap(NULL, sz, PROT_READ, MAP_SHARED, dmafd, 0);
    if (p == MAP_FAILED) {
        fprintf(stderr, "  mmap failed: %s\n", strerror(errno));
        close(dmafd);
        return -1;
    }

    FILE *f = fopen(outpath, "wb");
    if (!f) { perror("  fopen"); munmap(p, sz); close(dmafd); return -1; }
    fprintf(f, "P6\n%u %u\n255\n", w, h);
    uint8_t *base = (uint8_t *)p;
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = base + (size_t)y * pitch;
        for (uint32_t x = 0; x < w; x++) {
            uint8_t r, g, b;
            if (bytespp == 4) {
                uint32_t px; memcpy(&px, row + (size_t)x * 4, 4);
                /* XRGB8888/ARGB8888 little-endian: B,G,R,X */
                b = px & 0xff; g = (px >> 8) & 0xff; r = (px >> 16) & 0xff;
            } else if (bytespp == 3) {
                /* BGR888 */
                b = row[(size_t)x * 3 + 0];
                g = row[(size_t)x * 3 + 1];
                r = row[(size_t)x * 3 + 2];
            } else if (bytespp == 2) {
                uint16_t px; memcpy(&px, row + (size_t)x * 2, 2);
                r = (uint8_t)(((px >> 11) & 0x1f) << 3);
                g = (uint8_t)(((px >> 5) & 0x3f) << 2);
                b = (uint8_t)((px & 0x1f) << 3);
            } else { r = g = b = 0; }
            fputc(r, f); fputc(g, f); fputc(b, f);
        }
    }
    fclose(f);
    munmap(p, sz);
    close(dmafd);
    printf("  -> wrote %s (%ux%u, bpp=%u)\n", outpath, w, h, bpp);
    return 0;
}

int main(int argc, char **argv)
{
    const char *out = (argc > 1) ? argv[1] : "/tmp/frame.ppm";
    int fd = open("/dev/dri/card0", O_RDWR);
    if (fd < 0) { perror("open /dev/dri/card0"); return 1; }

    drmModeRes *res = drmModeGetResources(fd);
    if (!res) { perror("drmModeGetResources"); close(fd); return 1; }
    printf("crtcs=%d connectors=%d\n", res->count_crtcs, res->count_connectors);

    for (int i = 0; i < res->count_crtcs; i++) {
        drmModeCrtc *c = drmModeGetCrtc(fd, res->crtcs[i]);
        if (!c) continue;
        printf("CRTC %u buffer_id=%u mode=%ux%u valid=%d\n",
               c->crtc_id, c->buffer_id, c->mode.hdisplay, c->mode.vdisplay, c->mode_valid);
        if (c->buffer_id && dump_one(fd, c->buffer_id, out) == 0) return 0;
        drmModeFreeCrtc(c);
    }

    drmModePlaneRes *pr = drmModeGetPlaneResources(fd);
    if (pr) {
        for (uint32_t i = 0; i < pr->count_planes; i++) {
            drmModePlane *pl = drmModeGetPlane(fd, pr->planes[i]);
            if (!pl) continue;
            printf("PLANE %u crtc=%u fb=%u\n", pl->plane_id, pl->crtc_id, pl->fb_id);
            if (pl->fb_id && pl->crtc_id) {
                if (dump_one(fd, pl->fb_id, out) == 0) return 0;
            }
            drmModeFreePlane(pl);
        }
        drmModeFreePlaneResources(pr);
    }

    fprintf(stderr, "no framebuffer dumped\n");
    return 2;
}
