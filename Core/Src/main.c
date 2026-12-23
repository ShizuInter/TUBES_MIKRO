#include "sh1106.h"
#include "stm32f4xx.h"
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* ---------- Pin (semua di GPIOA) ---------- */
#define PIN_BTN_FALSE    1     /* PA1: tombol A1 = FALSE */
#define PIN_BTN_TRUE     2     /* PA2: tombol A2 = TRUE */
#define PIN_LED_TRUE     4     /* PA4: LED hijau */
#define PIN_LED_FALSE    5     /* PA5: LED merah */
#define PIN_BUZZER      11     /* PA11: TIM1_CH4 (AF1), PWM ke buzzer passive */

/* ---------- Konfigurasi permainan ---------- */
#define DEBOUNCE_MS        30
#define COUNTDOWN_MS       30000   /* waktu menjawab tiap soal */
#define WIN_FEEDBACK_MS    1000
#define LOSE_FEEDBACK_MS   1500
#define TOTAL_QUESTIONS    10      /* ubah ke 25 untuk versi final */
#define MAX_LEVEL          5
#define OLED_COLS          (SH1106_WIDTH / 6)   /* 21 karakter per baris */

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

/* ---------- Bank soal ---------- */
static const Question QUESTIONS[TOTAL_QUESTIONS] = {
    /* Level 1 */
    { "The Sun is a star.", 1},
    { "Hewan Bernafas Dengan Izin Tuhan", 1},
    /* Level 2 */
    { "osu! is a bad game", 0},
    { "Humans has 12 ribs", 1},
    /* Level 3 */
    { "Water consists of Hydrogen & Oxygen", 1},
    { "The human heart has 3 chambers", 0},
    /* Level 4 */
    { "France shares a border with Brazil", 1},
	{ "Shirou Day is on the 10th October", 0},
    /* Level 5 */
    { "ProjectMoon is responsible for the Fate visual novel series", 0},
	{ "Just win the game bro A2", 1},
};

/* ---------- Variabel global ---------- */
static volatile uint32_t game_ms = 0;    /* naik 1 setiap 1 ms, dari TIM3 */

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

/* ---------- Waktu ---------- */
static inline uint32_t Millis(void)
{
    return game_ms;
}

/* Dipakai juga oleh sh1106.c. Hanya berjalan setelah TIM3 aktif */
void Delay_ms(uint32_t ms)
{
    uint32_t start = Millis();
    while ((Millis() - start) < ms)
    {
    }
}

/* ---------- GPIO (register CMSIS) ---------- */
static void Pin_Set(uint32_t pin, uint8_t on)
{
    /* BSRR: 16 bit bawah untuk set, 16 bit atas untuk reset */
    GPIOA->BSRR = on ? (1UL << pin) : (1UL << (pin + 16));
}

static uint8_t Pin_Read(uint32_t pin)
{
    return (uint8_t)((GPIOA->IDR >> pin) & 1UL);
}

/* mode: 0 = input, 1 = output. pull: 0 = tanpa pull, 1 = pull-up */
static void Pin_Config(uint32_t pin, uint32_t mode, uint32_t pull)
{
    GPIOA->MODER  = (GPIOA->MODER  & ~(3UL << (pin * 2))) | (mode << (pin * 2));
    GPIOA->PUPDR  = (GPIOA->PUPDR  & ~(3UL << (pin * 2))) | (pull << (pin * 2));
    GPIOA->OTYPER &= ~(1UL << pin);   /* push-pull */
}

/* ---------- RCC: aktifkan clock semua periferal ---------- */
static void RCC_Init(void)
{
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOAEN;   /* GPIOA: tombol, LED, buzzer */
    RCC->AHB1ENR |= RCC_AHB1ENR_GPIOBEN;   /* GPIOB: PB6 dan PB7 untuk I2C1 */
    RCC->APB1ENR |= RCC_APB1ENR_I2C1EN;    /* I2C1 ke OLED SH1106 */
    RCC->APB1ENR |= RCC_APB1ENR_TIM3EN;    /* TIM3: time base 1 ms */
    RCC->APB2ENR |= RCC_APB2ENR_SYSCFGEN;  /* SYSCFG: routing EXTI */
    RCC->APB2ENR |= RCC_APB2ENR_TIM1EN;    /* TIM1: PWM buzzer (PA11 = TIM1_CH4) */
    /* Clock sistem: HSI 16 MHz (default setelah reset), tanpa PLL */
}

static void GPIO_Init(void)
{
    /* Tombol: input dengan pull-up internal */
    Pin_Config(PIN_BTN_FALSE, 0, 1);
    Pin_Config(PIN_BTN_TRUE,  0, 1);

    /* LED: output, dimulai dari LOW. Buzzer diatur di Buzzer_PWM_Init() */
    Pin_Set(PIN_LED_TRUE,  0);
    Pin_Set(PIN_LED_FALSE, 0);
    Pin_Config(PIN_LED_TRUE,  1, 0);
    Pin_Config(PIN_LED_FALSE, 1, 0);
}

/* ---------- TIM3: time base 1 ms ---------- */
static void TIM3_Init_1ms(void)
{
    TIM3->CR1   = 0;
    TIM3->PSC   = 15;              /* 16 MHz / (15 + 1) = 1 MHz */
    TIM3->ARR   = 999;             /* 1000 tick = 1 ms */
    TIM3->EGR   = TIM_EGR_UG;      /* muat PSC dan ARR ke register aktif */
    TIM3->SR   &= ~TIM_SR_UIF;     /* buang flag yang ikut terset oleh UG */
    TIM3->DIER |= TIM_DIER_UIE;    /* interrupt setiap overflow */

    NVIC_SetPriority(TIM3_IRQn, 2);
    NVIC_EnableIRQ(TIM3_IRQn);

    TIM3->CR1 |= TIM_CR1_CEN;      /* mulai menghitung */
}

/* Handler TIM3. Nama ini dipakai otomatis oleh vector table di file startup */
void TIM3_IRQHandler(void)
{
    if (TIM3->SR & TIM_SR_UIF)
    {
        TIM3->SR &= ~TIM_SR_UIF;
        game_ms++;
    }
}

static volatile uint8_t  evt_true  = 0;   /* 1 = ada penekanan A2 yang belum diproses */
static volatile uint8_t  evt_false = 0;   /* 1 = ada penekanan A1 yang belum diproses */
static volatile uint32_t last_true  = (uint32_t)-DEBOUNCE_MS;
static volatile uint32_t last_false = (uint32_t)-DEBOUNCE_MS;

static void EXTI_Buttons_Init(void)
{
    EXTI->PR  = (1UL << PIN_BTN_FALSE) | (1UL << PIN_BTN_TRUE);  /* bersihkan flag lama */
    EXTI->IMR |= (1UL << PIN_BTN_FALSE) | (1UL << PIN_BTN_TRUE); /* aktifkan line */
    EXTI->FTSR |= (1UL << PIN_BTN_FALSE) | (1UL << PIN_BTN_TRUE); /* tepi turun = tekan */
    EXTI->RTSR |= (1UL << PIN_BTN_FALSE) | (1UL << PIN_BTN_TRUE);

    NVIC_SetPriority(EXTI1_IRQn, 1);   /* prioritas lebih tinggi dari TIM3 (2) */
    NVIC_SetPriority(EXTI2_IRQn, 1);
    NVIC_EnableIRQ(EXTI1_IRQn);
    NVIC_EnableIRQ(EXTI2_IRQn);
}

void EXTI1_IRQHandler(void)
{
    if (EXTI->PR & (1UL << PIN_BTN_FALSE))
    {
        EXTI->PR = (1UL << PIN_BTN_FALSE);

        if (Pin_Read(PIN_BTN_FALSE) == 0)          /* tepi turun: ditekan */
        {
            Pin_Set(PIN_LED_FALSE, 1);
            if ((game_ms - last_false) >= DEBOUNCE_MS)
            {
                last_false = game_ms;
                evt_false  = 1;
            }
        }
        else                                       /* tepi naik: dilepas */
        {
            Pin_Set(PIN_LED_FALSE, 0);
        }
    }
}

void EXTI2_IRQHandler(void)
{
    if (EXTI->PR & (1UL << PIN_BTN_TRUE))
    {
        EXTI->PR = (1UL << PIN_BTN_TRUE);          /* hapus flag dengan menulis 1 */

        if (Pin_Read(PIN_BTN_TRUE) == 0)           /* tepi turun: ditekan */
        {
            Pin_Set(PIN_LED_TRUE, 1);
            if ((game_ms - last_true) >= DEBOUNCE_MS)
            {
                last_true = game_ms;
                evt_true  = 1;
            }
        }
        else                                       /* tepi naik: dilepas */
        {
            Pin_Set(PIN_LED_TRUE, 0);
        }
    }
}

/* ---------- Buzzer PWM: PA11 = TIM1_CH4 (AF1) ---------- */
static uint32_t buzzer_freq = 523;

static void Buzzer_PWM_Init(void)
{
    /* PA11 ke alternate function, AF1 = TIM1_CH4 */
    GPIOA->MODER  = (GPIOA->MODER & ~(3UL << (PIN_BUZZER * 2)))
                    | (2UL << (PIN_BUZZER * 2));
    GPIOA->AFR[1] = (GPIOA->AFR[1] & ~(0xFUL << ((PIN_BUZZER - 8) * 4)))
                    | (1UL << ((PIN_BUZZER - 8) * 4));

    TIM1->CR1   = 0;
    TIM1->PSC   = 15;                                              /* 16 MHz / 16 = 1 MHz */
    TIM1->CCMR2 = (6UL << TIM_CCMR2_OC4M_Pos) | TIM_CCMR2_OC4PE;   /* PWM mode 1 */
    TIM1->CCER  = TIM_CCER_CC4E;                                   /* output CH4 aktif */
    TIM1->BDTR  = TIM_BDTR_MOE;                                    /* wajib untuk TIM1 */
    TIM1->ARR   = 1911;                                            /* 523 Hz awal */
    TIM1->CCR4  = 0;
    TIM1->CR1  |= TIM_CR1_ARPE;
    TIM1->EGR   = TIM_EGR_UG;
    TIM1->CR1  |= TIM_CR1_CEN;
}

static void Buzzer_Tone(uint32_t freq_hz)
{
    uint32_t arr = (1000000UL / freq_hz) - 1UL;
    TIM1->ARR  = arr;
    TIM1->CCR4 = arr / 2;          /* duty 50% */
}

static void Buzzer_Silence(void)
{
    TIM1->CCR4 = 0;                /* output tetap LOW */
}

static void Buzzer_Out(uint8_t on)
{
    if (on) Buzzer_Tone(buzzer_freq);
    else    Buzzer_Silence();
}

/* ---------- Buzzer (tanpa delay) ---------- */
static void Buzzer_Update(const BuzzerPattern *p)
{
    uint32_t now = Millis();

    if (p == NULL)
    {
        Buzzer_Out(0);
        buzzer_state = 0;
        buzzer_timer = now;
        return;
    }

    if (p->off_ms == 0)
    {
        Buzzer_Out(1);
        return;
    }

    uint32_t limit = buzzer_state ? p->on_ms : p->off_ms;
    if ((now - buzzer_timer) >= limit)
    {
        buzzer_timer = now;
        buzzer_state = !buzzer_state;
        Buzzer_Out(buzzer_state);
    }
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
        sh1106_SetCursor(0, y);
        sh1106_WriteString(line);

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
    uint32_t elapsed = Millis() - state_start;

    if (elapsed >= COUNTDOWN_MS)
    {
        return 0;
    }
    return (COUNTDOWN_MS - elapsed + 999) / 1000;
}

static void Display_Draw(void)
{
    char buf[24];

    sh1106_Fill(0);

    /* Baris 0: state saat ini */
    snprintf(buf, sizeof(buf), "STATE %s", StateName(game_state));
    sh1106_SetCursor(0, 0);
    sh1106_WriteString(buf);

    /* Baris 1: streak dan level */
    snprintf(buf, sizeof(buf), "STREAK %u  LEVEL %u",
             (unsigned int)streak, (unsigned int)level);
    sh1106_SetCursor(0, 8);
    sh1106_WriteString(buf);

    /* Baris 2: countdown, hanya saat PLAYING */
    if (game_state == STATE_PLAYING)
    {
        snprintf(buf, sizeof(buf), "SISA WAKTU %lu",
                 (unsigned long)Countdown_Seconds());
        sh1106_SetCursor(0, 16);
        sh1106_WriteString(buf);
    }

    /* Baris 3 sampai 5: soal atau pesan */
    OLED_PrintWrapped(msg, 24);

    /* Baris 7: petunjuk tombol, hanya saat PLAYING */
    if (game_state == STATE_PLAYING)
    {
        sh1106_SetCursor(0, 56);
        sh1106_WriteString("A2 TRUE   A1 FALSE");
    }

    sh1106_UpdateScreen();
}

/* ---------- Logika permainan ---------- */
static void Game_EnterPlaying(void)
{
    game_state  = STATE_PLAYING;
    state_start = Millis();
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
    /* Versi uji: level naik setiap 2 benar. Ubah ke 5 untuk aturan asli */
    if ((streak % 2 == 0) && (level < MAX_LEVEL))
    {
        level++;
    }
    game_state  = STATE_WIN;
    state_start = Millis();
    msg         = "BENAR";
    need_redraw = 1;
}

static void Game_Wrong(const char *reason)
{
    streak = 0;
    level  = 1;
    game_state  = STATE_LOSE;
    state_start = Millis();
    msg         = reason;
    need_redraw = 1;
}

/* Kembang api saat menang */
static void Game_Celebrate(void)
{
    for (uint8_t i = 0; i < 3; i++)
    {
        sh1106_FireWork(Millis() + (uint32_t)i * 97UL);   /* seed beda tiap kembang api */
        Delay_ms(300);
    }
}

/* Dipanggil dari while (1) */
static void Game_Update(void)
{
	uint32_t now = Millis();
	__disable_irq();              /* baca dan bersihkan flag tanpa race dengan ISR */
	uint8_t t_evt = evt_true;
	uint8_t f_evt = evt_false;
	evt_true  = 0;
	evt_false = 0;
	__enable_irq();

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
                    /* Menang: matikan buzzer, kembang api, lalu kembali ke IDLE */
                    Buzzer_Update(NULL);
                    Game_Celebrate();

                    /* Buang tekanan tombol yang terjadi selama animasi */
                    __disable_irq();
                    evt_true  = 0;
                    evt_false = 0;
                    __enable_irq();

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
                Game_EnterPlaying();
            }
            break;
    }

    /* Buzzer mengikuti state */
    if (game_state == STATE_WIN){
    	buzzer_freq = 2637; /* Note E7 : Benar */
    	Buzzer_Update(&PATTERN_WIN);
    }
    else if (game_state == STATE_LOSE){
    	buzzer_freq = 2093; /* Note C7 : Salah */
    	Buzzer_Update(&PATTERN_LOSE);
    }
    else{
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

/* ---------- Program utama ---------- */
int main(void)
{
	RCC_Init();
    GPIO_Init();
    Buzzer_PWM_Init();
    EXTI_Buttons_Init();
    TIM3_Init_1ms();    /* harus sebelum sh1106_Init, karena Delay_ms memakai TIM3 */
    sh1106_Init();

    while (1)
    {
        Game_Update();
    }
}
