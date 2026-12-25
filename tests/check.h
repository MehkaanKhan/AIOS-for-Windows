// Minimal test helper: CHECK records a failure, and finish() sets the exit code.
#pragma once
#include <cstdio>

inline int& failures() {
    static int count = 0;
    return count;
}

#define CHECK(condition)                                                        \
    do {                                                                        \
        if (!(condition)) {                                                     \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition);  \
            ++failures();                                                       \
        }                                                                       \
    } while (0)

inline int finish() {
    if (failures() == 0) std::puts("all checks passed");
    return failures() == 0 ? 0 : 1;
}
