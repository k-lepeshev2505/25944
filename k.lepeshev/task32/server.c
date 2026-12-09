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
#include <time.h>

#define SOCKET_PATH "task32.sock"
#define GO_BYTE 'G'
#define BLOCK_SIZE 32
#define SEND_BYTES (1024 * 1024)
#define PREVIEW_SIZE 400
#define LINE_SIZE 40

#define MAX_CLIENTS 2
#define RUN_TIMEOUT 20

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

void handleSignal(int sig){
    if(sig == SIGIO)
        io_ready = 1;
    else if(sig == SIGINT || sig == SIGTERM || sig == SIGALRM)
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
    sigaddset(&mask, SIGALRM);

    if(sigprocmask(SIG_BLOCK, &mask, &oldmask) == -1)
        return -1;

    waitmask = oldmask;

    sigdelset(&waitmask, SIGIO);
    sigdelset(&waitmask, SIGINT);
    sigdelset(&waitmask, SIGTERM);
    sigdelset(&waitmask, SIGALRM);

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

int serveClients(int server_fd, int *clients){
    for(int i=0; i < MAX_CLIENTS; i++){
        while(!stop){
            clients[i] = accept(server_fd, NULL, NULL);

            if(clients[i] == -1 && errno == EINTR)
                continue;

            break;
        }

        if(stop)
            return 1;

        if(clients[i] == -1){
            perror("accept");
            return 1;
        }

        printf("Client %d connected\n", i + 1);
    }
    fflush(stdout);

    for(int i=0; i < MAX_CLIENTS; i++){
        if(setAsync(clients[i]) == -1){
            perror("setAsync");
            return 1;
        }
    }

    io_ready = 1;

    struct timespec begin, end;
    char go = GO_BYTE;

    if(stop)
        return 1;

    if(clock_gettime(CLOCK_MONOTONIC, &begin) == -1){
        perror("clock_gettime");
        return 1;
    }

    for(int i=0; i < MAX_CLIENTS; i++){
        if(writeAll(clients[i], &go, 1) == -1){
            perror("write GO");
            return 1;
        }
    }

    char buffer[BLOCK_SIZE];
    char preview[PREVIEW_SIZE];

    size_t received[MAX_CLIENTS] = {0};
    char symbols[MAX_CLIENTS] = {0};

    size_t shown = 0;
    int remaining = MAX_CLIENTS;

    while(!stop && remaining > 0){
        if(waitForIO() == -1){
            perror("waitForIO");
            return 1;
        }

        int progress = 0;

        for(int i=0; i < MAX_CLIENTS && !stop; i++){
            if(clients[i] == -1)
                continue;

            ssize_t n = read(clients[i], buffer, sizeof(buffer));

            if(n == -1){
                if(errno == EINTR){
                    progress = 1;
                    continue;
                }

                if(errno == EAGAIN || errno == EWOULDBLOCK)
                    continue;

                perror("read");
                return 1;
            }

            if(n == 0){
                close(clients[i]);
                clients[i] = -1;
                remaining--;
                continue;
            }

            progress = 1;

            if(received[i] == 0)
                symbols[i] = buffer[0];

            if((symbols[i] != 'x' && symbols[i] != 'y') || (size_t)n > SEND_BYTES - received[i]){
                fprintf(stderr, "Client %d sent unexpected data\n", i + 1);
                return 1;
            }

            for(ssize_t j=0; j < n; j++){
                if(buffer[j] != symbols[i]){
                    fprintf(stderr, "Client %d sent unexpected data\n", i + 1);
                    return 1;
                }

                char ch = (char)toupper((unsigned char)buffer[j]);

                if(shown < PREVIEW_SIZE){
                    preview[shown] = ch;
                    shown++;
                }
            }

            received[i] += (size_t)n;
        }

        if(progress)
            io_ready = 1;
    }

    if(stop)
        return 1;

    if(clock_gettime(CLOCK_MONOTONIC, &end) == -1){
        perror("clock_gettime");
        return 1;
    }

    for(int i=0; i < MAX_CLIENTS; i++)
        printf("Client %d disconnected\n", i + 1);

    if(received[0] != SEND_BYTES || received[1] != SEND_BYTES || symbols[0] == symbols[1]){
        fprintf(stderr, "Expected one complete x stream and one complete y stream\n");
        return 1;
    }

    for(size_t i=0; i < shown; i++){
        putchar(preview[i]);

        if((i + 1) % LINE_SIZE == 0 || i + 1 == shown)
            putchar('\n');
    }

    double seconds = (double)(end.tv_sec - begin.tv_sec) + (end.tv_nsec - begin.tv_nsec) / 1000000000.0;

    printf("Time: %.6f s\n", seconds);
    
    return 0;
}

int main(void){
    struct sigaction sa;

    memset(&sa, 0, sizeof(sa));

    sigemptyset(&sa.sa_mask);
    
    sa.sa_handler = handleSignal;

    sa.sa_flags = 0;

    if(sigaction(SIGINT, &sa, NULL) == -1){
        perror("sigaction SIGINT");
        exit(1);
    }

    if(sigaction(SIGTERM, &sa, NULL) == -1){
        perror("sigaction SIGTERM");
        exit(1);
    }

    if(sigaction(SIGALRM, &sa, NULL) == -1){
        perror("sigaction SIGALRM");
        exit(1);
    }

    if(sigaction(SIGIO, &sa, NULL) == -1){
        perror("sigaction SIGIO");
        exit(1);
    }

    if(signal(SIGPIPE, SIG_IGN) == SIG_ERR){
        perror("signal SIGPIPE");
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

    int clients[MAX_CLIENTS];

    for(int i=0; i < MAX_CLIENTS; i++)
        clients[i] = -1;
        
    int result = 1;

    if(listen(server_fd, MAX_CLIENTS) == -1)
        perror("listen");
    else{
        alarm(RUN_TIMEOUT);
        result = serveClients(server_fd, clients);
        alarm(0);
    }

    if(stop)
        fprintf(stderr, "Run interrupted or timed out\n");

    for(int i=0; i < MAX_CLIENTS; i++){
        if(clients[i] != -1)
            close(clients[i]);
    }

    close(server_fd);
    if(unlink(SOCKET_PATH) == -1){
        perror("unlink");
        result = 1;
    }

    exit(result);
}
