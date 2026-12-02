/* ===== A：服务器主程序 =====
 * 用法：nfsd <port> <directory>
 * 每个连接一个 detached 线程，线程里循环 read_msg → handle_msg。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <signal.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include "nfsd.h"
#include "conn.h"

static int next_id = 1;   /* 只在主线程里修改，不需要加锁 */

/* 建立监听 socket：优先 IPv6 双栈（同时接受 IPv4），失败再退回 IPv4 */
static int open_listener(int port)
{
    int one = 1, zero = 0;
    int s = socket(AF_INET6, SOCK_STREAM, 0);
    if (s >= 0) {
        struct sockaddr_in6 a6;
        memset(&a6, 0, sizeof a6);
        a6.sin6_family = AF_INET6;
        a6.sin6_addr = in6addr_any;
        a6.sin6_port = htons(port);
        setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
        setsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof zero);
        if (bind(s, (struct sockaddr *)&a6, sizeof a6) == 0) goto bound;
        close(s);
    }

    s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) { perror("socket"); return -1; }
    struct sockaddr_in a4;
    memset(&a4, 0, sizeof a4);
    a4.sin_family = AF_INET;
    a4.sin_addr.s_addr = htonl(INADDR_ANY);
    a4.sin_port = htons(port);
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    if (bind(s, (struct sockaddr *)&a4, sizeof a4) < 0) {
        perror("bind");
        close(s);
        return -1;
    }

bound:
    if (listen(s, 16) < 0) { perror("listen"); close(s); return -1; }
    return s;
}

/* 每个连接的线程 */
static void *client_thread(void *arg)
{
    client_t *c = arg;
    reader_t r;
    reader_init(&r, c->sock);
    fprintf(stderr, "[%d] connected\n", c->id);

    for (;;) {
        msg_t m;
        int rc = read_msg(&r, &m);

        if (rc == RM_MSG) {
            handle_msg(c, &m);
        } else if (rc == RM_BAD) {
            send_er(c->sock, ERR_MALFORMED);        /* 内容不对，但还能继续 */
        } else if (rc == RM_FATAL) {
            send_er(c->sock, ERR_MALFORMED);        /* 消息边界已乱，只能断开 */
            fprintf(stderr, "[%d] malformed stream, closing\n", c->id);
            break;
        } else {                                    /* RM_EOF */
            break;
        }
    }

    fprintf(stderr, "[%d] disconnected\n", c->id);
    client_cleanup(c);        /* B：释放这个客户端打开的所有文件 */
    reader_free(&r);
    close(c->sock);
    free(c);
    return NULL;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s <port> <directory>\n", argv[0]);
        return EXIT_FAILURE;
    }

    char *endp;
    long port = strtol(argv[1], &endp, 10);
    if (*argv[1] == '\0' || *endp != '\0' || port < 1 || port > 65535) {
        fprintf(stderr, "invalid port: %s\n", argv[1]);
        return EXIT_FAILURE;
    }

    struct stat st;
    if (stat(argv[2], &st) < 0 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "not a directory: %s\n", argv[2]);
        return EXIT_FAILURE;
    }

    /* 客户端突然断开时 write 会触发 SIGPIPE，默认会杀掉整个进程 */
    signal(SIGPIPE, SIG_IGN);

    service_init(argv[2]);

    int lsock = open_listener((int)port);
    if (lsock < 0) return EXIT_FAILURE;
    fprintf(stderr, "nfsd listening on port %ld, serving %s\n", port, argv[2]);

    for (;;) {
        int s = accept(lsock, NULL, NULL);
        if (s < 0) {
            if (errno == EINTR) continue;
            perror("accept");
            continue;
        }

        client_t *c = calloc(1, sizeof *c);
        c->sock = s;
        c->id = next_id++;
        c->files = NULL;

        pthread_t tid;
        if (pthread_create(&tid, NULL, client_thread, c) != 0) {
            perror("pthread_create");
            close(s);
            free(c);
            continue;
        }
        pthread_detach(tid);
    }
}
