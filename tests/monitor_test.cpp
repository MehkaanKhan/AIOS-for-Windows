#include "check.h"
#include "monitor/monitor.h"

// TODO (Abdullah): ring buffer, CPU formula and memory values.
int main() {
    Monitor m;
    CHECK(m.canHandle({"cpu", {}}));
    CHECK(!m.canHandle({"ps", {}}));
    return finish();
}
