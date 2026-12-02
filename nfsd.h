#ifndef NFSD_H
#define NFSD_H

#include <stddef.h>

/* ==================================================================
 *  nfsd 两人之间的接口约定
 *
 *   main.c     （A）监听端口、accept、每个连接开一个线程
 *     │
 *   conn.c     （A）从 socket 读字节流 → 切出一条条完整消息 → msg_t
 *     │              发送 OK / TX / ER
 *     ▼
 *   service.c  （B）handle_msg()：打开文件表、读写权限、OP/CL/RE/WR/LI
 *                   client_cleanup()：断开时关掉这个客户端的所有文件
 * ================================================================== */

/* ---------- 错误码（题目 3.1） ---------- */
#define ERR_UNKNOWN        0   /* 00 未知错误 */
#define ERR_MALFORMED      1   /* 01 消息格式错误 */
#define ERR_FILE_UNKNOWN  10   /* 10 未知的文件相关错误 */
#define ERR_NOT_FOUND     11   /* 11 文件不存在 */
#define ERR_NOT_OPEN      12   /* 12 fd 没有打开 */
#define ERR_OPEN_READ     13   /* 13 文件正被读，不能写 */
#define ERR_OPEN_WRITE    14   /* 14 文件正被写，不能读也不能写 */

/* ---------- 一条已解析并校验过的客户端消息 ---------- */
typedef enum { MSG_LI, MSG_OP, MSG_CL, MSG_RE, MSG_WR } msgtype_t;

typedef struct {
    msgtype_t type;
    char      mode;   /* OP：'R' 或 'W'（已校验） */
    int       fd;     /* OP/CL/RE/WR：客户端选的 fd 编号，>= 0（已校验） */
    size_t    len;    /* RE：请求读取的字节数；WR：data 的字节数 */
    char     *name;   /* OP：文件名，以 '\0' 结尾，非空，不含 '/'（已校验） */
    char     *data;   /* WR：要写入的 len 个字节，可能含 '|' 或 '\0'，不要当字符串用 */
} msg_t;
/* name 和 data 指向连接的内部缓冲区，只在 handle_msg 调用期间有效，需要保存的话请自己复制 */

/* ---------- 一个客户端连接 ---------- */
struct openfile;                 /* B 自己定义：这个客户端打开的文件 */

typedef struct client {
    int  sock;                   /* 连接的 socket，传给 send_xx() */
    int  id;                     /* 连接编号，调试打印用 */
    struct openfile *files;      /* B 使用：这个客户端打开的文件列表，初始为 NULL */
} client_t;

/* ---------- A 提供：发送回复（每个连接只由自己的线程写，无需加锁） ---------- */
int send_ok(int sock);                                   /* "OK|" */
int send_tx(int sock, const char *data, size_t n);       /* "TX|n|data|" */
int send_er(int sock, int code);                         /* "ER|01|"，两位数 */
/* 返回 0 成功，-1 表示连接已断开（可以忽略，A 下一次读取时会发现并清理） */

/* ---------- B 提供 ---------- */
/* 启动时调用一次：记住目录路径，初始化全局打开文件表和 mutex */
void service_init(const char *root);

/* 处理一条消息，并且必须发送且只发送一条回复（OK / TX / ER） */
void handle_msg(client_t *c, const msg_t *m);

/* 连接断开时调用：关闭 c 打开的所有文件，释放读写占用 */
void client_cleanup(client_t *c);

#endif
