#include "ssd1306.h"
#include <string.h>

static I2C_HandleTypeDef *oled_i2c;
static uint8_t buffer[SSD1306_WIDTH * SSD1306_HEIGHT / 8];   /* 1024 byte */
static uint8_t cursor_x = 0;
static uint8_t cursor_y = 0;

/* Partikel untuk efek kembang api */
typedef struct {
    int16_t x, y;      /* posisi dalam satuan 1/16 piksel */
    int16_t vx, vy;    /* kecepatan dalam satuan 1/16 piksel per frame */
    uint8_t life;      /* sisa frame hidup */
} FwParticle;

#define FW_PARTICLES  12
#define FW_FRAMES     30

/* Font 5x7: spasi, 0-9, A-Z. Tiap karakter 5 kolom, bit0 = piksel paling atas */
static const uint8_t font5x7[37][5] = {
    {0x00,0x00,0x00,0x00,0x00},  /* ' ' */
    {0x3E,0x51,0x49,0x45,0x3E},  /* '0' */
    {0x00,0x42,0x7F,0x40,0x00},  /* '1' */
    {0x42,0x61,0x51,0x49,0x46},  /* '2' */
    {0x21,0x41,0x45,0x4B,0x31},  /* '3' */
    {0x18,0x14,0x12,0x7F,0x10},  /* '4' */
    {0x27,0x45,0x45,0x45,0x39},  /* '5' */
    {0x3C,0x4A,0x49,0x49,0x30},  /* '6' */
    {0x01,0x71,0x09,0x05,0x03},  /* '7' */
    {0x36,0x49,0x49,0x49,0x36},  /* '8' */
    {0x06,0x49,0x49,0x29,0x1E},  /* '9' */
    {0x7E,0x11,0x11,0x11,0x7E},  /* 'A' */
    {0x7F,0x49,0x49,0x49,0x36},  /* 'B' */
    {0x3E,0x41,0x41,0x41,0x22},  /* 'C' */
    {0x7F,0x41,0x41,0x22,0x1C},  /* 'D' */
    {0x7F,0x49,0x49,0x49,0x41},  /* 'E' */
    {0x7F,0x09,0x09,0x09,0x01},  /* 'F' */
    {0x3E,0x41,0x49,0x49,0x7A},  /* 'G' */
    {0x7F,0x08,0x08,0x08,0x7F},  /* 'H' */
    {0x00,0x41,0x7F,0x41,0x00},  /* 'I' */
    {0x20,0x40,0x41,0x3F,0x01},  /* 'J' */
    {0x7F,0x08,0x14,0x22,0x41},  /* 'K' */
    {0x7F,0x40,0x40,0x40,0x40},  /* 'L' */
    {0x7F,0x02,0x0C,0x02,0x7F},  /* 'M' */
    {0x7F,0x04,0x08,0x10,0x7F},  /* 'N' */
    {0x3E,0x41,0x41,0x41,0x3E},  /* 'O' */
    {0x7F,0x09,0x09,0x09,0x06},  /* 'P' */
    {0x3E,0x41,0x51,0x21,0x5E},  /* 'Q' */
    {0x7F,0x09,0x19,0x29,0x46},  /* 'R' */
    {0x46,0x49,0x49,0x49,0x31},  /* 'S' */
    {0x01,0x01,0x7F,0x01,0x01},  /* 'T' */
    {0x3F,0x40,0x40,0x40,0x3F},  /* 'U' */
    {0x1F,0x20,0x40,0x20,0x1F},  /* 'V' */
    {0x3F,0x40,0x38,0x40,0x3F},  /* 'W' */
    {0x63,0x14,0x08,0x14,0x63},  /* 'X' */
    {0x07,0x08,0x70,0x08,0x07},  /* 'Y' */
    {0x61,0x51,0x49,0x45,0x43},  /* 'Z' */
};

/* Kirim satu byte perintah (control byte 0x00) */
static void WriteCmd(uint8_t cmd)
{
    HAL_I2C_Mem_Write(oled_i2c, SSD1306_I2C_ADDR, 0x00, I2C_MEMADD_SIZE_8BIT, &cmd, 1, 100);
}

/* Kirim banyak byte data (control byte 0x40) */
static void WriteData(uint8_t *data, uint16_t len)
{
    HAL_I2C_Mem_Write(oled_i2c, SSD1306_I2C_ADDR, 0x40, I2C_MEMADD_SIZE_8BIT, data, len, 1000);
}

void ssd1306_Init(I2C_HandleTypeDef *hi2c)
{
    oled_i2c = hi2c;
    HAL_Delay(100);   /* beri waktu supaya tegangan stabil */

    static const uint8_t init_cmd[] = {
        0xAE,        /* display OFF */
        0xD5, 0x80,  /* clock divide ratio / frekuensi osilator */
        0xA8, 0x3F,  /* multiplex ratio: 64 baris */
        0xD3, 0x00,  /* display offset: 0 */
        0x40,        /* start line: 0 */
#if OLED_SH1106
        0xAD, 0x8B,  /* DC-DC converter ON (versi SH1106) */
#else
        0x8D, 0x14,  /* charge pump ON (versi SSD1306) */
#endif
        0xA1,        /* segment remap */
        0xC8,        /* COM output scan direction */
        0xDA, 0x12,  /* konfigurasi COM pin untuk 128x64 */
        0x81, 0xCF,  /* kontras */
        0xD9, 0xF1,  /* pre-charge period */
        0xDB, 0x40,  /* VCOMH deselect level */
        0xA4,        /* tampilkan isi RAM */
        0xA6,        /* normal (bukan inverse) */
        0x2E,        /* scroll OFF */
        0xAF         /* display ON */
    };

    for (size_t i = 0; i < sizeof(init_cmd); i++) {
        WriteCmd(init_cmd[i]);
    }

    ssd1306_Fill(0);
    ssd1306_UpdateScreen();
}

void ssd1306_Fill(uint8_t on)
{
    memset(buffer, on ? 0xFF : 0x00, sizeof(buffer));
}

void ssd1306_SetPixel(uint8_t x, uint8_t y, uint8_t on)
{
    if (x >= SSD1306_WIDTH || y >= SSD1306_HEIGHT) return;

    uint16_t index = x + (y / 8) * SSD1306_WIDTH;
    uint8_t  bit   = 1 << (y % 8);

    if (on) buffer[index] |= bit;
    else    buffer[index] &= ~bit;
}

void ssd1306_SetCursor(uint8_t x, uint8_t y)
{
    cursor_x = x;
    cursor_y = y;
}

static const uint8_t *GetGlyph(char c)
{
    if (c >= 'a' && c <= 'z') c -= 32;          /* huruf kecil dijadikan kapital */
    if (c == ' ')             return font5x7[0];
    if (c >= '0' && c <= '9') return font5x7[1 + (c - '0')];
    if (c >= 'A' && c <= 'Z') return font5x7[11 + (c - 'A')];
    return font5x7[0];
}

static void WriteChar(char c)
{
    const uint8_t *glyph = GetGlyph(c);

    for (uint8_t col = 0; col < 5; col++) {
        for (uint8_t row = 0; row < 7; row++) {
            ssd1306_SetPixel(cursor_x + col, cursor_y + row, (glyph[col] >> row) & 0x01);
        }
    }
    cursor_x += 6;   /* 5 kolom huruf + 1 kolom spasi */
}

void ssd1306_WriteString(const char *str)
{
    while (*str) {
        if (cursor_x + 6 > SSD1306_WIDTH) {   /* pindah baris jika sudah penuh */
            cursor_x = 0;
            cursor_y += 8;
        }
        WriteChar(*str++);
    }
}

void ssd1306_UpdateScreen(void)
{
    for (uint8_t page = 0; page < SSD1306_HEIGHT / 8; page++) {
        WriteCmd(0xB0 | page);                          /* pilih halaman */
        WriteCmd(0x00 | (SSD1306_COL_OFFSET & 0x0F));   /* kolom rendah */
        WriteCmd(0x10 | (SSD1306_COL_OFFSET >> 4));     /* kolom tinggi */
        WriteData(&buffer[page * SSD1306_WIDTH], SSD1306_WIDTH);
    }
}

void ssd1306_FireWork(void)
{
    /* Arah 12 sudut (30 derajat per langkah), dikali 16 (fixed point) */
    static const int8_t dir_cos[FW_PARTICLES] = { 16, 14,  8,  0, -8,-14,-16,-14, -8,  0,  8, 14};
    static const int8_t dir_sin[FW_PARTICLES] = {  0,  8, 14, 16, 14,  8,  0, -8,-14,-16,-14, -8};

    FwParticle p[FW_PARTICLES];

    /* Posisi ledakan acak sederhana dari tick timer */
    uint8_t cx      = 16 + (HAL_GetTick() % (SSD1306_WIDTH - 32));
    uint8_t burst_y = 14 + (HAL_GetTick() % 20);

    /* Fase 1: roket naik dari bawah layar */
    for (int16_t y = SSD1306_HEIGHT - 1; y >= burst_y; y -= 3) {
        ssd1306_Fill(0);
        ssd1306_SetPixel(cx, y, 1);
        ssd1306_SetPixel(cx, y + 1, 1);   /* ekor roket */
        ssd1306_UpdateScreen();
        HAL_Delay(15);
    }

    /* Inisialisasi partikel ledakan */
    for (uint8_t i = 0; i < FW_PARTICLES; i++) {
        p[i].x    = (int16_t)cx << 4;
        p[i].y    = (int16_t)burst_y << 4;
        p[i].vx   = dir_cos[i] * 2;       /* sekitar 2 piksel per frame */
        p[i].vy   = dir_sin[i] * 2;
        p[i].life = 18 + (i % 4) * 2;     /* umur bervariasi */
    }

    /* Fase 2: partikel menyebar dan jatuh karena gravitasi */
    for (uint8_t f = 0; f < FW_FRAMES; f++) {
        ssd1306_Fill(0);

        for (uint8_t i = 0; i < FW_PARTICLES; i++) {
            if (p[i].life == 0) continue;

            p[i].life--;
            p[i].x += p[i].vx;
            p[i].y += p[i].vy;
            p[i].vy += 2;                 /* gravitasi */

            int16_t px = p[i].x >> 4;
            int16_t py = p[i].y >> 4;

            if (px < 0 || px >= SSD1306_WIDTH || py < 0 || py >= SSD1306_HEIGHT) continue;

            /* Efek pudar: saat hampir habis, partikel berkedip */
            if (p[i].life > 6 || (p[i].life & 1)) {
                ssd1306_SetPixel((uint8_t)px, (uint8_t)py, 1);
            }
        }

        ssd1306_UpdateScreen();
        HAL_Delay(40);
    }

    /* Bersihkan layar setelah selesai */
    ssd1306_Fill(0);
    ssd1306_UpdateScreen();
}
