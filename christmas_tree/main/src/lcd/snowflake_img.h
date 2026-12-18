#ifndef SNOWFLAKE_IMG_H
#define SNOWFLAKE_IMG_H

#include <stdint.h>

/* 9x9 six-arm line snowflake (with tip barbs), row-major, 2 bytes/row, MSB is the leftmost pixel */
#define SNOWFLAKE_W         9
#define SNOWFLAKE_H         9
#define SNOWFLAKE_ROW_BYTES 2

extern const uint8_t snowflake_bitmap[SNOWFLAKE_H * SNOWFLAKE_ROW_BYTES];

#endif /* SNOWFLAKE_IMG_H */
