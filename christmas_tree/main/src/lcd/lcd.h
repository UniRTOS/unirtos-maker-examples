#ifndef LCD_H
#define LCD_H

#include <stdbool.h>
#include <stdint.h>

#include "config.h"

/* Fallback defaults: same-named definitions in config.h take precedence */
#ifndef LCD_WIDTH
#define LCD_WIDTH 240
#endif
#ifndef LCD_HEIGHT
#define LCD_HEIGHT 240
#endif
#ifndef LCD_MADCTL
#define LCD_MADCTL 0x00
#endif
#ifndef LCD_X_OFFSET
#define LCD_X_OFFSET 0
#endif
#ifndef LCD_Y_OFFSET
#define LCD_Y_OFFSET 0
#endif
#ifndef LCD_RESET_LOW_MS
#define LCD_RESET_LOW_MS 20
#endif
#ifndef LCD_RESET_RECOVERY_MS
#define LCD_RESET_RECOVERY_MS 120
#endif
#ifndef LCD_BL_PWM_CLK_SRC
#define LCD_BL_PWM_CLK_SRC QOSA_FCLK_SEL_26M
#endif
#ifndef LCD_BL_PWM_PSC
#define LCD_BL_PWM_PSC 25
#endif
#ifndef LCD_BL_PWM_PERIOD
#define LCD_BL_PWM_PERIOD 1000
#endif

/* Pixel bytes sent per qosa_spi_write() (two screen-width rows) */
#define LCD_TX_BUF_SIZE (LCD_WIDTH * 2 * 2)

/**
 * @brief Initialize the LCD module (pins, backlight PWM, SPI, ST7789 panel).
 *
 * Display and backlight stay off afterwards; draw the first frame, then call
 * lcd_display_on() or lcd_set_backlight() to light up, avoiding random GRAM
 * content. May be called repeatedly.
 *
 * @return true when the LCD is ready, false if a critical init step fails.
 */
bool lcd_init(void);

/**
 * @brief Turn the display on (0x29) without changing backlight brightness. No-op when not initialized.
 */
void lcd_display_on(void);

/**
 * @brief Turn the display off (0x28) without changing the backlight PWM state. No-op when not initialized.
 */
void lcd_display_off(void);

/**
 * @brief Set backlight brightness in percent; the first non-zero call also turns the display on.
 *
 * @param percent Brightness percent, 0 = off, 100 = brightest; values above 100 are treated as 100.
 */
void lcd_set_backlight(uint8_t percent);

/**
 * @brief Write w*h RGB565 pixels (row-major) into the rectangle starting at (x,y).
 *
 * @param x Top-left column of the region.
 * @param y Top-left row of the region.
 * @param w Region width (pixels), non-zero and x+w must not exceed LCD_WIDTH.
 * @param h Region height (pixels), non-zero and y+h must not exceed LCD_HEIGHT.
 * @param pixels RGB565 pixel array, at least w*h entries, must not be NULL.
 * @return true on success; false when not initialized, invalid arguments, or SPI failure.
 */
bool lcd_draw(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *pixels);

/**
 * @brief Fill the (x,y,w,h) rectangle with a single RGB565 color.
 *
 * @param x Top-left column of the region.
 * @param y Top-left row of the region.
 * @param w Region width (pixels), non-zero and x+w must not exceed LCD_WIDTH.
 * @param h Region height (pixels), non-zero and y+h must not exceed LCD_HEIGHT.
 * @param color RGB565 color (e.g. 0xF800 red, 0x07E0 green, 0x001F blue).
 * @return true on success; false when not initialized, invalid arguments, or SPI failure.
 */
bool lcd_fill(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);

/**
 * @brief Fill the whole screen with one color (clear); pass 0x0000 for black.
 *
 * @param color RGB565 color.
 * @return true on success; false when not initialized or SPI failure.
 */
bool lcd_clear(uint16_t color);

/**
 * @brief Draw one character at (x,y) (height 24, width per glyph: CJK 24 / digits 12).
 *
 * @param x Top-left column; x + glyph width must not exceed LCD_WIDTH.
 * @param y Top-left row; y+24 must not exceed LCD_HEIGHT.
 * @param ch Unicode code point (e.g. 0x6E29, 0x0030 for digit 0).
 * @param fg Foreground (stroke) color, RGB565.
 * @param bg Background color, RGB565.
 * @return true on success; false when the glyph is missing, invalid arguments, or SPI failure.
 */
bool lcd_draw_char(uint16_t x, uint16_t y, uint32_t ch, uint16_t fg, uint16_t bg);

/**
 * @brief Draw one line of UTF-8 text from (x,y), advancing by each glyph's actual width (CJK 24 / digits 12).
 *
 * Supports the CJK characters/symbols/digits in the font; missing characters
 * render as a space with a warning log. Stops and returns false at the right edge.
 *
 * @param x Starting column.
 * @param y Starting row; y+24 must not exceed LCD_HEIGHT.
 * @param utf8 UTF-8 string, must not be NULL.
 * @param fg Foreground color, RGB565.
 * @param bg Background color, RGB565.
 * @return true when the whole line was drawn; false if any character failed or clipped.
 */
bool lcd_draw_string(uint16_t x, uint16_t y, const char *utf8, uint16_t fg, uint16_t bg);

/**
 * @brief Compute the rendered pixel width of a UTF-8 string with the current font (sum of proportional widths).
 *
 * @param utf8 UTF-8 string.
 * @return Pixel width.
 */
uint16_t lcd_string_width(const char *utf8);

/**
 * @brief Draw an arbitrary-size monochrome bitmap (row-major, (w+7)/8 bytes per row, MSB leftmost).
 *
 * @param x Top-left column.
 * @param y Top-left row.
 * @param w Bitmap width (pixels).
 * @param h Bitmap height (pixels).
 * @param bitmap Bitmap data, h * ((w+7)/8) bytes.
 * @param fg Foreground color (set pixels).
 * @param bg Background color.
 * @return true on success; false on invalid arguments or SPI failure.
 */
bool lcd_draw_bitmap(uint16_t x, uint16_t y, uint16_t w, uint16_t h,
                     const uint8_t *bitmap, uint16_t fg, uint16_t bg);

/**
 * @brief Create the LCD display task (draws the UI, then blocks on temp/humidity events to refresh; created only once).
 */
void lcd_app_start(void);

#endif /* LCD_H */
