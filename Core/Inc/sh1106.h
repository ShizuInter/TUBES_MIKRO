#ifndef INC_SH1106_H_
#define INC_SH1106_H_

#include "stm32f4xx.h"   /* header CMSIS untuk register, bukan HAL */

/* 1 = chip SH1106 (offset kolom 2) */
#define OLED_SH1106         1

#if OLED_SH1106
#define SH1106_COL_OFFSET  2
#else
#define SH1106_COL_OFFSET  0
#endif

#define SH1106_WIDTH      128
#define SH1106_HEIGHT     64
#define SH1106_I2C_ADDR   (0x3C << 1)   /* 0x3C 7-bit, dikirim sebagai 8-bit */

void sh1106_Init(void);                              /* I2C1 dan inisialisasi OLED */
void sh1106_Fill(uint8_t on);                        /* 0 = hitam, 1 = putih */
void sh1106_SetPixel(uint8_t x, uint8_t y, uint8_t on);
void sh1106_SetCursor(uint8_t x, uint8_t y);
void sh1106_WriteString(const char *str);
void sh1106_UpdateScreen(void);                      /* kirim buffer ke layar */
void sh1106_FireWork(uint32_t seed);                 /* animasi celebration kembang api */
void Delay_ms(uint32_t ms);

#endif /* INC_SH1106_H_ */
