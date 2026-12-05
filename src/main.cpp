#include <iostream>
#include <cstring>
#include <string>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>
#include "http.hpp"


int main() {
    
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd == -1) { std::cerr << "socket failed\n"; return 1; }


    sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(8080);    

    if (bind(fd, (sockaddr*)&addr, sizeof(addr)) == -1){
        std::cerr << "bind failed\n";
        return 1;

    }

    if (listen(fd, SOMAXCONN) == -1){
        std::cerr << "listen failed\n";
        return 1;
    }

    std::cout << "listening on port 8080\n";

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
        write(client_fd, out.c_str(), out.size());
        close(client_fd);
    
    
    }

    close(fd);
    return 0;
}
