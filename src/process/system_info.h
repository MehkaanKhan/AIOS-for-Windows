#pragma once
#include "common/types.h"

// Commands: svc, whoami (read-only)
class SystemInfo : public IModule {
public:
    bool canHandle(const Request& request) const override;
    void handle(const Request& request, const Send& send, HANDLE stopEvent) override;
};
