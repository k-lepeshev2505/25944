#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <ctype.h>
#include <errno.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/file.h>

#define SOCKET_PATH "task32.sock"
#define MAX_CLIENTS 2
#define MAX_FDS (MAX_CLIENTS + 1)

volatile sig_atomic_t stop = 0;

volatile sig_atomic_t io_ready = 0;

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

int addClient(int *fds, int client_fd, int *escape_state){
    for(int i=1; i < MAX_FDS; i++){
        if(fds[i] == -1){
            fds[i] = client_fd;

            escape_state[i] = 0;

            return 0;
        }
    }
    return -1;
}

void removeClient(int *fds, int idx){
    close(fds[idx]);

    fds[idx] = -1;
}

void handleSignal(int sig){
    if(sig == SIGIO)
        io_ready = 1;
    else if(sig == SIGINT || sig == SIGTERM)
        stop = 1;
}

int setAsync(int fd){
    int flags = fcntl(fd, F_GETFL, 0);

    if(flags == -1)
        return -1;

    if(fcntl(fd, F_SETOWN, getpid()) == -1)
        return -1;

    if(fcntl(fd, F_SETFL, flags | O_NONBLOCK | FASYNC) == -1)
        return -1;

    return 0;
}

int waitForIO(void){
    sigset_t mask, waitmask, oldmask;

    sigemptyset(&mask);

    sigaddset(&mask, SIGIO);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);

    if(sigprocmask(SIG_BLOCK, &mask, &oldmask) == -1)
        return -1;

    waitmask = oldmask;

    sigdelset(&waitmask, SIGIO);
    sigdelset(&waitmask, SIGINT);
    sigdelset(&waitmask, SIGTERM);

    while(!io_ready && !stop){
        if(sigsuspend(&waitmask) == -1 && errno != EINTR){
            int saved_errno = errno;

            sigprocmask(SIG_SETMASK, &oldmask, NULL);

            errno = saved_errno;

            return -1;
        }
    }

    io_ready = 0;

    return sigprocmask(SIG_SETMASK, &oldmask, NULL);
}

int skipEscapeByte(unsigned char ch, int *state){
    if(*state == 1){
        *state = 0;
        if(ch == '[' || ch == 'O'){
            *state = 2;
            return 1;
        }
    }
    else if(*state == 2){
        if(ch >= 0x40 && ch <= 0x7e){
            *state = 0;
            return 1;
        }
        if(ch >= 0x20 && ch <= 0x3f)
            return 1;

        *state = 0;
    }

    return 0;
}

size_t filterBuffer(char *buffer, size_t length, int *state){
    size_t valid_length = 0;

    for(size_t i=0; i < length; i++){
        unsigned char ch = (unsigned char)buffer[i];

        if(skipEscapeByte(ch,state))
            continue;

        if(ch == 0x1b){
            *state = 1;
            continue;
        }

        if(isprint(ch) || ch == '\n'){
            buffer[valid_length] = (char)toupper(ch);
            valid_length++;
        }
    }

    return valid_length;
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

    if(sigaction(SIGIO, &sa, NULL) == -1){
        perror("sigaction SIGIO");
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

    if(setAsync(server_fd) == -1){
        perror("setAsync server");
        close(server_fd);
        unlink(SOCKET_PATH);
        exit(1);
    }

    int fds[MAX_FDS];

    int escape_state[MAX_FDS] = {0};

    for(int i=0; i < MAX_FDS; i++)
        fds[i] = -1;
    
    fds[0] = server_fd;

    char buffer[256];
    ssize_t n = 0;

    int result = 0, progress = 0;

    io_ready = 1;

    while(!stop){
        if(waitForIO() == -1){
            perror("waitForIO");
            result = 1;
            break;
        }

        if(stop)
            break;

        progress = 0;

        int client_fd = accept(server_fd, NULL, NULL);

        if(client_fd == -1){
            if(errno == EINTR || errno == ECONNABORTED)
                progress = 1;
            else if(errno != EAGAIN && errno != EWOULDBLOCK){
                perror("accept");
                result = 1;
                break;
            }
        }
        else{
            progress = 1;

            if(setAsync(client_fd) == -1){
                perror("setAsync client");
                close(client_fd);
            }
            else if(addClient(fds, client_fd, escape_state) == -1){
                fprintf(stderr, "Too many clients\n");
                close(client_fd);
            }
        }

        for(int i=1; i < MAX_FDS && !stop; i++){
            if(fds[i] == -1)
                continue;
            
            n = read(fds[i], buffer, sizeof(buffer));

            if(n == -1){
                if(errno == EINTR){
                    progress = 1;
                    continue;
                }

                if(errno == EAGAIN || errno == EWOULDBLOCK)
                    continue;

                perror("read");
                removeClient(fds, i);
                continue;
            }

            if(n == 0){
                removeClient(fds, i);
                continue;
            }

            progress = 1;

            size_t valid_length = filterBuffer(buffer, (size_t)n,  &escape_state[i]);

            if(valid_length == 0)
                continue;

            char prefix[64];

            int len = snprintf(prefix, sizeof(prefix), "Client %d: ", i);

            if(len < 0 || (size_t)len >= sizeof(prefix)){
                fprintf(stderr, "Prefix formatting error\n");
                result = 1;
                break;
            }

            if(writeAll(STDOUT_FILENO, prefix, (size_t)len) == -1 || writeAll(STDOUT_FILENO, buffer, valid_length) == -1){
                perror("write stdout");
                result = 1;
                break;
            }
        }

        if(result != 0)
            break;

        if(progress)
            io_ready = 1;
    }

    for(int i=0; i < MAX_FDS; i++){
        if(fds[i] != -1)
            close(fds[i]);
    }

    if(unlink(SOCKET_PATH) == -1){
        perror("unlink");
        result = 1;
    }

    exit(result);
}