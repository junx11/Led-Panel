/*
 * pong.c - two-player Pong for the CS132 32x32 LED panel
 *          (STM32 Nucleo F303RE + libopencm3, two analogue joysticks)
 *
 * Makefile:  PROJECT = pong     CFILES = pong.c
 * Build:     module load stm32 ; make
 * Flash:     st-flash --reset write pong.bin 0x8000000
 *
 * What it does
 *   - Joystick A moves the left (red) paddle, joystick B the right (green) one.
 *   - The white ball bounces off the paddles and the blue top/bottom walls.
 *     Where it hits the paddle sets its angle, and every hit speeds it up a bit.
 *   - If the ball reaches the left or right edge, the other player scores.
 *   - Scores are 3x5 seven-segment digits at the top; the ball is drawn on top
 *     of them, so it is never hidden.
 *   - First to WIN_SCORE gets a celebration, then the game restarts.
 *
 * How the panel is driven (and why)
 *   Your observations show that only the currently selected row pair lights up:
 *   writing row pair 0 and then row pair 15 left only row 31 lit. So the panel
 *   has one 192-bit shift chain shared by all rows, plus a latch, and the picture
 *   has to be redrawn constantly, one row pair at a time. For each row pair:
 *     1. shift its 192 bits in. The latch is closed, so the LEDs keep showing
 *        the previous row pair.
 *     2. change the row-select pins and open the latch in the SAME register
 *        write, then close the latch again.
 *   Changing the row before the shift is what put your rows one place too low
 *   (observation 3). Leaving the latch open during the shift is what smeared
 *   single dots into whole lines (observations 4-6). Shifting with libopencm3
 *   gpio calls plus long delays is what made it flash.
 *
 * If something looks wrong, set TEST_PATTERN to 1 (see the settings below).
 */

#include <stdint.h>
#include <stdbool.h>

#include "libopencm3/stm32/rcc.h"
#include "libopencm3/stm32/gpio.h"
#include "libopencm3/stm32/adc.h"
#include "libopencm3/cm3/systick.h"
#include "libopencm3/cm3/nvic.h"

/* ========================================================================== */
/*  SETTINGS: change these to match your hardware                              */
/* ========================================================================== */

/* 1 = show a fixed test picture (plus both paddles) instead of the game.
 * Expected: red block top-left, green top-right, blue bottom-left,
 * white bottom-right, and a yellow diagonal from top-left to bottom-right. */
#ifndef TEST_PATTERN
#define TEST_PATTERN        0
#endif

/* Latch polarity. 1 = latch pin HIGH copies the shift register to the LEDs
 * (the lab sheet: "held high = memory always shown live").
 * If every lit pixel turns into a smeared full-width line, set it to 0. */
#ifndef LATCH_ACTIVE_HIGH
#define LATCH_ACTIVE_HIGH   1
#endif

/* Picture orientation fixes (1 = mirror). */
#ifndef FLIP_X
#define FLIP_X              0   /* picture is mirrored left/right   */
#endif
#ifndef FLIP_Y
#define FLIP_Y              0   /* picture is upside down           */
#endif
#ifndef SWAP_HALVES
#define SWAP_HALVES         0   /* top and bottom 16 rows swapped   */
#endif

/* Colour of each 32-bit block along the chain, starting at the data input.
 * The lab sheet says red, blue, green (top half), then red, blue, green
 * (bottom half). If the test pattern's colours are wrong, reorder these. */
#define PLANE_RED   0
#define PLANE_GREEN 1
#define PLANE_BLUE  2
#ifndef CHAIN_COLOUR_1
#define CHAIN_COLOUR_1      PLANE_RED
#define CHAIN_COLOUR_2      PLANE_BLUE
#define CHAIN_COLOUR_3      PLANE_GREEN
#endif

/* Joysticks. Each stick has two ADC channels (A: 1 and 2, B: 6 and 7).
 * Pick the channel that changes when the stick is pushed up/down. If a
 * paddle moves when you push its stick left/right, use the other channel. */
#ifndef LEFT_STICK_CHANNEL
#define LEFT_STICK_CHANNEL  1   /* joystick A */
#endif
#ifndef RIGHT_STICK_CHANNEL
#define RIGHT_STICK_CHANNEL 6   /* joystick B */
#endif
#ifndef LEFT_STICK_INVERT
#define LEFT_STICK_INVERT   0   /* 1 if pushing up moves the paddle down */
#endif
#ifndef RIGHT_STICK_INVERT
#define RIGHT_STICK_INVERT  0
#endif

/* Joystick calibration. At reset the resting value of each stick is read, and
 * the range starts as rest +/- STICK_START_SPAN. It then widens by itself
 * whenever the stick goes further, so after you push each stick to both ends
 * once, the paddle covers the full height. (No need to type in min/max.) */
#ifndef STICK_START_SPAN
#define STICK_START_SPAN    900
#endif

/* Game */
#ifndef WIN_SCORE
#define WIN_SCORE           5    /* 1..9 */
#endif
#define PADDLE_LEN          6
#define STEP_MS             20   /* game update period: 50 updates per second */
#define BALL_START_SPEED    64   /* in 1/256 pixel per update (64 = 12.5 px/s) */
#define BALL_SPEED_UP       10   /* added on every paddle hit                  */
#define BALL_MAX_SPEED      200  /* must stay below 256 (1 pixel per update)   */
#define SERVE_STEPS         50   /* ball blinks in the middle for 1 s          */
#define POINT_STEPS         40   /* pause 0.8 s after a point                  */
#define WIN_STEPS           200  /* celebration lasts 4 s                      */

#define CPU_HZ              8000000u   /* default internal oscillator */

/* ========================================================================== */
/*  Colours and layout                                                         */
/* ========================================================================== */

/* colour = bit 0 red, bit 1 green, bit 2 blue */
#define BLACK    0
#define RED      1
#define GREEN    2
#define YELLOW   3
#define BLUE     4
#define MAGENTA  5
#define CYAN     6
#define WHITE    7

#define LEFT     0
#define RIGHT    1

#define WALL_COLOUR    BLUE
#define BALL_COLOUR    WHITE
static const uint8_t player_colour[2] = { RED, GREEN };

#define FIELD_TOP        1    /* row 0 is the top wall     */
#define FIELD_BOTTOM     30   /* row 31 is the bottom wall */
#define LEFT_PADDLE_X    1
#define RIGHT_PADDLE_X   30
#define PADDLE_TOP_MIN   FIELD_TOP
#define PADDLE_TOP_MAX   (FIELD_BOTTOM - PADDLE_LEN + 1)
#define LEFT_SCORE_X     10
#define RIGHT_SCORE_X    19
#define SCORE_Y          3

/* Ball position and speed are fixed point: 256 units = 1 pixel. */
#define FP_SHIFT  8
#define FP_HALF   128
#define PIX(v)    ((int)((v) >> FP_SHIFT))
#define TO_FP(p)  ((int32_t)(p) << FP_SHIFT)

/* ========================================================================== */
/*  Timing: SysTick interrupt every 1 ms                                       */
/* ========================================================================== */

static volatile uint32_t ms_ticks;

void sys_tick_handler(void)
{
    ms_ticks++;
}

static void systick_setup(void)
{
    systick_set_clocksource(STK_CSR_CLKSOURCE_AHB);
    systick_set_reload(CPU_HZ / 1000u - 1u);
    systick_interrupt_enable();
    systick_counter_enable();
}

/* ========================================================================== */
/*  LED panel driver                                                           */
/* ========================================================================== */

#define PANEL_PORT  GPIOC
#define PIN_DATA    GPIO6
#define PIN_CLK     GPIO7
#define PIN_LAT     GPIO8
#define ROW_PINS    (GPIO2 | GPIO3 | GPIO4 | GPIO5)
#define ROW_SHIFT   2                     /* row bit 0 is on C2, bit 3 on C5 */

/* BSRR register: writing a 1 to bits 0-15 sets that pin, a 1 to bits 16-31
 * clears it. One write can set and clear different pins at the same time,
 * and it never touches the other pins (C0/C1 are joystick B). */
#define PIN_HIGH(p) ((uint32_t)(p))
#define PIN_LOW(p)  ((uint32_t)(p) << 16)

#if LATCH_ACTIVE_HIGH
#define LATCH_OPEN    PIN_HIGH(PIN_LAT)
#define LATCH_CLOSED  PIN_LOW(PIN_LAT)
#else
#define LATCH_OPEN    PIN_LOW(PIN_LAT)
#define LATCH_CLOSED  PIN_HIGH(PIN_LAT)
#endif

/* Frame buffer: fb[y][plane], plane 0 = red, 1 = green, 2 = blue.
 * Bit 31 is the leftmost pixel (x = 0), bit 0 the rightmost (x = 31). */
static uint32_t fb[32][3];

static const uint8_t chain_colour[3] = { CHAIN_COLOUR_1, CHAIN_COLOUR_2, CHAIN_COLOUR_3 };

static void panel_setup(void)
{
    rcc_periph_clock_enable(RCC_GPIOC);
    gpio_mode_setup(PANEL_PORT, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE,
                    PIN_DATA | PIN_CLK | PIN_LAT | ROW_PINS);
    /* libopencm3 uses F4 names here: on the F303, GPIO_OSPEED_25MHZ (value 1)
     * is "medium speed", fast enough and with gentle edges for the cable. */
    gpio_set_output_options(PANEL_PORT, GPIO_OTYPE_PP, GPIO_OSPEED_25MHZ,
                            PIN_DATA | PIN_CLK | PIN_LAT | ROW_PINS);
    GPIO_BSRR(PANEL_PORT) = LATCH_CLOSED | PIN_LOW(PIN_CLK | PIN_DATA | ROW_PINS);
}

/* Shift 32 bits into the chain, bit 31 first. The first bit sent ends up
 * furthest from the input, which is the leftmost pixel of its block. */
static void shift_word(uint32_t bits)
{
    for (int i = 0; i < 32; i++) {
        /* set the data pin and pull the clock low in one write... */
        GPIO_BSRR(PANEL_PORT) = ((bits & 0x80000000u) ? PIN_HIGH(PIN_DATA) : PIN_LOW(PIN_DATA))
                                | PIN_LOW(PIN_CLK);
        bits <<= 1;
        /* ...then the rising clock edge shifts the bit in */
        GPIO_BSRR(PANEL_PORT) = PIN_HIGH(PIN_CLK);
    }
}

/* Select row pair r and copy the shift chain to the LEDs. The row pins and
 * the latch change in the same write, so no other row shows this data. */
static void latch_row_pair(uint32_t r)
{
    uint32_t row = (r & 0x0Fu) << ROW_SHIFT;
    GPIO_BSRR(PANEL_PORT) = PIN_HIGH(row) | PIN_LOW(ROW_PINS & ~row) | LATCH_OPEN;
    __asm__ __volatile__("nop\n nop\n nop\n nop");
    GPIO_BSRR(PANEL_PORT) = LATCH_CLOSED;
}

/* Draw the whole frame buffer once (takes a few ms). Each row pair stays lit
 * while the next one is being shifted in, so all rows get the same time.
 * At the end the panel is blanked, so the last row pair isn't left on (and
 * brighter) while the game logic runs. */
static void panel_refresh(void)
{
    for (uint32_t r = 0; r < 16; r++) {
        const uint32_t *top    = fb[SWAP_HALVES ? r + 16 : r];
        const uint32_t *bottom = fb[SWAP_HALVES ? r : r + 16];
        /* far end of the chain first: bottom half, then top half */
        shift_word(bottom[chain_colour[2]]);
        shift_word(bottom[chain_colour[1]]);
        shift_word(bottom[chain_colour[0]]);
        shift_word(top[chain_colour[2]]);
        shift_word(top[chain_colour[1]]);
        shift_word(top[chain_colour[0]]);
        latch_row_pair(r);
    }
    for (int i = 0; i < 6; i++) {
        shift_word(0);
    }
    latch_row_pair(15);
}

/* ========================================================================== */
/*  Drawing into the frame buffer                                              */
/* ========================================================================== */

static void fb_clear(void)
{
    for (int y = 0; y < 32; y++) {
        fb[y][0] = 0;
        fb[y][1] = 0;
        fb[y][2] = 0;
    }
}

/* Sets one pixel, replacing whatever colour was there. */
static void set_pixel(int x, int y, uint8_t colour)
{
    if (x < 0 || x > 31 || y < 0 || y > 31) {
        return;
    }
#if FLIP_X
    x = 31 - x;
#endif
#if FLIP_Y
    y = 31 - y;
#endif
    uint32_t mask = 1u << (31 - x);
    for (int plane = 0; plane < 3; plane++) {
        if (colour & (1u << plane)) {
            fb[y][plane] |= mask;
        } else {
            fb[y][plane] &= ~mask;
        }
    }
}

static void draw_hline(int y, int x0, int x1, uint8_t colour)
{
    for (int x = x0; x <= x1; x++) {
        set_pixel(x, y, colour);
    }
}

static void draw_vline(int x, int y0, int y1, uint8_t colour)
{
    for (int y = y0; y <= y1; y++) {
        set_pixel(x, y, colour);
    }
}

static void draw_rect(int x0, int y0, int x1, int y1, uint8_t colour)
{
    for (int y = y0; y <= y1; y++) {
        draw_hline(y, x0, x1, colour);
    }
}

/* 3x5 seven-segment style digits. 5 rows of 3 bits, top row first,
 * bit 2 = left column. */
static const uint16_t digit_font[10] = {
    0x7B6F, /* 0: 111 101 101 101 111 */
    0x1249, /* 1: 001 001 001 001 001 */
    0x73E7, /* 2: 111 001 111 100 111 */
    0x73CF, /* 3: 111 001 111 001 111 */
    0x5BC9, /* 4: 101 101 111 001 001 */
    0x79CF, /* 5: 111 100 111 001 111 */
    0x79EF, /* 6: 111 100 111 101 111 */
    0x7249, /* 7: 111 001 001 001 001 */
    0x7BEF, /* 8: 111 101 111 101 111 */
    0x7BCF, /* 9: 111 101 111 001 111 */
};

static void draw_digit(int digit, int x, int y, uint8_t colour)
{
    uint16_t glyph = digit_font[digit % 10];
    for (int row = 0; row < 5; row++) {
        for (int col = 0; col < 3; col++) {
            int bit = 14 - (row * 3 + col);
            if (glyph & (1u << bit)) {
                set_pixel(x + col, y + row, colour);
            }
        }
    }
}

/* Diamond outline: all pixels with |dx| + |dy| == r. */
static void draw_diamond(int cx, int cy, int r, uint8_t colour)
{
    for (int dx = -r; dx <= r; dx++) {
        int dy = r - (dx < 0 ? -dx : dx);
        set_pixel(cx + dx, cy + dy, colour);
        set_pixel(cx + dx, cy - dy, colour);
    }
}

/* ========================================================================== */
/*  Joysticks (ADC1)                                                           */
/* ========================================================================== */

static void adc_setup(void)
{
    /* exactly the Lab 5 set-up for the F303 */
    rcc_periph_clock_enable(RCC_GPIOA);
    rcc_periph_clock_enable(RCC_GPIOC);
    gpio_mode_setup(GPIOA, GPIO_MODE_ANALOG, GPIO_PUPD_NONE, GPIO0 | GPIO1);
    gpio_mode_setup(GPIOC, GPIO_MODE_ANALOG, GPIO_PUPD_NONE, GPIO0 | GPIO1);

    rcc_periph_clock_enable(RCC_ADC12);
    adc_power_off(ADC1);
    adc_set_clk_prescale(ADC1, ADC_CCR_CKMODE_DIV1);
    adc_disable_external_trigger_regular(ADC1);
    adc_set_right_aligned(ADC1);
    adc_set_sample_time_on_all_channels(ADC1, ADC_SMPR_SMP_61DOT5CYC);
    adc_set_resolution(ADC1, ADC_CFGR1_RES_12_BIT);
    adc_power_on(ADC1);
}

/* One 12-bit reading (0..4095). Gives up after a while rather than hanging. */
static int32_t adc_read_channel(uint8_t channel)
{
    uint8_t channels[1] = { channel };
    adc_set_regular_sequence(ADC1, 1, channels);
    adc_start_conversion_regular(ADC1);
    for (uint32_t timeout = 100000; !adc_eoc(ADC1); timeout--) {
        if (timeout == 0) {
            return 2048;
        }
    }
    return (int32_t)adc_read_regular(ADC1);
}

struct stick {
    uint8_t channel;
    bool    invert;
    int32_t smooth4;    /* smoothed reading x 4 */
    int32_t min, max;   /* calibration range; grows by itself */
    int     top;        /* paddle top row */
};

static struct stick stick[2];

static void stick_init(struct stick *s, uint8_t channel, bool invert)
{
    s->channel = channel;
    s->invert  = invert;
    int32_t rest = adc_read_channel(channel);
    s->smooth4 = rest * 4;
    s->min = rest - STICK_START_SPAN;
    s->max = rest + STICK_START_SPAN;
    if (s->min < 0)    s->min = 0;
    if (s->max > 4095) s->max = 4095;
    s->top = (PADDLE_TOP_MIN + PADDLE_TOP_MAX) / 2;
}

/* Read the stick and move the paddle: min..max maps to top..bottom
 * (the lab's 0..1 remap, done in 1/16 pixel steps with integers). */
static void stick_update(struct stick *s)
{
    int32_t raw = adc_read_channel(s->channel);
    s->smooth4 += raw - s->smooth4 / 4;          /* light smoothing */
    int32_t v = s->smooth4 / 4;

    if (v < s->min) s->min = v;                  /* auto-calibration */
    if (v > s->max) s->max = v;
    int32_t range = s->max - s->min;
    if (range < 64) {
        return;
    }

    const int32_t steps = PADDLE_TOP_MAX - PADDLE_TOP_MIN;    /* 24 */
    int32_t pos16 = (v - s->min) * steps * 16 / range;        /* 0..steps*16 */
    if (s->invert) {
        pos16 = steps * 16 - pos16;
    }

    /* small dead band so the paddle doesn't jitter between two rows */
    int32_t cur = s->top - PADDLE_TOP_MIN;
    if (pos16 > cur * 16 + 12 || pos16 < cur * 16 - 12) {
        cur = (pos16 + 8) / 16;
        if (cur < 0)     cur = 0;
        if (cur > steps) cur = steps;
        s->top = PADDLE_TOP_MIN + (int)cur;
    }
}

/* ========================================================================== */
/*  Game                                                                       */
/* ========================================================================== */

enum game_state { SERVE, PLAY, POINT, WIN };

static enum game_state state;
static int     state_timer;          /* game updates since the state started */
static int     score[2];
static int     last_scorer;
static int32_t bx, by;               /* ball position, fixed point */
static int32_t vx, vy;               /* ball velocity, fixed point per update */
static int32_t speed;                /* horizontal speed */
static uint32_t rng = 0x2545F491u;

static uint32_t random_u32(void)     /* xorshift32 */
{
    rng ^= rng << 13;
    rng ^= rng >> 17;
    rng ^= rng << 5;
    return rng;
}

/* Put the ball in the middle, ready to go towards player 'towards'. */
static void serve(int towards)
{
    speed = BALL_START_SPEED;
    bx = TO_FP(15) + FP_HALF + (towards == RIGHT ? 0 : FP_HALF);  /* x = 15.5 or 16 */
    by = TO_FP(10 + (int)(random_u32() % 11)) + FP_HALF;         /* rows 10..20 */
    vx = (towards == RIGHT) ? speed : -speed;
    vy = (int32_t)(speed * (1 + (int32_t)(random_u32() % 3)) / 4);  /* 1/4..3/4 */
    if (random_u32() & 1u) {
        vy = -vy;
    }
    state = SERVE;
    state_timer = 0;
}

static void new_game(void)
{
    score[LEFT] = 0;
    score[RIGHT] = 0;
    serve((random_u32() & 1u) ? LEFT : RIGHT);
}

/* Is row y on (or within one pixel of the ends of) the paddle? */
static bool paddle_covers(int top, int y)
{
    return y >= top - 1 && y <= top + PADDLE_LEN;
}

/* Bounce off a paddle. Hitting near the end of the paddle sends the ball off
 * at a steep angle; hitting the middle sends it back almost flat. */
static void bounce(int paddle_top, int ball_y, int new_dir)
{
    int offset = ball_y - paddle_top;                /* 0 .. PADDLE_LEN-1 */
    if (offset < 0)              offset = 0;
    if (offset > PADDLE_LEN - 1) offset = PADDLE_LEN - 1;

    speed += BALL_SPEED_UP;
    if (speed > BALL_MAX_SPEED) speed = BALL_MAX_SPEED;

    vx = new_dir * speed;
    vy = speed * (2 * offset - (PADDLE_LEN - 1)) * 3 / (4 * (PADDLE_LEN - 1));

    /* put the ball just in front of the paddle */
    bx = (new_dir > 0) ? TO_FP(LEFT_PADDLE_X + 1) + FP_HALF
                       : TO_FP(RIGHT_PADDLE_X - 1) + FP_HALF;
}

static void point_to(int player)
{
    score[player]++;
    last_scorer = player;
    state = (score[player] >= WIN_SCORE) ? WIN : POINT;
    state_timer = 0;
}

static void move_ball(void)
{
    int old_x = PIX(bx);
    bx += vx;
    by += vy;

    /* top and bottom walls: reflect */
    if (by < TO_FP(FIELD_TOP)) {
        by = 2 * TO_FP(FIELD_TOP) - by;
        vy = -vy;
    } else if (by >= TO_FP(FIELD_BOTTOM + 1)) {
        by = 2 * TO_FP(FIELD_BOTTOM + 1) - 1 - by;
        vy = -vy;
    }

    int x = PIX(bx);
    int y = PIX(by);

    /* paddles: checked when the ball moves into the paddle's column */
    if (vx < 0 && x <= LEFT_PADDLE_X && old_x > LEFT_PADDLE_X
        && paddle_covers(stick[LEFT].top, y)) {
        bounce(stick[LEFT].top, y, +1);
    } else if (vx > 0 && x >= RIGHT_PADDLE_X && old_x < RIGHT_PADDLE_X
               && paddle_covers(stick[RIGHT].top, y)) {
        bounce(stick[RIGHT].top, y, -1);
    } else if (x <= 0) {
        point_to(RIGHT);                 /* reached the left edge */
    } else if (x >= 31) {
        point_to(LEFT);                  /* reached the right edge */
    }
}

/* One game update (every STEP_MS). */
static void game_step(void)
{
    state_timer++;
    switch (state) {
    case SERVE:
        if (state_timer >= SERVE_STEPS) {
            state = PLAY;
            state_timer = 0;
        }
        break;
    case PLAY:
        move_ball();
        break;
    case POINT:
        if (state_timer >= POINT_STEPS) {
            serve(last_scorer == LEFT ? RIGHT : LEFT);   /* towards the loser */
        }
        break;
    case WIN:
        if (state_timer >= WIN_STEPS) {
            new_game();
        }
        break;
    }
}

static void draw_scores(int blink_player)
{
    for (int p = LEFT; p <= RIGHT; p++) {
        if (p == blink_player && (state_timer / 6) % 2) {
            continue;                    /* blinking: hidden this time */
        }
        draw_digit(score[p], p == LEFT ? LEFT_SCORE_X : RIGHT_SCORE_X, SCORE_Y,
                   player_colour[p]);
    }
}

static void draw_celebration(void)
{
    int winner = last_scorer;
    int cx = (winner == LEFT) ? 8 : 23;
    static const uint8_t ring_colour[4] = { 0, YELLOW, WHITE, MAGENTA };

    /* rings spreading out from the winner's side */
    for (int k = 0; k < 4; k++) {
        int r = (state_timer / 2 + k * 6) % 24;
        draw_diamond(cx, 15, r, k == 0 ? player_colour[winner] : ring_colour[k]);
    }
    /* winner's paddle stretches to full height and flashes */
    if ((state_timer / 5) % 2) {
        draw_vline(winner == LEFT ? LEFT_PADDLE_X : RIGHT_PADDLE_X,
                   FIELD_TOP, FIELD_BOTTOM, player_colour[winner]);
    }
    draw_scores(winner);
}

static void draw_game(void)
{
    fb_clear();
    draw_hline(0, 0, 31, WALL_COLOUR);
    draw_hline(31, 0, 31, WALL_COLOUR);

    if (state == WIN) {
        draw_celebration();
        return;
    }

    draw_scores(state == POINT ? last_scorer : -1);
    draw_vline(LEFT_PADDLE_X, stick[LEFT].top, stick[LEFT].top + PADDLE_LEN - 1,
               player_colour[LEFT]);
    draw_vline(RIGHT_PADDLE_X, stick[RIGHT].top, stick[RIGHT].top + PADDLE_LEN - 1,
               player_colour[RIGHT]);

    /* ball last, so it is drawn over the scores */
    bool show_ball = true;
    if (state == SERVE) {
        show_ball = (state_timer / 8) % 2 == 0;   /* blink before the serve */
    }
    if (show_ball) {
        set_pixel(PIX(bx), PIX(by), BALL_COLOUR);
    }
}

static void draw_test_pattern(void)
{
    fb_clear();
    draw_rect(0, 0, 3, 3, RED);          /* top-left     */
    draw_rect(28, 0, 31, 3, GREEN);      /* top-right    */
    draw_rect(0, 28, 3, 31, BLUE);       /* bottom-left  */
    draw_rect(28, 28, 31, 31, WHITE);    /* bottom-right */
    for (int i = 4; i < 28; i++) {
        set_pixel(i, i, YELLOW);         /* diagonal     */
    }
    /* paddles follow the joysticks, so the sticks can be checked too */
    draw_vline(LEFT_PADDLE_X + 6, stick[LEFT].top, stick[LEFT].top + PADDLE_LEN - 1, RED);
    draw_vline(RIGHT_PADDLE_X - 6, stick[RIGHT].top, stick[RIGHT].top + PADDLE_LEN - 1, GREEN);
}

/* ========================================================================== */
/*  main                                                                       */
/* ========================================================================== */

int main(void)
{
    panel_setup();
    adc_setup();
    systick_setup();

    stick_init(&stick[LEFT], LEFT_STICK_CHANNEL, LEFT_STICK_INVERT);
    stick_init(&stick[RIGHT], RIGHT_STICK_CHANNEL, RIGHT_STICK_INVERT);
    rng ^= ((uint32_t)stick[LEFT].smooth4 << 16) ^ (uint32_t)stick[RIGHT].smooth4;

    new_game();
    uint32_t next_step = ms_ticks;

    while (1) {
        panel_refresh();

        /* game updates run at a fixed rate, whatever the refresh speed */
        if ((int32_t)(ms_ticks - next_step) >= 0) {
            next_step += STEP_MS;
            if ((int32_t)(ms_ticks - next_step) > 10 * STEP_MS) {
                next_step = ms_ticks;            /* fell far behind: resync */
            }

            stick_update(&stick[LEFT]);
            stick_update(&stick[RIGHT]);
            rng ^= (uint32_t)stick[LEFT].smooth4 + ms_ticks;   /* mix in noise */

            if (TEST_PATTERN) {
                draw_test_pattern();
            } else {
                game_step();
                draw_game();
            }
        }
    }
}
