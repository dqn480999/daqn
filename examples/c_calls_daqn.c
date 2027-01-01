#include <stdio.h>
#include <stdint.h>

int64_t daqn_fib(int64_t n);
int64_t daqn_add(int64_t a, int64_t b);

int main(void) {
    printf("%ld %ld\n", daqn_fib(10), daqn_add(40, 2));
    return 0;
}
