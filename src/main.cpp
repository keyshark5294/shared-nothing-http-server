#include <iostream>
#include <cstring>
#include <string>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include "http.hpp"
#include <algorithm> 
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <charconv>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <strings.h>
#include <sys/epoll.h>
#include <unordered_map>
#include <utility>


namespace {

struct Options {
    std::uint16_t port = 8080;
    unsigned threads = std::max(1u, std::thread::hardware_concurrency());
};


bool parseNumber(const std::string& text, unsigned long min, unsigned long max, unsigned long& out){
    if (text.empty() || text[0] == '-') { return false; }

    char* end = nullptr;
    errno = 0;
    unsigned long value = std::strtoul(text.c_str(), &end, 10);

    if (errno != 0 || *end != '\0' || value < min || value > max){ return false; }

    out = value;

    return true;
}


void printUsage(const char* prog){
    std::cerr << "usage: " << prog << " --port <1-65535> --threads <1-1024>\n"; 
}


bool parseArgs(int argc, char** argv, Options& opts){
    for (int i = 1; i < argc; ++i){
        std::string arg = argv[i];
        std::string name = arg;
        std::string value;
        bool hasValue = false;

        auto eq = arg.find('=');

        if (eq != std::string::npos){
            name = arg.substr(0, eq);
            value = arg.substr(eq + 1);
            hasValue = true;
        }

        if (name != "--port" && name != "--threads"){
            std::cerr << "unknown argument: " << arg << "\n"; 
            return false;
        }

        if (!hasValue){
            if (i + 1 >= argc){
                std::cerr << name << " needs a value\n";
                return false;
            }
            value = argv[++i];
        }

        unsigned long number = 0;

        if (name == "--port"){
            if (!parseNumber(value, 1, 65535, number)){
                std::cerr << "invalid port: " << value << "\n";
                return false;
            }
            opts.port = static_cast<std::uint16_t>(number);
        }

        else{
            if (!parseNumber(value, 1, 1024, number)){
                std::cerr << "Invalid thread count: " << value << "\n";
                return false;
            }
            opts.threads = static_cast<unsigned>(number);
        }
    }
    return true;
}


struct Connection {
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

bool prepareResponse(Connection& client) {
    Response response{};
    try {
        auto size = frameSize(client.input);
        if (!size || client.input.size() < size) return false;
        Request req = parseRequest(client.input.substr(0, size));
        client.input.erase(0, size);
        client.closeAfterWrite = wantsClose(req);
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

bool onReady(int poller, int fd, Connection& client) {
    bool reading = client.output.empty();
    if (reading) {
        char buffer[8192];
        ssize_t count = recv(fd, buffer, sizeof(buffer), 0);
        if (count < 0 && (errno == EAGAIN || errno == EINTR)) return true;
        if (count < 0 || (count == 0 && client.input.empty())) return false;
        if (count == 0) {
            client.closeAfterWrite = true;
            queueResponse(client, {400, R"({"error":"incomplete request"})", {}});
        } else {
            client.input.append(buffer, count);
            if (!prepareResponse(client)) return true;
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
    if (client.closeAfterWrite) return false;

    client.output.clear();
    bool buffered = !client.input.empty() && prepareResponse(client);
    if (reading && !buffered) return true;
    return watch(poller, EPOLL_CTL_MOD, fd, buffered ? EPOLLOUT : EPOLLIN);
}

int runReactor(int listener) {
    int poller = epoll_create1(EPOLL_CLOEXEC);
    if (poller < 0) {
        std::cerr << "epoll_create1: " << strerror(errno) << '\n';
        return 1;
    }
    if (!watch(poller, EPOLL_CTL_ADD, listener, EPOLLIN)) {
        std::cerr << "epoll_ctl: " << strerror(errno) << '\n';
        close(poller);
        return 1;
    }
    std::unordered_map<int, Connection> clients;
    epoll_event events[128];
    bool running = true;
    while (running) {
        int n = epoll_wait(poller, events, 128, -1);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) {
            std::cerr << "epoll_wait: " << strerror(errno) << '\n';
            break;
        }
        for (int i = 0; i < n; ++i) {
            int fd = events[i].data.fd;
            if (fd == listener) {
                int client = accept4(listener, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
                if (client < 0) {
                    int error = errno;
                    if (error == EAGAIN || error == EINTR || error == ECONNABORTED) continue;
                    std::cerr << "accept4: " << strerror(error) << '\n';
                    if (error == EBADF || error == EINVAL || error == ENOTSOCK) {
                        running = false;
                        break;
                    }
                    continue;
                }
                if (watch(poller, EPOLL_CTL_ADD, client, EPOLLIN)) clients.try_emplace(client);
                else close(client);
                continue;
            }
            auto it = clients.find(fd);
            if (it == clients.end()) continue;
            if ((events[i].events & EPOLLERR) || !onReady(poller, fd, it->second)) {
                close(fd);
                clients.erase(it);
            }
        }
    }
    for (const auto& entry : clients) close(entry.first);
    close(poller);
    return 1;
}
}

int main(int argc, char** argv) {
    
    Options opts;

    if (!parseArgs(argc, argv, opts)){
        printUsage(argv[0]);
        return 2;
    }

    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd == -1) { std::cerr << "socket failed\n"; return 1; }

    int yes = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) == -1){
        std::cerr << "setsocketopt(SO_REUSEADDR) failed" << strerror(errno) << "\n";
        return 1;
    }

    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(opts.port);    

    if (bind(fd, (sockaddr*)&addr, sizeof(addr)) == -1){
        std::cerr << "bind failed\n";
        return 1;

    }

    if (listen(fd, SOMAXCONN) == -1){
        std::cerr << "listen failed\n";
        return 1;
    }

    std::cout << "listening 0.0.0.0:" << opts.port << " (one reactor)" << std::endl;
    int result = runReactor(fd);
    close(fd);
    return result;
}
