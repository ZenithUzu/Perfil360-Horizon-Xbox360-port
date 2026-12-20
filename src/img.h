// Images from the atlas (assets.h), drawn as textured quads over what's drawn.
#ifndef PERFIL360_IMG_H
#define PERFIL360_IMG_H

#include <stdbool.h>
#include <stdint.h>

bool img_open(uint32_t target_width, uint32_t target_height);
// Image id at (x, y) pixels, w by h (0 for its own size), times argb (0xFFFFFFFF for as it is).
void img_draw(int id, int x, int y, int w, int h, uint32_t argb);

#endif
