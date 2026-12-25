#include "ipc/pipe_client.h"

// TODO (Mehkaan): connect to \\.\pipe\aios, write the request, read the frames.
void sendRequest(const Request&, const Send& onReply) {
    onReply(Response::error(ErrorCode::WorkerUnavailable, "The pipe client is not implemented yet"));
}
