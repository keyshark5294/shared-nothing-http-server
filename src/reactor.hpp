#pragma once

#include <atomic>
#include <cstdint>

class Reactor {
public:
    Reactor() = default;
    Reactor(const Reactor&) = delete;
    Reactor& operator=(const Reactor&) = delete;
    ~Reactor();

    void open(std::uint16_t port);
    void wake();
    void run(const std::atomic<bool>& stopping);

private:
    int listener = -1;
    int poller = -1;
    int wakeFd = -1;
};
