#pragma once
#include "common/types.h"
#include "process/job_table.h"

// Commands: ps, info, tree, run, jobs, kill, suspend, resume, priority, lab sched
class ProcessManager : public IModule {
public:
    void stop() override;  // resumes suspended jobs, so that none stays frozen
    bool canHandle(const Request& request) const override;
    void handle(const Request& request, const Send& send, HANDLE stopEvent) override;

    JobTable& jobs() { return jobs_; }

private:
    JobTable jobs_;  // shared by every pipe thread; it has its own mutex
};
