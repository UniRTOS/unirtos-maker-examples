#ifndef TREE_IMG_H
#define TREE_IMG_H

#include <stdint.h>

/* 80x120 Christmas tree: top star + 4 canopy tiers with ornament dots + trunk/base + surrounding snow dots.
 * Row-major, 10 bytes/row, MSB is the leftmost pixel. */
#define TREE_IMG_WIDTH     80
#define TREE_IMG_HEIGHT    120
#define TREE_IMG_ROW_BYTES ((TREE_IMG_WIDTH + 7) / 8)

extern const uint8_t tree_img_bitmap[TREE_IMG_HEIGHT * TREE_IMG_ROW_BYTES];

#endif /* TREE_IMG_H */
