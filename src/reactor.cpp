#include "reactor.hpp"
#include "router.hpp"

#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <mutex>
#include <netinet/in.h>
#include <pthread.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <utility>

namespace {
using Clock = std::chrono::steady_clock;
using Token = std::uint64_t;
constexpr Token listenerToken = 0;
constexpr Token inboxToken = 1;

int checked(int result, const char* operation) {
    if (result < 0) throw std::system_error(errno, std::generic_category(), operation);
    return result;
}

struct Fd {
    explicit Fd(int value) : value(value) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { reset(); }
    void reset() {
        if (value >= 0) close(std::exchange(value, -1));
    }
    int value;
};

class Reactor;
struct Server {
    std::vector<std::unique_ptr<Reactor>> reactors;
    std::atomic<Id> nextId{1};
    std::atomic<bool> stopping{false};
    std::atomic<bool> failed{false};
    std::atomic<unsigned> drained{0};
};

struct Connection {
    explicit Connection(int socket) : fd(socket) {}
    Fd fd;
    std::string input;
    std::string output;
    std::size_t written = 0;
    bool persistent = true;
    bool waiting = false;
    Page page;
    unsigned outstanding = 0;
    std::vector<Item> parts;
};

class Reactor {
public:
    Reactor(Server& server, std::uint16_t port);
    void run();
    void wake();

private:
    using Task = std::function<void()>;
    Server& server;
    Fd poller{checked(epoll_create1(EPOLL_CLOEXEC), "epoll_create1")};
    Fd inbox{checked(eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC), "eventfd")};
    Fd listener{checked(socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0), "socket")};
    std::mutex queueLock;
    std::vector<Task> queue;
    Shard shard;
    std::unordered_map<Token, Connection> clients;
    Token nextToken = 2;
    bool draining = false;
    bool done = false;
    Clock::time_point deadline;

    void post(Task task);
    void runTasks();
    void acceptClients();
    void drive(Token token);
    void dispatch(Token token, Connection& client, Route work);
    void receivePart(Token token, std::vector<Item> items);
    void reply(Connection& client, const Response& response);
    void startDrain();
};

Reactor::Reactor(Server& server, std::uint16_t port) : server(server) {
    int yes = 1;
    for (int option : {SO_REUSEADDR, SO_REUSEPORT}) {
        checked(setsockopt(listener.value, SOL_SOCKET, option, &yes, sizeof(yes)), "setsockopt");
    }
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    checked(bind(listener.value, reinterpret_cast<sockaddr*>(&address), sizeof(address)), "bind");
    checked(listen(listener.value, SOMAXCONN), "listen");
    epoll_event event{};
    event.events = EPOLLIN;
    event.data.u64 = listenerToken;
    checked(epoll_ctl(poller.value, EPOLL_CTL_ADD, listener.value, &event), "register listener");
    event.data.u64 = inboxToken;
    checked(epoll_ctl(poller.value, EPOLL_CTL_ADD, inbox.value, &event), "register inbox");
}

void Reactor::wake() {
    // EAGAIN means the counter is already readable.
    while (eventfd_write(inbox.value, 1) < 0 && errno == EINTR) {}
}

void Reactor::post(Task task) {
    {
        std::lock_guard lock(queueLock);
        queue.push_back(std::move(task));
        if (queue.size() != 1) return;
    }
    wake();
}

void Reactor::runTasks() {
    eventfd_t count;
    while (eventfd_read(inbox.value, &count) < 0 && errno == EINTR) {}
    std::vector<Task> pending;
    {
        std::lock_guard lock(queueLock);
        pending.swap(queue);
    }
    for (auto& task : pending) task();
}

void Reactor::acceptClients() {
    for (int i = 0; i < 128 && !server.stopping; ++i) {
        int fd = accept4(listener.value, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == EMFILE || errno == ENFILE) break;
            checked(fd, "accept4");
        }
        auto token = nextToken++;
        clients.try_emplace(token, fd);
        epoll_event event{};
        event.events = EPOLLIN | EPOLLONESHOT;
        event.data.u64 = token;
        if (epoll_ctl(poller.value, EPOLL_CTL_ADD, fd, &event) < 0) clients.erase(token);
    }
}

void Reactor::reply(Connection& client, const Response& response) {
    client.waiting = false;
    if (draining && client.input.empty()) client.persistent = false;
    client.output = serializeResponse(response, client.persistent);
    client.written = 0;
}

void Reactor::receivePart(Token token, std::vector<Item> items) {
    auto it = clients.find(token);
    if (it == clients.end()) return;
    auto& client = it->second;
    client.parts.insert(client.parts.end(), std::make_move_iterator(items.begin()),
                        std::make_move_iterator(items.end()));
    if (--client.outstanding == 0) {
        reply(client, mergeList(client.page, std::move(client.parts)));
        drive(token);
    }
}

void Reactor::dispatch(Token token, Connection& client, Route work) {
    if (auto* response = std::get_if<Response>(&work)) {
        reply(client, *response);
        return;
    }
    if (auto* command = std::get_if<Command>(&work)) {
        auto* owner = server.reactors[command->id % server.reactors.size()].get();
        if (owner == this) {
            reply(client, shard.handle(*command));
            return;
        }
        // Only the owner touches the item. Only the originating reactor touches the socket.
        client.waiting = true;
        owner->post([this, owner, token, cmd = std::move(*command)] {
            auto result = owner->shard.handle(cmd);
            post([this, token, result = std::move(result)] {
                auto it = clients.find(token);
                if (it == clients.end()) return;
                reply(it->second, result);
                drive(token);
            });
        });
        return;
    }

    auto page = std::get<Page>(work);
    client.parts = shard.list(page);
    if (server.reactors.size() == 1 || !page.limit) {
        reply(client, mergeList(page, std::move(client.parts)));
        return;
    }
    client.waiting = true;
    client.page = page;
    client.outstanding = server.reactors.size() - 1;
    for (auto& worker : server.reactors) {
        auto* owner = worker.get();
        if (owner == this) continue;
        owner->post([this, owner, token, page] {
            auto items = owner->shard.list(page);
            post([this, token, items = std::move(items)]() mutable {
                receivePart(token, std::move(items));
            });
        });
    }
}

// One outstanding request per connection. EPOLLONESHOT stays disarmed while a
// remote shard works, so subsequent pipelined requests cannot overtake it.
void Reactor::drive(Token token) {
    auto it = clients.find(token);
    if (it == clients.end()) return;
    auto& client = it->second;
    if (client.waiting) return;
    unsigned completed = 0;
    int fd = client.fd.value;
    epoll_event event{};
    event.data.u64 = token;
    for (;;) {
        if (!client.output.empty()) {
            auto bytes = send(fd, client.output.data() + client.written,
                              client.output.size() - client.written, MSG_NOSIGNAL);
            if (bytes < 0 && errno == EINTR) continue;
            if (bytes < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
                event.events = EPOLLOUT | EPOLLONESHOT;
                break;
            }
            if (bytes <= 0) {
                clients.erase(it);
                return;
            }
            client.written += bytes;
            if (client.written != client.output.size()) continue;
            client.output.clear();
            if (!client.persistent || (draining && client.input.empty())) {
                clients.erase(it);
                return;
            }
            if (++completed == 32) {
                // Yield to other sockets even if this client keeps sending.
                event.events = (client.input.empty() ? EPOLLIN : EPOLLOUT) | EPOLLONESHOT;
                break;
            }
        }

        if (!client.input.empty()) {
            auto frame = parseNext(client.input);
            if (frame.status == ParseStatus::Error) {
                client.persistent = false;
                reply(client, errorResponse(400));
                continue;
            }
            if (frame.status == ParseStatus::Complete) {
                client.input.erase(0, frame.consumed);
                client.persistent = keepAlive(frame.request);
                try {
                    dispatch(token, client, route(frame.request, server.nextId));
                } catch (const std::exception&) {
                    client.persistent = false;
                    reply(client, errorResponse(500));
                }
                if (client.waiting) return;
                continue;
            }
        }
        char buffer[16384];
        auto bytes = recv(fd, buffer, sizeof(buffer), 0);
        if (bytes < 0 && errno == EINTR) continue;
        if (bytes < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (draining && client.input.empty()) {
                clients.erase(it);
                return;
            }
            event.events = EPOLLIN | EPOLLONESHOT;
            break;
        }
        if (bytes == 0 && !client.input.empty()) {
            client.persistent = false;
            reply(client, errorResponse(400));
            continue;
        }
        if (bytes <= 0) {
            clients.erase(it);
            return;
        }
        client.input.append(buffer, bytes);
    }
    if (epoll_ctl(poller.value, EPOLL_CTL_MOD, fd, &event) < 0) clients.erase(it);
}

void Reactor::startDrain() {
    listener.reset();
    draining = true;
    deadline = Clock::now() + std::chrono::seconds(5);
    for (auto it = clients.begin(); it != clients.end();) {
        auto current = it++;
        if (!current->second.waiting) drive(current->first);
    }
}

void Reactor::run() {
    std::array<epoll_event, 256> events;
    while (!server.failed) {
        if (server.stopping && !draining) startDrain();
        if (draining) {
            if (Clock::now() >= deadline) clients.clear();
            if (!done && clients.empty()) {
                done = true;
                ++server.drained;
            }
            // Even a reactor without clients may still own data another reactor needs.
            if (server.drained == server.reactors.size()) return;
        }
        int count = epoll_wait(poller.value, events.data(), events.size(), draining ? 20 : -1);
        if (count < 0 && errno == EINTR) continue;
        checked(count, "epoll_wait");
        for (int i = 0; i < count; ++i) {
            auto token = events[i].data.u64;
            if (token == inboxToken) runTasks();
            else if (token == listenerToken) acceptClients();
            else drive(token);
        }
    }
}
} // namespace

int runServer(std::uint16_t port, unsigned threads) {
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    int rc = pthread_sigmask(SIG_BLOCK, &signals, nullptr);
    if (rc) throw std::system_error(rc, std::generic_category(), "pthread_sigmask");

    Server server;
    for (unsigned i = 0; i < threads; ++i) {
        server.reactors.push_back(std::make_unique<Reactor>(server, port));
    }
    std::vector<std::thread> workers;
    workers.reserve(threads);
    try {
        for (auto& worker : server.reactors) {
            workers.emplace_back([&server, reactor = worker.get()] {
                try {
                    reactor->run();
                } catch (const std::exception& error) {
                    std::cerr << "reactor: " << error.what() << '\n';
                    server.failed = true;
                    for (auto& peer : server.reactors) peer->wake();
                }
            });
        }
        std::cout << "listening 0.0.0.0:" << port << " (threads " << threads << ")" << std::endl;
        const timespec interval{0, 200000000};
        while (!server.failed && sigtimedwait(&signals, nullptr, &interval) < 0) {
            if (errno != EAGAIN && errno != EINTR) checked(-1, "sigtimedwait");
        }
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        server.failed = true;
    }
    server.stopping = true;
    for (auto& worker : server.reactors) worker->wake();
    for (auto& worker : workers) worker.join();
    return server.failed ? 1 : 0;
}
