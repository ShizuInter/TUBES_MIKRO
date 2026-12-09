/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file           : main.c
  * @brief          : Main program body
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2026 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */
/* Includes ------------------------------------------------------------------*/
#include "main.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "ssd1306.h"
#include <stddef.h>   /* NULL */
#include <stdio.h>    /* snprintf */
#include <string.h>   /* memcpy */
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
I2C_HandleTypeDef hi2c1;

/* USER CODE BEGIN PV */

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
void SystemClock_Config(void);
static void MX_GPIO_Init(void);
static void MX_I2C1_Init(void);
/* USER CODE BEGIN PFP */

/* USER CODE END PFP */

/* Private user code ---------------------------------------------------------*/
/* USER CODE BEGIN 0 */

/* ---------- Konfigurasi permainan ---------- */
#define DEBOUNCE_MS        30      /* waktu stabil sebelum tombol dianggap ditekan */
#define COUNTDOWN_MS       30000   /* waktu menjawab tiap soal */
#define WIN_FEEDBACK_MS    1000    /* lama buzzer saat jawaban benar */
#define LOSE_FEEDBACK_MS   1500    /* lama buzzer saat jawaban salah */
#define TOTAL_QUESTIONS    10
#define MAX_LEVEL          5
#define OLED_COLS          (SSD1306_WIDTH / 6)   /* 21 karakter per baris */

/* ---------- Tipe data ---------- */
typedef enum {
    STATE_IDLE,
    STATE_PLAYING,
    STATE_WIN,
    STATE_LOSE
} GameState;

typedef struct {
    const char *text;
    uint8_t     answer;      /* 1 = TRUE (A2), 0 = FALSE (A1) */
} Question;

typedef struct {
    uint32_t on_ms;          /* lama bunyi */
    uint32_t off_ms;         /* lama diam (0 = bunyi terus) */
} BuzzerPattern;

typedef struct {
    GPIO_TypeDef *port;
    uint16_t      pin;
    uint8_t       stable;       /* status setelah debounce: 1 = ditekan */
    uint8_t       raw_last;     /* pembacaan terakhir */
    uint32_t      change_time;  /* kapan pembacaan terakhir berubah */
    uint8_t       press_event;  /* 1 = baru ditekan, dibaca sekali */
} Button;

/* ---------- Bank soal: 5 soal per level ---------- */
/* Hanya huruf A-Z, angka, dan spasi. Font tidak punya tanda baca. */
static const Question QUESTIONS[TOTAL_QUESTIONS] = {
    /* Level 1 */
    { "The Sun is a star.",               1 },
    { "Hewan Bernafas Dengan Izin Tuhan",          1 },
    /* Level 2 */
    { "PENYU ADALAH HEWAN MAMALIA",               0 },
    { "TULANG RUSUK MANUSIA ADA 12 PASANG",       1 },
    /* Level 3 */
    { "AIR TERDIRI DARI HIDROGEN DAN OKSIGEN",    1 },
    { "JANTUNG MANUSIA MEMILIKI TIGA BILIK",      0 },
    /* Level 4 */
    { "CAHAYA MATAHARI BUTUH SEKITAR 8 MENIT KE BUMI", 1 },
    { "ROMA ADALAH IBU KOTA JERMAN",              0 },
    /* Level 5 */
    { "ProjectMoon is responsible for the Fate visual novel series", 0 },
    { "Lei Heng is the goat?",     1 },
};

/* ---------- Variabel global ---------- */
/* A2 = TRUE, LED PA4. A1 = FALSE, LED PA5 */
static Button btn_true  = { .port = GPIOA, .pin = GPIO_PIN_2 };
static Button btn_false = { .port = GPIOA, .pin = GPIO_PIN_1 };

static const BuzzerPattern PATTERN_WIN  = { 1, 0 };       /* bunyi terus menerus */
static const BuzzerPattern PATTERN_LOSE = { 100, 100 };   /* putus-putus */

static GameState   game_state = STATE_IDLE;
static uint8_t     streak = 0;
static uint8_t     level  = 1;
static uint32_t    state_start = 0;   /* waktu masuk state saat ini */
static const char *msg = "TEKAN A1 ATAU A2 UNTUK MULAI";

static uint32_t buzzer_timer = 0;
static uint8_t  buzzer_state = 0;

static uint8_t  need_redraw = 1;
static uint32_t last_sec = 0xFFFFFFFFUL;

/* ---------- Buzzer (tanpa HAL_Delay) ---------- */
static void Buzzer_Update(const BuzzerPattern *p)
{
    uint32_t now = HAL_GetTick();

    if (p == NULL)
    {
        HAL_GPIO_WritePin(GPIOA, GPIO_PIN_11, GPIO_PIN_RESET);
        buzzer_state = 0;
        buzzer_timer = now;
        return;
    }

    if (p->off_ms == 0)
    {
        HAL_GPIO_WritePin(GPIOA, GPIO_PIN_11, GPIO_PIN_SET);
        return;
    }

    uint32_t limit = buzzer_state ? p->on_ms : p->off_ms;
    if ((now - buzzer_timer) >= limit)
    {
        buzzer_timer = now;
        buzzer_state = !buzzer_state;
        HAL_GPIO_WritePin(GPIOA, GPIO_PIN_11,
                          buzzer_state ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }
}

/* ---------- Tombol dengan debounce ---------- */
static void Button_Update(Button *b)
{
    uint8_t  raw = (HAL_GPIO_ReadPin(b->port, b->pin) == GPIO_PIN_RESET);  /* 1 = ditekan */
    uint32_t now = HAL_GetTick();

    if (raw != b->raw_last)
    {
        b->raw_last    = raw;
        b->change_time = now;
    }
    else if ((raw != b->stable) && ((now - b->change_time) >= DEBOUNCE_MS))
    {
        b->stable = raw;
        if (raw)
        {
            b->press_event = 1;   /* transisi lepas ke tekan */
        }
    }
}

static uint8_t Button_Event(Button *b)
{
    uint8_t e = b->press_event;
    b->press_event = 0;
    return e;
}

/* ---------- Tampilan OLED ---------- */
static const char *StateName(GameState s)
{
    switch (s)
    {
        case STATE_IDLE:    return "IDLE";
        case STATE_PLAYING: return "PLAYING";
        case STATE_WIN:     return "WIN";
        case STATE_LOSE:    return "LOSE";
        default:            return "?";
    }
}

/* Cetak teks dengan pemotongan di spasi, maksimal 3 baris mulai dari y */
static void OLED_PrintWrapped(const char *s, uint8_t y)
{
    char line[OLED_COLS + 1];

    while ((*s != '\0') && (y < 48))
    {
        uint8_t len = 0;
        uint8_t brk = 0;

        while ((s[len] != '\0') && (len < OLED_COLS))
        {
            if (s[len] == ' ')
            {
                brk = len;
            }
            len++;
        }

        /* Jika baris terpotong di tengah kata, pindah ke spasi terakhir */
        if ((s[len] != '\0') && (s[len] != ' ') && (brk > 0))
        {
            len = brk;
        }

        memcpy(line, s, len);
        line[len] = '\0';
        ssd1306_SetCursor(0, y);
        ssd1306_WriteString(line);

        s += len;
        while (*s == ' ')
        {
            s++;
        }
        y += 8;
    }
}

/* Sisa waktu dalam detik, dibulatkan ke atas */
static uint32_t Countdown_Seconds(void)
{
    uint32_t elapsed = HAL_GetTick() - state_start;

    if (elapsed >= COUNTDOWN_MS)
    {
        return 0;
    }
    return (COUNTDOWN_MS - elapsed + 999) / 1000;
}

static void Display_Draw(void)
{
    char buf[24];

    ssd1306_Fill(0);

    /* Baris 0: state saat ini */
    snprintf(buf, sizeof(buf), "STATE %s", StateName(game_state));
    ssd1306_SetCursor(0, 0);
    ssd1306_WriteString(buf);

    /* Baris 1: streak dan level */
    snprintf(buf, sizeof(buf), "STREAK %u  LEVEL %u",
             (unsigned int)streak, (unsigned int)level);
    ssd1306_SetCursor(0, 8);
    ssd1306_WriteString(buf);

    /* Baris 2: countdown, hanya saat PLAYING */
    if (game_state == STATE_PLAYING)
    {
        snprintf(buf, sizeof(buf), "SISA WAKTU %lu",
                 (unsigned long)Countdown_Seconds());
        ssd1306_SetCursor(0, 16);
        ssd1306_WriteString(buf);
    }

    /* Baris 3 sampai 5: soal atau pesan */
    OLED_PrintWrapped(msg, 24);

    /* Baris 7: petunjuk tombol, hanya saat PLAYING */
    if (game_state == STATE_PLAYING)
    {
        ssd1306_SetCursor(0, 56);
        ssd1306_WriteString("A2 TRUE   A1 FALSE");
    }

    ssd1306_UpdateScreen();
}

/* ---------- Logika permainan ---------- */
static void Game_EnterPlaying(void)
{
    game_state  = STATE_PLAYING;
    state_start = HAL_GetTick();
    msg         = QUESTIONS[streak].text;
    need_redraw = 1;
}

static void Game_Start(void)
{
    streak = 0;
    level  = 1;
    Game_EnterPlaying();
}

static void Game_Correct(void)
{
    streak++;
    if ((streak % 2 == 0) && (level < MAX_LEVEL))
    {
        level++;
    }
    game_state  = STATE_WIN;
    state_start = HAL_GetTick();
    msg         = "BENAR";
    need_redraw = 1;
}

static void Game_Wrong(const char *reason)
{
    streak = 0;
    level  = 1;
    game_state  = STATE_LOSE;
    state_start = HAL_GetTick();
    msg         = reason;
    need_redraw = 1;
}

/* Tampilkan beberapa kembang api saat menang */
static void Game_Celebrate(void)
{
    for (uint8_t i = 0; i < 3; i++)
    {
        ssd1306_FireWork();
        HAL_Delay(300);
    }
}

/* Dipanggil dari while (1) */
static void Game_Update(void)
{
    uint32_t now = HAL_GetTick();

    Button_Update(&btn_true);
    Button_Update(&btn_false);
    uint8_t t_evt = Button_Event(&btn_true);
    uint8_t f_evt = Button_Event(&btn_false);

    switch (game_state)
    {
        case STATE_IDLE:
            if (t_evt || f_evt)
            {
                Game_Start();
            }
            break;

        case STATE_PLAYING:
            if (Countdown_Seconds() == 0)
            {
                Game_Wrong("WAKTU HABIS");
            }
            else if (t_evt != f_evt)           /* hanya satu tombol yang ditekan */
            {
                uint8_t jawaban = t_evt ? 1 : 0;
                if (jawaban == QUESTIONS[streak].answer)
                {
                    Game_Correct();
                }
                else
                {
                    Game_Wrong("JAWABAN SALAH");
                }
            }
            break;

            case STATE_WIN:
                        if ((now - state_start) >= WIN_FEEDBACK_MS)
                        {
                            if (streak >= TOTAL_QUESTIONS)
                            {
                                /* Menang: matikan buzzer, tampilkan kembang api, lalu kembali ke IDLE */
                                Buzzer_Update(NULL);
                                Game_Celebrate();


                                /* Buang tekanan tombol yang terjadi selama animasi */
                                Button_Event(&btn_true);
                                Button_Event(&btn_false);

                                streak      = 0;
                                level       = 1;
                                game_state  = STATE_IDLE;
                                msg         = "TEKAN A1 ATAU A2 UNTUK MULAI";
                                need_redraw = 1;
                            }
                            else
                            {
                                Game_EnterPlaying();   /* soal berikutnya */
                            }
                        }
                        break;
        case STATE_LOSE:
            if ((now - state_start) >= LOSE_FEEDBACK_MS)
            {
                Game_EnterPlaying();           /* sesuai diagram: LOSE ke PLAYING */
            }
            break;
    }

    /* LED mengikuti tombol yang ditahan */
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_4, btn_true.stable  ? GPIO_PIN_SET : GPIO_PIN_RESET);
    HAL_GPIO_WritePin(GPIOA, GPIO_PIN_5, btn_false.stable ? GPIO_PIN_SET : GPIO_PIN_RESET);

    /* Buzzer mengikuti state */
    if (game_state == STATE_WIN)
    {
        Buzzer_Update(&PATTERN_WIN);
    }
    else if (game_state == STATE_LOSE)
    {
        Buzzer_Update(&PATTERN_LOSE);
    }
    else
    {
        Buzzer_Update(NULL);
    }

    /* OLED digambar ulang hanya jika ada perubahan */
    uint32_t sec = (game_state == STATE_PLAYING) ? Countdown_Seconds() : 0;
    if (sec != last_sec)
    {
        last_sec    = sec;
        need_redraw = 1;
    }
    if (need_redraw)
    {
        need_redraw = 0;
        Display_Draw();
    }
}





/* USER CODE END 0 */

/**
  * @brief  The application entry point.
  * @retval int
  */
int main(void)
{

  /* USER CODE BEGIN 1 */

  /* USER CODE END 1 */

  /* MCU Configuration--------------------------------------------------------*/

  /* Reset of all peripherals, Initializes the Flash interface and the Systick. */
  HAL_Init();

  /* USER CODE BEGIN Init */

  /* USER CODE END Init */

  /* Configure the system clock */
  SystemClock_Config();

  /* USER CODE BEGIN SysInit */

  /* USER CODE END SysInit */

  /* Initialize all configured peripherals */
  MX_GPIO_Init();
  MX_I2C1_Init();
  /* USER CODE BEGIN 2 */
  ssd1306_Init(&hi2c1);
  /* USER CODE END 2 */

  /* Infinite loop */
  /* USER CODE BEGIN WHILE */
  while (1)
  {
      /* USER CODE END WHILE */
      /* USER CODE BEGIN 3 */
      Game_Update();
      /* USER CODE END 3 */
  }
}

/**
  * @brief System Clock Configuration
  * @retval None
  */
void SystemClock_Config(void)
{
  RCC_OscInitTypeDef RCC_OscInitStruct = {0};
  RCC_ClkInitTypeDef RCC_ClkInitStruct = {0};

  /** Configure the main internal regulator output voltage
  */
  __HAL_RCC_PWR_CLK_ENABLE();
  __HAL_PWR_VOLTAGESCALING_CONFIG(PWR_REGULATOR_VOLTAGE_SCALE1);

  /** Initializes the RCC Oscillators according to the specified parameters
  * in the RCC_OscInitTypeDef structure.
  */
  RCC_OscInitStruct.OscillatorType = RCC_OSCILLATORTYPE_HSI;
  RCC_OscInitStruct.HSIState = RCC_HSI_ON;
  RCC_OscInitStruct.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
  RCC_OscInitStruct.PLL.PLLState = RCC_PLL_NONE;
  if (HAL_RCC_OscConfig(&RCC_OscInitStruct) != HAL_OK)
  {
    Error_Handler();
  }

  /** Initializes the CPU, AHB and APB buses clocks
  */
  RCC_ClkInitStruct.ClockType = RCC_CLOCKTYPE_HCLK|RCC_CLOCKTYPE_SYSCLK
                              |RCC_CLOCKTYPE_PCLK1|RCC_CLOCKTYPE_PCLK2;
  RCC_ClkInitStruct.SYSCLKSource = RCC_SYSCLKSOURCE_HSI;
  RCC_ClkInitStruct.AHBCLKDivider = RCC_SYSCLK_DIV1;
  RCC_ClkInitStruct.APB1CLKDivider = RCC_HCLK_DIV1;
  RCC_ClkInitStruct.APB2CLKDivider = RCC_HCLK_DIV1;

  if (HAL_RCC_ClockConfig(&RCC_ClkInitStruct, FLASH_LATENCY_0) != HAL_OK)
  {
    Error_Handler();
  }
}

/**
  * @brief I2C1 Initialization Function
  * @param None
  * @retval None
  */
static void MX_I2C1_Init(void)
{

  /* USER CODE BEGIN I2C1_Init 0 */

  /* USER CODE END I2C1_Init 0 */

  /* USER CODE BEGIN I2C1_Init 1 */

  /* USER CODE END I2C1_Init 1 */
  hi2c1.Instance = I2C1;
  hi2c1.Init.ClockSpeed = 100000;
  hi2c1.Init.DutyCycle = I2C_DUTYCYCLE_2;
  hi2c1.Init.OwnAddress1 = 0;
  hi2c1.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
  hi2c1.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
  hi2c1.Init.OwnAddress2 = 0;
  hi2c1.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
  hi2c1.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
  if (HAL_I2C_Init(&hi2c1) != HAL_OK)
  {
    Error_Handler();
  }
  /* USER CODE BEGIN I2C1_Init 2 */

  /* USER CODE END I2C1_Init 2 */

}

/**
  * @brief GPIO Initialization Function
  * @param None
  * @retval None
  */
static void MX_GPIO_Init(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};
  /* USER CODE BEGIN MX_GPIO_Init_1 */

  /* USER CODE END MX_GPIO_Init_1 */

  /* GPIO Ports Clock Enable */
  __HAL_RCC_GPIOA_CLK_ENABLE();
  __HAL_RCC_GPIOB_CLK_ENABLE();

  /*Configure GPIO pin Output Level */
  HAL_GPIO_WritePin(GPIOA, GPIO_PIN_4|GPIO_PIN_5|BUZZER_Pin, GPIO_PIN_RESET);

  /*Configure GPIO pins : PA1 PA2 */
  GPIO_InitStruct.Pin = GPIO_PIN_1|GPIO_PIN_2;
  GPIO_InitStruct.Mode = GPIO_MODE_INPUT;
  GPIO_InitStruct.Pull = GPIO_PULLUP;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /*Configure GPIO pins : PA4 PA5 BUZZER_Pin */
  GPIO_InitStruct.Pin = GPIO_PIN_4|GPIO_PIN_5|BUZZER_Pin;
  GPIO_InitStruct.Mode = GPIO_MODE_OUTPUT_PP;
  GPIO_InitStruct.Pull = GPIO_NOPULL;
  GPIO_InitStruct.Speed = GPIO_SPEED_FREQ_LOW;
  HAL_GPIO_Init(GPIOA, &GPIO_InitStruct);

  /* USER CODE BEGIN MX_GPIO_Init_2 */

  /* USER CODE END MX_GPIO_Init_2 */
}

/* USER CODE BEGIN 4 */

/* USER CODE END 4 */

/**
  * @brief  This function is executed in case of error occurrence.
  * @retval None
  */
void Error_Handler(void)
{
  /* USER CODE BEGIN Error_Handler_Debug */
  /* User can add his own implementation to report the HAL error return state */
  __disable_irq();
  while (1)
  {
  }
  /* USER CODE END Error_Handler_Debug */
}
#ifdef USE_FULL_ASSERT
/**
  * @brief  Reports the name of the source file and the source line number
  *         where the assert_param error has occurred.
  * @param  file: pointer to the source file name
  * @param  line: assert_param error line source number
  * @retval None
  */
void assert_failed(uint8_t *file, uint32_t line)
{
  /* USER CODE BEGIN 6 */
  /* User can add his own implementation to report the file name and line number,
     ex: printf("Wrong parameters value: file %s on line %d\r\n", file, line) */
  /* USER CODE END 6 */
}
#endif /* USE_FULL_ASSERT */
