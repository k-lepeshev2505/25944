#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <ctype.h>
#include <time.h>

#define SOCKET_PATH "task32.sock"

#define SEND_COUNT 200
#define SEND_DELAY_NS 20000000L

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

int main(int argc, char *argv[]){
    if(argc != 2){
        fprintf(stderr, "Usage: %s character\n", argv[0]);
        exit(1);
    }

    if(argv[1][0] == '\0' || argv[1][1] != '\0' || !isprint((unsigned char)argv[1][0])){
        fprintf(stderr, "Expected one printable character\n");
        exit(1);
    }

    char symbol = argv[1][0];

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

    int result = 0;

    for(int i=0; i < SEND_COUNT; i++){
        if(writeAll(fd, &symbol, 1) == -1){
            perror("write socket");
            result = 1;
            break;
        }

        if(i + 1 < SEND_COUNT){
            struct timespec delay = {0, SEND_DELAY_NS};

            while(nanosleep(&delay, &delay) == -1){
                if(errno == EINTR)
                    continue;

                perror("nanosleep");
                result = 1;
                break;
            }

            if(result != 0)
                break;
        }
    }

    close(fd);

    exit(result);
}