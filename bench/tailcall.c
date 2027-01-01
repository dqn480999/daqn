#include <stdint.h>

int64_t sum_tail(int64_t n, int64_t acc) {
    if (n == 0) return acc;
    return sum_tail(n - 1, acc + n);
}

int main(void) {
    return (int32_t)(sum_tail(100000000, 0) & 0xFFFF);
}
