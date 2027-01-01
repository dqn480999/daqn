#include <cstdio>
#include <cstdint>

int main() {
    static bool flags[1000000];
    for (int i = 0; i < 1000000; i++) flags[i] = true;
    int64_t count = 0;
    for (int i = 2; i < 1000000; i++) {
        if (flags[i]) {
            count++;
            for (int64_t j = (int64_t)i * i; j < 1000000; j += i) flags[j] = false;
        }
    }
    std::printf("%ld\n", count);
    return 0;
}
