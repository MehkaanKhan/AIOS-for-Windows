#include "check.h"
#include "process/process_manager.h"
#include "process/system_info.h"

// TODO (Baidar): use TEST_CHILD as the target. Never touch other processes.
int main() {
    CHECK(GetFileAttributesA(TEST_CHILD) != INVALID_FILE_ATTRIBUTES);

    ProcessManager m;
    CHECK(m.canHandle({"ps", {}}));
    CHECK(m.canHandle({"lab", {{"name", "sched"}}}));
    CHECK(!m.canHandle({"cpu", {}}));

    SystemInfo info;
    CHECK(info.canHandle({"whoami", {}}));
    CHECK(!info.canHandle({"ps", {}}));
    return finish();
}
