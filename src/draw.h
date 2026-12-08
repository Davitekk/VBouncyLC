/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef DRAW_H
#define DRAW_H

#include <stdint.h>

/* 0xAARRGGBB, straight alpha */
typedef struct { unsigned w, h; uint32_t *px; } rgba_image_t;

/* Frame pixels are 0x00RRGGBB; pitch is the row stride in pixels. */
void draw_clear(uint32_t *fb, unsigned w, unsigned h, unsigned pitch, uint32_t rgb);
/* Orange traffic cone, size x size. Mallocs out->px; 0 ok, -1 ENOMEM. */
int  draw_fallback_cone(rgba_image_t *out, unsigned size);

/* Bilinear, alpha-blended, clipped. (bx,by) = base centre in frame px; the image's bottom-centre
   maps there, height dh upward, width dw; rotated by angle (radians, <0 leans left) about (bx,by). */
void draw_blit_rotated(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                       const rgba_image_t *img, float bx, float by, float dw, float dh, float angle);
/* One placement for draw_blit_blur, as in draw_blit_rotated. */
typedef struct { float bx, by, dw, dh, angle; } blit_pose_t;
/* Motion blur: draws the average of n placements (imgs[i] at poses[i]), each
   weighted 1/n, alpha-blended over fb. 0 ok (or nothing to draw), -1 ENOMEM. */
int  draw_blit_blur(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                    const rgba_image_t *const *imgs, const blit_pose_t *poses, int n,
                    const float *cm);
/* As draw_blit_rotated, with the image's colours multiplied by the 3x3 matrix cm
   (row-major, rgb; NULL = unchanged). Also accepted by draw_blit_blur. */
void draw_blit_rotated_cm(uint32_t *fb, unsigned w, unsigned h, unsigned pitch,
                          const rgba_image_t *img, float bx, float by, float dw, float dh,
                          float angle, const float *cm);
/* Hue rotation by `turns` of the colour wheel (0..1), keeping brightness: greys stay. */
void draw_hue_matrix(float turns, float m[9]);
int  image_crop_alpha(rgba_image_t *img);                 /* crop to alpha>=8 bbox; 0 ok, -1 ENOMEM/empty */
int  image_downscale_box(rgba_image_t *img, unsigned h);  /* box filter (premultiplied) to height h, keep aspect; no-op if img->h <= h */

#endif
