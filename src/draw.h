/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef DRAW_H
#define DRAW_H

#include <stdint.h>

/* 0xAARRGGBB, straight alpha */
typedef struct { unsigned w, h; uint32_t *px; } rgba_image_t;

/* Frame pixels are 0x00RRGGBB; pitch is the row stride in pixels. */
void draw_clear(uint32_t *fb, unsigned w, unsigned h, unsigned pitch, uint32_t rgb);
/* Darkens an ellipse: opacity at the centre, fading to 0 at the rim. */
void draw_shadow(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                 int cx, int cy, int rx, int ry, float opacity);
/* Nearest-neighbour scale into [cx-dw/2, cx+dw/2) x [bottom_y-dh, bottom_y), alpha blended, clipped. */
void draw_blit_scaled(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                      const rgba_image_t *img, int cx, int bottom_y, int dw, int dh);
/* Orange traffic cone, size x size. Mallocs out->px; 0 ok, -1 ENOMEM. */
int  draw_fallback_cone(rgba_image_t *out, unsigned size);

#endif
