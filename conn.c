/* ===== A：消息切分与发送 =====
 *
 * 字节流 → 消息的核心思路（和 P3 的 linereader 一样）：
 *   1. 先尝试从缓冲区里解析一条完整消息
 *   2. 数据不够（NEED_MORE）才调用 read()，追加到缓冲区后再试
 * 这样一次读到多条消息时会逐条处理，不会多调用 read() 而阻塞；
 * 一条消息分多次到达时也能正确拼起来。
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <unistd.h>
#include "conn.h"

#define INIT_CAP     4096
#define MAX_FIELD    4096   /* 非数据字段（类型、fd、长度、文件名）最长允许多少字节 */

#define NEED_MORE    3      /* 内部用：缓冲区里还不是一条完整消息 */

void reader_init(reader_t *r, int sock)
{
    r->sock = sock;
    r->cap = INIT_CAP;
    r->buf = malloc(r->cap);
    r->len = r->pos = r->consumed = 0;
}

void reader_free(reader_t *r)
{
    free(r->buf);
    r->buf = NULL;
}

/* ------------------------------------------------------------------ */
/*  解析工具：都在 [p, end) 这段字节上工作                              */
/* ------------------------------------------------------------------ */

/* 找下一个以 '|' 结尾的字段。
 * 返回 1 找到（*f 指向字段开头，*flen 为长度，*p 移到 '|' 之后）
 * 返回 NEED_MORE 数据还不够；返回 RM_FATAL 字段太长（不可能合法） */
static int next_field(char **p, char *end, char **f, size_t *flen)
{
    char *bar = memchr(*p, '|', end - *p);
    if (!bar) {
        return (size_t)(end - *p) > MAX_FIELD ? RM_FATAL : NEED_MORE;
    }
    if ((size_t)(bar - *p) > MAX_FIELD) return RM_FATAL;
    *f = *p;
    *flen = bar - *p;
    *bar = '\0';          /* 原地截断，方便把文件名当字符串用 */
    *p = bar + 1;
    return 1;
}

/* 把十进制数字段转成整数。允许前导 0；空、非数字或超过 max 时返回 -1 */
static long parse_num(const char *s, size_t n, long max)
{
    if (n == 0) return -1;
    long v = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] < '0' || s[i] > '9') return -1;
        v = v * 10 + (s[i] - '0');
        if (v > max) return -1;
    }
    return v;
}

/* 每种消息的字段数（不含类型字段） */
static int field_count(const char *t, msgtype_t *type)
{
    if (strcmp(t, "LI") == 0) { *type = MSG_LI; return 0; }
    if (strcmp(t, "OP") == 0) { *type = MSG_OP; return 3; }
    if (strcmp(t, "CL") == 0) { *type = MSG_CL; return 1; }
    if (strcmp(t, "RE") == 0) { *type = MSG_RE; return 2; }
    if (strcmp(t, "WR") == 0) { *type = MSG_WR; return 3; }
    return -1;            /* 未知类型，或客户端发来 OK/TX/ER */
}

/*
 * 尝试从 buf[pos..len) 解析一条消息。
 * 注意：next_field 会把 '|' 原地改成 '\0'。如果最后发现数据还不够
 * （NEED_MORE），要把改过的 '|' 恢复回来，下次读到更多数据后从头再解析。
 * 返回：RM_MSG / RM_BAD（*used = 这条消息的字节数）/ RM_FATAL / NEED_MORE
 */
static int try_parse(reader_t *r, msg_t *m, size_t *used)
{
    char *start = r->buf + r->pos;
    char *end   = r->buf + r->len;
    char *p = start;

    char  *f[4];
    size_t fl[4];
    int    nf = 0, rc;

#define TAKE()  do {                                                     \
        rc = next_field(&p, end, &f[nf], &fl[nf]);                     \
        if (rc != 1) goto incomplete;                                   \
        nf++;                                                           \
    } while (0)

    /* 1. 消息类型 */
    TAKE();
    msgtype_t type;
    int want = (fl[0] == 2) ? field_count(f[0], &type) : -1;
    if (want < 0) { rc = RM_FATAL; goto incomplete; }

    memset(m, 0, sizeof *m);
    m->type = type;

    if (type == MSG_WR) {
        /* WR|fd|len|data|：data 可能含 '|'，必须按长度取 */
        TAKE();                                   /* fd */
        TAKE();                                   /* len */
        long n = parse_num(f[2], fl[2], LONG_MAX / 2);
        if (n < 0) { rc = RM_FATAL; goto incomplete; }   /* 不知道数据多长，无法继续对齐 */
        if ((size_t)(end - p) < (size_t)n + 1) { rc = NEED_MORE; goto incomplete; }
        if (p[n] != '|') { rc = RM_FATAL; goto incomplete; }  /* 长度和数据对不上 */
        m->data = p;
        m->len  = (size_t)n;
        p += n + 1;
    } else {
        for (int i = 0; i < want; i++) TAKE();
    }
#undef TAKE

    *used = p - start;

    /* 2. 到这里消息边界已经确定，下面只校验内容，失败返回 RM_BAD（可继续） */
    long fd;
    switch (type) {
    case MSG_LI:
        break;
    case MSG_OP:
        if (fl[1] != 1 || (f[1][0] != 'R' && f[1][0] != 'W')) return RM_BAD;
        if ((fd = parse_num(f[2], fl[2], INT_MAX)) < 0) return RM_BAD;
        if (fl[3] == 0 || memchr(f[3], '/', fl[3]) || memchr(f[3], '\0', fl[3]))
            return RM_BAD;
        if (strcmp(f[3], ".") == 0 || strcmp(f[3], "..") == 0) return RM_BAD;
        m->mode = f[1][0];
        m->fd   = (int)fd;
        m->name = f[3];
        break;
    case MSG_CL:
        if ((fd = parse_num(f[1], fl[1], INT_MAX)) < 0) return RM_BAD;
        m->fd = (int)fd;
        break;
    case MSG_RE: {
        if ((fd = parse_num(f[1], fl[1], INT_MAX)) < 0) return RM_BAD;
        long n = parse_num(f[2], fl[2], LONG_MAX / 2);
        if (n < 0) return RM_BAD;
        m->fd  = (int)fd;
        m->len = (size_t)n;
        break;
    }
    case MSG_WR:
        if ((fd = parse_num(f[1], fl[1], INT_MAX)) < 0) return RM_BAD;
        m->fd = (int)fd;
        break;
    }
    return RM_MSG;

incomplete:
    /* 恢复被 next_field 改成 '\0' 的分隔符，下次重新解析 */
    for (int i = 0; i < nf; i++) f[i][fl[i]] = '|';
    return rc;
}

int read_msg(reader_t *r, msg_t *m)
{
    /* 丢弃上一条消息（它的 name/data 在 handle_msg 返回后就不再使用） */
    r->pos += r->consumed;
    r->consumed = 0;

    for (;;) {
        /* 1. 先试着从已有数据里解析 */
        if (r->pos < r->len) {
            size_t used = 0;
            int rc = try_parse(r, m, &used);
            if (rc == RM_MSG || rc == RM_BAD) {
                r->consumed = used;
                return rc;
            }
            if (rc == RM_FATAL) return RM_FATAL;
            /* NEED_MORE：继续往下读 */
        }

        /* 2. 把未处理的数据挪到缓冲区开头，必要时扩容 */
        if (r->pos > 0) {
            memmove(r->buf, r->buf + r->pos, r->len - r->pos);
            r->len -= r->pos;
            r->pos = 0;
        }
        if (r->len == r->cap) {
            r->cap *= 2;
            r->buf = realloc(r->buf, r->cap);
            if (!r->buf) { perror("realloc"); return RM_FATAL; }
        }

        /* 3. 这时才调用 read() */
        ssize_t n = read(r->sock, r->buf + r->len, r->cap - r->len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return RM_EOF;     /* 连接关闭或出错；残缺的半条消息直接丢弃 */
        r->len += n;
    }
}

/* ------------------------------------------------------------------ */
/*  发送                                                               */
/* ------------------------------------------------------------------ */

int write_all(int sock, const char *p, size_t n)
{
    while (n > 0) {
        ssize_t w = write(sock, p, n);
        if (w < 0) {
            if (errno == EINTR) continue;
            return -1;                 /* 对方断开（已忽略 SIGPIPE） */
        }
        p += w;
        n -= w;
    }
    return 0;
}

int send_ok(int sock)
{
    return write_all(sock, "OK|", 3);
}

int send_er(int sock, int code)
{
    char buf[16];
    int n = snprintf(buf, sizeof buf, "ER|%02d|", code);
    return write_all(sock, buf, n);
}

int send_tx(int sock, const char *data, size_t n)
{
    char hdr[32];
    int h = snprintf(hdr, sizeof hdr, "TX|%zu|", n);
    if (write_all(sock, hdr, h) < 0) return -1;
    if (n > 0 && write_all(sock, data, n) < 0) return -1;
    return write_all(sock, "|", 1);
}
