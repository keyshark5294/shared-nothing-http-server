#include "reactor.hpp"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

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

}

int main(int argc, char** argv) {
    Options opts;
    if (!parseArgs(argc, argv, opts)) {
        printUsage(argv[0]);
        return 2;
    }

    std::atomic<bool> failed{false};
    std::vector<Reactor> reactors(opts.threads);
    std::vector<std::thread> workers;
    try {
        for (auto& reactor : reactors) reactor.open(opts.port);
        workers.reserve(opts.threads);
        for (auto& reactor : reactors) {
            workers.emplace_back([&reactor, &failed] {
                try {
                    reactor.run(failed);
                } catch (const std::exception& error) {
                    failed = true;
                    std::cerr << error.what() << '\n';
                }
            });
        }
        std::cout << "listening 0.0.0.0:" << opts.port << " (" << opts.threads << " reactors)" << std::endl;
    } catch (const std::exception& error) {
        failed = true;
        std::cerr << error.what() << '\n';
    }

    for (auto& worker : workers) worker.join();
    return failed ? 1 : 0;
}
