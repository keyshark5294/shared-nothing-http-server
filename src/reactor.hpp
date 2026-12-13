#pragma once

#include <cstdint>

class Reactor {
public:
    Reactor() = default;
    Reactor(const Reactor&) = delete;
    Reactor& operator=(const Reactor&) = delete;
    ~Reactor();

    void open(std::uint16_t port);
    void run();

private:
    int listener = -1;
    int poller = -1;
};
