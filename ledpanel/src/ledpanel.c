#include "libopencm3/stm32/rcc.h"   //Needed to enable clocks for particular GPIO ports
#include "libopencm3/stm32/gpio.h"  //Needed to define things on the GPIO

int main(void) {
    rcc_periph_clock_enable(RCC_GPIOC); //Enable clock for GPIO Port A
    gpio_mode_setup(GPIOC, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, GPIO2 | GPIO3 | GPIO4 | GPIO6 | GPIO7 | GPIO8 );            //GPIO Port Name, GPIO Mode, GPIO Push Up Pull Down Mode, GPIO Pin Number
    gpio_set_output_options(GPIOC, GPIO_OTYPE_PP, GPIO_OSPEED_100MHZ, GPIO2 | GPIO3 | GPIO4 | GPIO6 | GPIO7 | GPIO8);   //GPIO Port Name, GPIO Pin Driver Type, GPIO Pin Speed, GPIO Pin Number
    
    int clock = GPIO7;
    int input = GPIO6;
    int latch = GPIO8;

    gpio_set(GPIOC, latch);

    gpio_clear(GPIOC, GPIO2);
    gpio_clear(GPIOC, GPIO3);
    gpio_clear(GPIOC, GPIO4);
    gpio_clear(GPIOC, GPIO5);
    gpio_set(GPIOC, GPIO2);

    for (int i=0; i<32; i++) {
        
        gpio_clear(GPIOC, clock);
        gpio_set(GPIOC, input);
        gpio_set(GPIOC, clock);
    }
    gpio_clear(GPIOC, latch);

}
