#include "libopencm3/stm32/rcc.h"   //Needed to enable clocks for particular GPIO ports
#include "libopencm3/stm32/gpio.h"  //Needed to define things on the GPIO
#include "libopencm3/stm32/adc.h"
int PANEL_PORT = GPIOC;
int CLOCK = GPIO7;
int INPUT = GPIO6;
int LATCH = GPIO8;
int ROW_PINS = (GPIO2 | GPIO3 | GPIO4 | GPIO5);
int ALL_PINS = (GPIO2 | GPIO3 | GPIO4 | GPIO5 | GPIO6 | GPIO7 | GPIO8);
int ROW_DELAY = 1000;
int JOY_A_PINS = (GPIO0 | GPIO1);
int JOY_B_PINS = (GPIO0 | GPIO1);
int JOY1_CHANNEL = 1;
int JOY2_CHANNEL = 6;
int JOY_MIN = 0;
int JOY_MAX = 4095;
int WIDTH = 32;
int HEIGHT = 32;
int PADDLE_LEN = 6;
int RED = 0;
int GREEN = 1;
int BLUE = 2;

uint32_t fb[16][6] = {0};

static void delay(uint32_t n) {
    for (volatile uint32_t i=0; i<n; i++){

    }
}
static inline void push_bit(int bit) {
    GPIO_BSRR(PANEL_PORT) = (CLOCK << 16) | (bit ? INPUT : (INPUT << 16));
    GPIO_BSRR(PANEL_PORT) = CLOCK;
}


static void push_word(uint32_t word){
    for (int i=31; i >=0; i--) {
        int bit = word >> i;
        push_bit(bit);
    }
}

static void select_row(uint8_t row){
    gpio_clear(GPIOC, ROW_PINS);
    gpio_set(GPIOC, (row & 0x0F) << 2);
}

static void write_row(uint8_t row, uint32_t red_top, uint32_t green_top, uint32_t blue_top, uint32_t red_bottom, uint32_t green_bottom, uint32_t blue_bottom){
    gpio_set(GPIOC, LATCH);

    push_word(green_bottom);
    push_word(blue_bottom);
    push_word(red_bottom);
    push_word(green_top);
    push_word(blue_top);
    push_word(red_top);
    select_row(row);
    gpio_clear(GPIOC, LATCH);
    
}

static void clear_fb(void){
    for (int r=0; r < 16; r++)
        for(int c=0; c <6; c++)
            fb[r][c] = 0;
}

static void set_pixel(int x, int y, int colour) {
    if (x < 0 || x >= WIDTH || y < 0 || y >= HEIGHT) {
    }
    else 
        fb[y % 16][(y / 16) * 3 + colour] |= 1u << (31 - x);
}

static void refresh(void) {
    for (uint8_t r = 0; r < 16; r++) {
    write_row(r, fb[r][0], fb[r][1], fb[r][2],
    fb[r][3], fb[r][4], fb[r][5]);
    delay(ROW_DELAY);
}
}

/* ---------------- joystick (ADC) helpers ---------------- */
static void adc_setup(void) {
    rcc_periph_clock_enable(RCC_GPIOA);
    rcc_periph_clock_enable(RCC_GPIOC);
    gpio_mode_setup(GPIOA, GPIO_MODE_ANALOG, GPIO_PUPD_NONE, JOY_A_PINS);
    gpio_mode_setup(GPIOC, GPIO_MODE_ANALOG, GPIO_PUPD_NONE, JOY_B_PINS);

    rcc_periph_clock_enable(RCC_ADC12);
    adc_power_off(ADC1);
    adc_set_clk_prescale(ADC1, ADC_CCR_CKMODE_DIV1);
    adc_disable_external_trigger_regular(ADC1);
    adc_set_right_aligned(ADC1);
    adc_set_sample_time_on_all_channels(ADC1, ADC_SMPR_SMP_61DOT5CYC);
    adc_set_resolution(ADC1, ADC_CFGR1_RES_12_BIT);
    adc_power_on(ADC1);
}

/* Returns 0..4095 (12-bit) for the given ADC channel */
static uint16_t read_adc(uint8_t channel) {
    uint8_t sequence[1] = { channel };
    adc_set_regular_sequence(ADC1, 1, sequence);
    adc_start_conversion_regular(ADC1);
    while (!(adc_eoc(ADC1))) {}
    return (uint16_t)adc_read_regular(ADC1);
}

/* Map raw joystick reading -> top row of the paddle (0 .. HEIGHT - PADDLE_LEN) */
static int joystick_to_paddle(int raw) {
    if (raw < JOY_MIN) raw = JOY_MIN;
    if (raw > JOY_MAX) raw = JOY_MAX;
    return (raw - JOY_MIN) * (HEIGHT - PADDLE_LEN) / (JOY_MAX - JOY_MIN);
}

int main(void) {
    rcc_clock_setup_pll(&rcc_hsi_configs[RCC_CLOCK_HSI_64MHZ]);
    rcc_periph_clock_enable(RCC_GPIOC); //Enable clock for GPIO Port C
    gpio_mode_setup(GPIOC, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, ALL_PINS );            //GPIO Port Name, GPIO Mode, GPIO Push Up Pull Down Mode, GPIO Pin Number
    gpio_set_output_options(GPIOC, GPIO_OTYPE_PP, GPIO_OSPEED_100MHZ, ALL_PINS);   //GPIO Port Name, GPIO Pin Driver Type, GPIO Pin Speed, GPIO Pin Number
    adc_setup();

    
    while (1){
        int p1 = joystick_to_paddle(read_adc(JOY1_CHANNEL));
        int p2 = joystick_to_paddle(read_adc(JOY2_CHANNEL));
        
        clear_fb();

        for(int i = 0; i <PADDLE_LEN; i++){
            set_pixel(0, p1 + i, RED);
            set_pixel(WIDTH-1, p2 + i, BLUE);
        }

        refresh();

        /*
        for (uint8_t r =0; r <16; r++){
            write_row(r, fb[r][0], fb[r][1], fb[r][2], fb[r][3], fb[r][4], fb[r][5]);
        } */
    }
}
