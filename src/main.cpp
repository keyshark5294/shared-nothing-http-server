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


bool sendAll(int fd, const char* data, std::size_t size){
    std::size_t sent = 0;

    while (sent < size){
        ssize_t n = send(fd, data + sent, size - sent, MSG_NOSIGNAL);

        if(n < 0){
            if (errno == EINTR){ continue; }
            return false;
        }
        sent += static_cast<std::size_t>(n);
    }
    return true;
}


}

int main(int argc, char** argv) {
    
    Options opts;

    if (!parseArgs(argc, argv, opts)){
        printUsage(argv[0]);
        return 2;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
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

    std::cout << "listening 0.0.0.0: " << opts.port << "(threads" << opts.threads << ")" << std::endl;

    while(true){
        int client_fd = accept(fd, nullptr, nullptr);

        if (client_fd == -1){ continue; }

        char buffer[4096];
        ssize_t n = read(client_fd, buffer, sizeof(buffer));

        if (n <= 0){
            close(client_fd);
            continue; 
        }

        std::string raw(buffer, n);

        Response resp;

        try{
            Request req = parseRequest(raw);

            if (req.path == "/health"){
                resp.status = 200;
                resp.body = R"({"status":"ok"})";

            }

            else{
                resp.status = 404;
                resp.body = "not found";
            }
        }
        
        catch(const std::exception& e){
            resp.status = 400;
            resp.body = "bad requet";    
        }

        std::string out = serializeResponse(resp);
        if (!sendAll(client_fd, out.data(), out.size())){
            std::cerr << "send failed: " << strerror(errno) << "\n";
        }
        close(client_fd);
    
    
    }

    close(fd);
    return 0;
}
