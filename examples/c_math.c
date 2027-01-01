#include <stdint.h>

int64_t c_gcd(int64_t a, int64_t b) {
    while (b != 0) {
        int64_t t = a % b;
        a = b;
        b = t;
    }
    return a < 0 ? -a : a;
}

int64_t c_dot(const int64_t *a, const int64_t *b, int64_t n) {
    int64_t s = 0;
    for (int64_t i = 0; i < n; i++) s += a[i] * b[i];
    return s;
}

int64_t c_strlen(const char *s) {
    int64_t n = 0;
    while (s[n]) n++;
    return n;
}
