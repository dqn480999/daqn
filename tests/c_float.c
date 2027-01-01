#include <stdio.h>
double c_scale(double x, double k) {
    return x * k;
}

float c_addf(float a, float b) {
    return a + b;
}

double c_ten(double a, double b, double c, double d, double e, double f, double g, double h, double i, double j) {
    return a + b + c + d + e + f + g + h + i + j;
}

double daqn_float_mix(double a, double b, long c, float x, double y);

int main(void) {
    printf("%.3f %.3f %.3f\n", daqn_float_mix(1.5, 2.25, 3, 4.25f, 0.5), c_scale(2.5, 4.0), (double)c_addf(1.25f, 2.5f));
    printf("%.3f\n", daqn_float_mix(-1.0, 0.5, 10, 2.5f, 3.0));
    return 0;
}
