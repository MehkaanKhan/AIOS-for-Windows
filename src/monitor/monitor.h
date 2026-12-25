#pragma once
#include "common/types.h"
#include "monitor/sampler.h"

// Commands: cpu, mem, top, monitor
class Monitor : public IModule {
public:
    void start(HANDLE stopEvent) override;
    void stop() override;
    bool canHandle(const Request& request) const override;
    void handle(const Request& request, const Send& send, HANDLE stopEvent) override;

private:
    Response cpu() const;
    Response mem() const;
    Response top(const Request& request) const;
    void stream(const Request& request, const Send& send) const;
    Response notReady() const;

    Sampler sampler_;
};
