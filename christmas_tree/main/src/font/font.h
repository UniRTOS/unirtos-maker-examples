#ifndef FONT_H
#define FONT_H

#include <stdint.h>

/* Proportional-width monochrome glyphs, two heights:
 * - Body 24 rows (proportional ASCII, digits fixed 12; degree-C/percent/sun 24 wide)
 * - Title glyphs in 32-row cells (28px ink + padding, only the characters the
 *   title needs, proportional width)
 * Row-major, MSB of each byte is the leftmost pixel; bitmap sized for the max glyph. */
#define FONT_HEIGHT    24
#define FONT_MAX_WIDTH 32
#define FONT_ROW_BYTES ((FONT_MAX_WIDTH + 7) / 8)
#define FONT_BYTES     (32 * FONT_ROW_BYTES)

/* Half-width digit glyph width (digit containers are sized from this) */
#define FONT_DIGIT_WIDTH 12

typedef struct {
    uint32_t codepoint;           /* Unicode code point */
    uint8_t  width;               /* Actual pixel width (proportional) */
    uint8_t  height;              /* Glyph height: 24 or 32 */
    uint8_t  bitmap[FONT_BYTES];  /* Bitmap data, bytes per row = (width+7)/8 */
} font_glyph_t;

/**
 * @brief Look up a glyph by Unicode code point.
 *
 * The font only contains the characters this project needs: CJK labels,
 * colon, degree-C, percent, space (24 wide) and digits 0~9, dash - (12 wide).
 *
 * @param codepoint Unicode code point (e.g. 0x6E29, 0x0030 for digit 0).
 * @return Glyph pointer; NULL for characters not in the font.
 */
const font_glyph_t *font_get(uint32_t codepoint);

/**
 * @brief Look up a title glyph by Unicode code point (32-row cells, 28px ink; only title characters).
 *
 * @param codepoint Unicode code point.
 * @return Glyph pointer; NULL if not included.
 */
const font_glyph_t *font28_get(uint32_t codepoint);

#endif /* FONT_H */
