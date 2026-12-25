#pragma once
#include "common/types.h"

// Commands: cpu, mem, top, monitor
class Monitor : public IModule {
public:
    bool canHandle(const Request& request) const override;
    void handle(const Request& request, const Send& send, HANDLE stopEvent) override;
};
