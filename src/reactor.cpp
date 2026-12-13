#include "reactor.hpp"
#include "http.hpp"

#include <cerrno>
#include <charconv>
#include <chrono>
#include <iostream>
#include <netinet/in.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <strings.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <system_error>
#include <unistd.h>
#include <unordered_map>
#include <utility>

namespace {

struct Connection {
    explicit Connection(int socket) : fd(socket) {}
    Connection(const Connection&) = delete;
    Connection& operator=(const Connection&) = delete;
    ~Connection() { close(fd); }

    int fd;
    std::string input;
    std::string output;
    std::size_t written = 0;
    bool closeAfterWrite = false;
};

std::size_t frameSize(std::string_view input) {
    constexpr std::size_t maxHeader = 16 * 1024;
    constexpr std::size_t maxBody = 1024 * 1024;
    const auto end = input.find("\r\n\r\n");
    if (end == input.npos) {
        if (input.size() >= maxHeader || input.find("\n\n") != input.npos) {
            throw std::runtime_error("invalid headers");
        }
        return 0;
    }
    if (end + 4 > maxHeader) throw std::runtime_error("headers too large");

    std::size_t length = 0;
    bool seenLength = false;
    auto headers = input.substr(0, end + 2);
    headers.remove_prefix(headers.find("\r\n") + 2);
    while (!headers.empty()) {
        auto sep = headers.find("\r\n");
        auto line = headers.substr(0, sep);
        headers.remove_prefix(sep + 2);
        auto colon = line.find(':');
        if (colon == line.npos) throw std::runtime_error("invalid header");
        auto name = line.substr(0, colon);
        if (name.empty() || name.find_first_of(" \t\r\n") != name.npos) {
            throw std::runtime_error("invalid header name");
        }
        if (name.size() == 17 && strncasecmp(name.data(), "Transfer-Encoding", 17) == 0) {
            throw std::runtime_error("unsupported Transfer-Encoding");
        }
        if (name.size() != 14 || strncasecmp(name.data(), "Content-Length", 14) != 0) continue;
        if (seenLength) throw std::runtime_error("duplicate Content-Length");
        seenLength = true;
        auto value = line.substr(colon + 1);
        while (!value.empty() && (value.front() == ' ' || value.front() == '\t')) value.remove_prefix(1);
        while (!value.empty() && (value.back() == ' ' || value.back() == '\t')) value.remove_suffix(1);
        const char* last = value.data() + value.size();
        auto [ptr, error] = std::from_chars(value.data(), last, length);
        if (error != std::errc{} || ptr != last || length > maxBody) {
            throw std::runtime_error("invalid Content-Length");
        }
    }
    return end + 4 + length;
}

bool wantsClose(const Request& req) {
    auto field = req.headers.find("connection");
    if (field == req.headers.end()) return false;
    std::istringstream tokens(field->second);
    std::string token;
    while (std::getline(tokens, token, ',')) {
        auto first = token.find_first_not_of(" \t");
        if (first == token.npos) continue;
        auto size = token.find_last_not_of(" \t") - first + 1;
        if (size == 5 && strncasecmp(token.data() + first, "close", 5) == 0) return true;
    }
    return false;
}

void queueResponse(Connection& client, Response response) {
    response.headers["Content-Type"] = "application/json";
    client.output = serializeResponse(response);
    if (!client.closeAfterWrite) {
        constexpr std::string_view header = "\r\nConnection: close\r\n";
        auto pos = client.output.find(header);
        if (pos != std::string::npos) {
            client.output.replace(pos, header.size(), "\r\nConnection: keep-alive\r\n");
        }
    }
    client.written = 0;
}

bool prepareResponse(Connection& client, bool draining) {
    Response response{};
    try {
        auto size = frameSize(client.input);
        if (!size || client.input.size() < size) return false;
        Request req = parseRequest(client.input.substr(0, size));
        client.input.erase(0, size);
        client.closeAfterWrite = wantsClose(req) || (draining && client.input.empty());
        if (req.path != "/health") {
            response = {404, R"({"error":"not found"})", {}};
        } else if (req.method != "GET") {
            response = {405, R"({"error":"method not allowed"})", {}};
        } else {
            response = {200, R"({"status":"ok"})", {}};
        }
    } catch (const std::runtime_error&) {
        client.closeAfterWrite = true;
        response = {400, R"({"error":"bad request"})", {}};
    }
    queueResponse(client, std::move(response));
    return true;
}

bool watch(int poller, int operation, int fd, std::uint32_t events) {
    epoll_event event{};
    event.events = events;
    event.data.fd = fd;
    return epoll_ctl(poller, operation, fd, &event) == 0;
}

bool onReady(int poller, Connection& client, bool draining) {
    int fd = client.fd;
    bool reading = client.output.empty();
    if (reading) {
        char buffer[8192];
        ssize_t count = recv(fd, buffer, sizeof(buffer), 0);
        if (count < 0 && errno == EINTR) return true;
        if (count < 0 && errno == EAGAIN) return !draining || !client.input.empty();
        if (count < 0 || (count == 0 && client.input.empty())) return false;
        if (count == 0) {
            client.closeAfterWrite = true;
            queueResponse(client, {400, R"({"error":"incomplete request"})", {}});
        } else {
            client.input.append(buffer, count);
            if (!prepareResponse(client, draining)) return true;
        }
    }
    const auto& data = client.output;
    ssize_t count = send(fd, data.data() + client.written, data.size() - client.written, MSG_NOSIGNAL);
    if (count < 0 && (errno == EAGAIN || errno == EINTR)) {
        return watch(poller, EPOLL_CTL_MOD, fd, EPOLLOUT);
    }
    if (count <= 0) return false;
    client.written += count;
    if (client.written < data.size()) return watch(poller, EPOLL_CTL_MOD, fd, EPOLLOUT);
    if (client.closeAfterWrite || (draining && client.input.empty())) return false;

    client.output.clear();
    bool buffered = !client.input.empty() && prepareResponse(client, draining);
    if (reading && !buffered) return true;
    return watch(poller, EPOLL_CTL_MOD, fd, buffered ? EPOLLOUT : EPOLLIN);
}

void check(int result, const char* operation) {
    if (result < 0) throw std::system_error(errno, std::generic_category(), operation);
}

}

Reactor::~Reactor() {
    if (listener >= 0) close(listener);
    if (poller >= 0) close(poller);
    if (wakeFd >= 0) close(wakeFd);
}

void Reactor::open(std::uint16_t port) {
    listener = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    check(listener, "socket");
    int yes = 1;
    check(setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)), "SO_REUSEADDR");
    check(setsockopt(listener, SOL_SOCKET, SO_REUSEPORT, &yes, sizeof(yes)), "SO_REUSEPORT");

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);
    check(bind(listener, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)), "bind");
    check(listen(listener, SOMAXCONN), "listen");

    poller = epoll_create1(EPOLL_CLOEXEC);
    check(poller, "epoll_create1");
    wakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    check(wakeFd, "eventfd");
    if (!watch(poller, EPOLL_CTL_ADD, listener, EPOLLIN) ||
        !watch(poller, EPOLL_CTL_ADD, wakeFd, EPOLLIN | EPOLLONESHOT)) {
        check(-1, "epoll_ctl");
    }
}

void Reactor::wake() {
    while (eventfd_write(wakeFd, 1) < 0 && errno == EINTR) {}
}

void Reactor::run(const std::atomic<bool>& stopping) {
    std::unordered_map<int, Connection> clients;
    epoll_event events[128];
    using Clock = std::chrono::steady_clock;
    Clock::time_point deadline;
    bool draining = false;

    while (true) {
        if (stopping && !draining) {
            close(listener);
            listener = -1;
            draining = true;
            deadline = Clock::now() + std::chrono::seconds(5);
            for (auto it = clients.begin(); it != clients.end();) {
                auto& client = it->second;
                if (client.input.empty() && client.output.empty() && !onReady(poller, client, true)) {
                    it = clients.erase(it);
                } else {
                    ++it;
                }
            }
        }

        int timeout = -1;
        if (draining) {
            auto remaining = deadline - Clock::now();
            if (clients.empty() || remaining <= Clock::duration::zero()) return;
            timeout = static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(remaining).count());
        }
        int n = epoll_wait(poller, events, 128, timeout);
        if (n < 0 && errno == EINTR) continue;
        check(n, "epoll_wait");
        for (int i = 0; i < n; ++i) {
            if (stopping && !draining) break;
            int fd = events[i].data.fd;
            if (fd == wakeFd) continue;
            if (fd == listener) {
                int client = accept4(listener, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
                if (client < 0 && (errno == EAGAIN || errno == EINTR || errno == ECONNABORTED)) continue;
                if (client < 0) {
                    int error = errno;
                    if (error == EBADF || error == EINVAL || error == ENOTSOCK) check(client, "accept4");
                    std::cerr << "accept4: " << std::error_code(error, std::generic_category()).message() << '\n';
                    continue;
                }
                clients.try_emplace(client, client);
                if (!watch(poller, EPOLL_CTL_ADD, client, EPOLLIN)) clients.erase(client);
                continue;
            }
            auto it = clients.find(fd);
            if (it == clients.end()) continue;
            if ((events[i].events & EPOLLERR) || !onReady(poller, it->second, draining)) {
                clients.erase(it);
            }
        }
    }
}
