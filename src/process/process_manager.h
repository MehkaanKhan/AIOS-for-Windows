#pragma once
#include "common/types.h"

// Commands: ps, info, tree, run, jobs, kill, suspend, resume, priority, lab sched
class ProcessManager : public IModule {
public:
    bool canHandle(const Request& request) const override;
    void handle(const Request& request, const Send& send, HANDLE stopEvent) override;
};
