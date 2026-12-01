#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <ctype.h>
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <poll.h>
#include <signal.h>

#define SOCKET_PATH "task31.sock"
#define MAX_CLIENTS 10
#define MAX_FDS (MAX_CLIENTS + 1)

volatile sig_atomic_t stop = 0;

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

int addClient(struct pollfd *fds, int client_fd){
    for(int i=1; i < MAX_FDS; i++){
        if(fds[i].fd == -1){
            fds[i].fd = client_fd;
            fds[i].events = POLLIN;
            fds[i].revents = 0;

            return 0;
        }
    }
    return -1;
}

void removeClient(struct pollfd *fds, int idx){
    close(fds[idx].fd);

    fds[idx].fd = -1;
    fds[idx].events = 0;
    fds[idx].revents = 0;
}

void handleSignal(int sig){
    (void)sig;
    stop = 1;
}

int main(void){
    struct sigaction sa;

    memset(&sa, 0, sizeof(sa));

    sa.sa_handler = handleSignal;

    sigemptyset(&sa.sa_mask);

    sa.sa_flags = 0;

    if(sigaction(SIGINT, &sa, NULL) == -1){
        perror("sigaction SIGINT");
        exit(1);
    }

    if(sigaction(SIGTERM, &sa, NULL) == -1){
        perror("sigaction SIGTERM");
        exit(1);
    }

    int server_fd = socket(AF_UNIX, SOCK_STREAM, 0);

    if(server_fd == -1){
        perror("socket");
        exit(1);
    }

    struct sockaddr_un addr;

    memset(&addr, 0, sizeof(addr));

    addr.sun_family = AF_UNIX;

    strncpy(addr.sun_path, SOCKET_PATH, sizeof(addr.sun_path) - 1);

    if(bind(server_fd, (struct sockaddr*)&addr, sizeof(addr)) == -1){
        perror("bind");
        close(server_fd);
        exit(1);
    }

    if(listen(server_fd, MAX_CLIENTS) == -1){
        perror("listen");
        close(server_fd);
        unlink(SOCKET_PATH);
        exit(1);
    }

    struct pollfd fds[MAX_FDS];

    for(int i=0; i < MAX_FDS; i++){
        fds[i].fd = -1;
        fds[i].events = POLLIN;
        fds[i].revents = 0;
    }

    fds[0].fd = server_fd;

    char buffer[256];
    ssize_t n = 0;

    int result = 0, ready = 0;

    while(!stop){
        ready = poll(fds, MAX_FDS, 1000);

        if(ready == -1){
            if(errno == EINTR)
                continue;

            perror("poll");
            result = 1;
            break;
        }

        if(stop)
            break;

        if(ready == 0)
            continue;

        if(fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)){
            fprintf(stderr, "Server socket error\n");
            result = 1;
            break;
        }

        if(fds[0].revents & POLLIN){
            int client_fd = accept(server_fd, NULL, NULL);

            if(client_fd == -1){
                if(errno != EINTR)
                    perror("accept");
            }
            else{
                if(addClient(fds, client_fd) == -1){
                    fprintf(stderr, "Too many clients\n");
                    close(client_fd);
                }
            }
        }

        for(int i=1; i < MAX_FDS; i++){
            if(fds[i].fd == -1)
                continue;
            
            short events = fds[i].revents;

            if(events & POLLNVAL){
                removeClient(fds, i);
                continue;
            }
            
            if(events & (POLLIN | POLLHUP)){
                n = read(fds[i].fd, buffer, sizeof(buffer));

                if(n == -1){
                    if(errno == EINTR)
                        continue;

                    perror("read");
                    removeClient(fds, i);
                    continue;
                }

                if(n == 0){
                    removeClient(fds, i);
                    continue;
                }

                for(ssize_t j=0; j < n; j++)
                    buffer[j] = (char)toupper((unsigned char)buffer[j]);

                if(writeAll(STDOUT_FILENO, buffer, (size_t)n) == -1){
                    perror("write stdout");
                    result = 1;
                    break;
                }
            }
            else if(events & POLLERR){
                fprintf(stderr, "Client socket error\n");
                removeClient(fds, i);
            }
        }

        if(result != 0)
            break;
    }

    for(int i=0; i < MAX_FDS; i++){
        if(fds[i].fd != -1)
            close(fds[i].fd);
    }

    if(unlink(SOCKET_PATH) == -1){
        perror("unlink");
        result = 1;
    }

    exit(result);
}