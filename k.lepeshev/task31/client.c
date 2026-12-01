#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>

#define SOCKET_PATH "task31.sock"

int writeAll(int fd, const char *text, size_t length){
    ssize_t n = 0;
    while(length > 0){
        n = write(fd, text, length);

        if(n == -1){
            if(errno == EINTR)
                continue;

            return -1;
        }

        if(n == 0){
            errno = EIO;
            return -1;
        }

        text += n;
        length -= (size_t)n;
    }

    return 0;
}

int main(void){
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);

    if(fd == -1){
        perror("socket");
        exit(1);
    }

    struct sockaddr_un addr;

    memset(&addr, 0, sizeof(addr));

    addr.sun_family = AF_UNIX;

    strncpy(addr.sun_path, SOCKET_PATH, sizeof(addr.sun_path) - 1);

    if(connect(fd, (struct sockaddr*)&addr, sizeof(addr)) == -1){
        perror("connect");
        close(fd);
        exit(1);
    }

    char buffer[256];
    ssize_t n = 0;
    int result = 0;

    while(1){
        n = read(STDIN_FILENO, buffer, sizeof(buffer));

        if(n == -1){
            if(errno == EINTR)
                continue;

            perror("read stdin");
            result = 1;
            break;
        }

        if(n == 0)
            break;

        if(writeAll(fd, buffer, (size_t)n) == -1){
            perror("write socket");
            result = 1;
            break;
        }
    }

    close(fd);

    exit(result);
}