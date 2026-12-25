#include "check.h"
#include "ipc/pipe_client.h"

// TODO (Mehkaan): message encoding, several clients, disconnects and shutdown.
int main() {
    Response reply;
    sendRequest({"status", {}}, [&](const Response& r) { reply = r; return true; });
    CHECK(reply.code == ErrorCode::WorkerUnavailable);
    return finish();
}
