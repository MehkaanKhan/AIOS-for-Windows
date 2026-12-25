#include "check.h"
#include "client/parser.h"

// TODO (Abdullah): valid, invalid, quoted and boundary inputs.
int main() {
    Request request;
    std::string error;
    CHECK(!parseCommand("kil 40", request, error));
    CHECK(!error.empty());
    return finish();
}
