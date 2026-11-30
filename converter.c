#include <stdio.h>
int main(int argc, char *argv[]) {

    float celsius;
    printf("Enter a celsius value: \n");
    scanf("%f", &celsius);

    float farenheit = ((celsius * 1.8) + 32);
    printf("The farenheit is %f\n", farenheit);
    return 0;
}
