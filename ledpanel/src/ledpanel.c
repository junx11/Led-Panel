#include "libopencm3/stm32/rcc.h"   //Needed to enable clocks for particular GPIO ports
#include "libopencm3/stm32/gpio.h"  //Needed to define things on the GPIO
int CLOCK = GPIO7;
int INPUT = GPIO6;
int LATCH = GPIO8;
int ROW_PINS = (GPIO2 | GPIO3 | GPIO4 | GPIO5);
int ALL_PINS = (GPIO2 | GPIO3 | GPIO4 | GPIO5 | GPIO6 | GPIO7 | GPIO8);
uint32_t fb[16][6] = {0};

static void push_bit(int bit) {
    gpio_clear(GPIOC, CLOCK);
    if (bit){
        gpio_set(GPIOC, INPUT);
    } else {
        gpio_clear(GPIOC, INPUT);
    }
    gpio_set(GPIOC, CLOCK);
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
    gpio_clear(GPIOC, LATCH);

    select_row(row);
    push_word(green_bottom);
    push_word(blue_bottom);
    push_word(red_bottom);
    push_word(green_top);
    push_word(blue_top);
    push_word(red_top);

    gpio_set(GPIOC, LATCH);
}
int main(void) {
    rcc_periph_clock_enable(RCC_GPIOC); //Enable clock for GPIO Port C
    gpio_mode_setup(GPIOC, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, ALL_PINS );            //GPIO Port Name, GPIO Mode, GPIO Push Up Pull Down Mode, GPIO Pin Number
    gpio_set_output_options(GPIOC, GPIO_OTYPE_PP, GPIO_OSPEED_100MHZ, ALL_PINS);   //GPIO Port Name, GPIO Pin Driver Type, GPIO Pin Speed, GPIO Pin Number

    fb[0][0] = 0xFFFFFFFFu;
    fb[15][3] = 0xFFFFFFFFu;

    
    

    while (1){
        for (uint8_t r =0; r <16; r++){
            write_row(r, fb[r][0], fb[r][1], fb[r][2], fb[r][3], fb[r][4], fb[r][5]);
        }
    }
}
