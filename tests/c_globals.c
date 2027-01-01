#include <stdint.h>

int64_t c_counter = 5;
int64_t c_table[4] = {10, 20, 30, 40};

void c_bump(int64_t by) {
    c_counter += by;
}
