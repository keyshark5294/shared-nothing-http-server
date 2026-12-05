#include <iostream>
#include <cstring>
#include <sys/socket.h>
#include <netinet/in.h>
#include <unistd.h>


int main() {
    
    int fd = socket(AF_INET, SOCK_STREAM, 0);

    if (fd != -1){
        sockaddr_in addr;
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = INADDR_ANY;
        addr.sin_port = htons(8080);

        bind(fd, (sockaddr*)&addr, sizeof(addr));

        listen(fd, SOMAXCONN);

        std::cout << "listening on port 8080\n";

        const char* response = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";

        int client_fd = accept(fd, nullptr, nullptr);

        if (client_fd == -1){
            std::cerr << "accept failed\n";
            return 1;
        }
        
        write(client_fd, response, strlen(response)); 

        close(fd);
        close(client_fd);
    }

    
    return 0;
}
