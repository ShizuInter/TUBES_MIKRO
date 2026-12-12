#ifndef INC_SSD1306_H_
#define INC_SSD1306_H_

#include "stm32f4xx.h"   /* header CMSIS untuk register, bukan HAL */

/* 1 = chip SH1106 (offset kolom 2), 0 = chip SSD1306 (offset kolom 0) */
#define OLED_SH1106         1

#if OLED_SH1106
#define SSD1306_COL_OFFSET  2
#else
#define SSD1306_COL_OFFSET  0
#endif

#define SSD1306_WIDTH      128
#define SSD1306_HEIGHT     64
#define SSD1306_I2C_ADDR   (0x3C << 1)   /* 0x3C 7-bit, dikirim sebagai 8-bit */

void ssd1306_Init(void);                              /* I2C1 dan inisialisasi OLED */
void ssd1306_Fill(uint8_t on);                        /* 0 = hitam, 1 = putih */
void ssd1306_SetPixel(uint8_t x, uint8_t y, uint8_t on);
void ssd1306_SetCursor(uint8_t x, uint8_t y);
void ssd1306_WriteString(const char *str);
void ssd1306_UpdateScreen(void);                      /* kirim buffer ke layar */
void ssd1306_FireWork(uint32_t seed);                 /* animasi kembang api */

#endif /* INC_SSD1306_H_ */
