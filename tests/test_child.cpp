// A harmless process for tests to control. It always ends by itself.
//   test_child spin [seconds]   use one core    (default 30)
//   test_child sleep [seconds]  use no CPU      (default 30)
//   test_child exit CODE        end at once with this exit code
#include <windows.h>

#include <cstdlib>
#include <cstring>

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    int value = argc > 2 ? std::atoi(argv[2]) : 30;
    if (std::strcmp(argv[1], "exit") == 0) return value;
    ULONGLONG end = GetTickCount64() + value * 1000ULL;
    if (std::strcmp(argv[1], "sleep") == 0) Sleep(value * 1000);
    else if (std::strcmp(argv[1], "spin") == 0) while (GetTickCount64() < end) {}
    else return 2;
    return 0;
}
