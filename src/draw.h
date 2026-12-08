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

/* Bilinear, alpha-blended, clipped. (bx,by) = base centre in frame px; the image's bottom-centre
   maps there, height dh upward, width dw; rotated by angle (radians, <0 leans left) about (bx,by). */
void draw_blit_rotated(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                       const rgba_image_t *img, float bx, float by, float dw, float dh, float angle);
int  image_crop_alpha(rgba_image_t *img);                 /* crop to alpha>=8 bbox; 0 ok, -1 ENOMEM/empty */
int  image_downscale_box(rgba_image_t *img, unsigned h);  /* box filter (premultiplied) to height h, keep aspect; no-op if img->h <= h */

#endif
