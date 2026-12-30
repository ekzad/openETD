#ifndef OPENETD_FB_H
#define OPENETD_FB_H

#include <stddef.h>
#include <stdint.h>
#include "limine.h"

typedef struct {
    uintptr_t address;
    uint32_t  width;
    uint32_t  height;
    uint32_t  pitch;
    uint16_t  bpp;
    uint8_t   red_mask_size;
    uint8_t   red_mask_shift;
    uint8_t   green_mask_size;
    uint8_t   green_mask_shift;
    uint8_t   blue_mask_size;
    uint8_t   blue_mask_shift;
} openetd_fb_t;

extern volatile struct limine_framebuffer_request openetd_fb_request;

static inline int openetd_fb_acquire(openetd_fb_t *out) {
    if (out == NULL) return 0;

    volatile struct limine_framebuffer_response *resp = openetd_fb_request.response;
    if (resp == NULL || resp->framebuffer_count == 0 || resp->framebuffers == NULL) {
        return 0;
    }

    struct limine_framebuffer *fb = resp->framebuffers[0];
    if (fb == NULL || fb->address == NULL || fb->width == 0 || fb->height == 0 || fb->bpp < 16) {
        return 0;
    }

    uint64_t bytes_per_pixel = (uint64_t)(fb->bpp / 8u);
    if (bytes_per_pixel < 2 || bytes_per_pixel > 4) return 0;
    if (fb->width > UINT64_MAX / bytes_per_pixel) return 0;
    if (fb->pitch < fb->width * bytes_per_pixel) return 0;
    if (fb->width > UINT32_MAX || fb->height > UINT32_MAX || fb->pitch > UINT32_MAX) return 0;
    if (fb->pitch == 0 || fb->height > SIZE_MAX / fb->pitch) return 0;

    out->address          = (uintptr_t)fb->address;
    out->width            = (uint32_t)fb->width;
    out->height           = (uint32_t)fb->height;
    out->pitch            = (uint32_t)fb->pitch;
    out->bpp              = (uint16_t)fb->bpp;
    out->red_mask_size    = fb->red_mask_size;
    out->red_mask_shift   = fb->red_mask_shift;
    out->green_mask_size  = fb->green_mask_size;
    out->green_mask_shift = fb->green_mask_shift;
    out->blue_mask_size   = fb->blue_mask_size;
    out->blue_mask_shift  = fb->blue_mask_shift;
    return 1;
}

static inline uint32_t openetd_fb_pack_channel(uint8_t val, uint8_t size, uint8_t shift) {
    if (size == 0 || shift >= 32) return 0;
    uint32_t max_val = (size >= 32) ? 0xFFFFFFFFu : ((1u << size) - 1u);
    uint32_t scaled  = ((uint32_t)val * max_val + 127u) / 255u;
    return scaled << shift;
}

static inline uint32_t openetd_fb_pack_rgb(const openetd_fb_t *fb, uint8_t r, uint8_t g, uint8_t b) {
    if (fb == NULL) return 0;
    return openetd_fb_pack_channel(r, fb->red_mask_size,   fb->red_mask_shift) |
           openetd_fb_pack_channel(g, fb->green_mask_size, fb->green_mask_shift) |
           openetd_fb_pack_channel(b, fb->blue_mask_size,  fb->blue_mask_shift);
}

#endif
