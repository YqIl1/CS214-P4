#ifndef CONN_H
#define CONN_H

#include <stddef.h>
#include "nfsd.h"

/* A 内部使用：每个连接一个读缓冲区 */
typedef struct {
    int    sock;
    char  *buf;
    size_t len;   /* buf 中有效字节数 */
    size_t cap;   /* 已分配大小 */
    size_t pos;   /* 下一条消息的起点 */
    size_t consumed; /* 上一条消息占用的字节数，下次调用时丢弃 */
} reader_t;

/* read_msg 的返回值 */
#define RM_MSG    1   /* 得到一条合法消息，已填入 *m */
#define RM_EOF    0   /* 对方关闭连接 */
#define RM_BAD    2   /* 消息切分正确但内容不合法（比如模式不是 R/W）：回 ER|01|，可以继续 */
#define RM_FATAL -1   /* 无法再对齐消息边界（未知类型、WR 长度不对等）：回 ER|01|，关闭连接 */

void reader_init(reader_t *r, int sock);
void reader_free(reader_t *r);
int  read_msg(reader_t *r, msg_t *m);

/* 把完整的 n 个字节写出去（处理部分写和 EINTR） */
int  write_all(int sock, const char *p, size_t n);

#endif
