/* ===== B 负责：文件服务层 =====
 * 目前是“占位实现”，作用是让 A 在 B 写完之前就能端到端测试消息切分：
 *   - 把收到的消息打印到 stderr
 *   - LI 列出目录（状态一律 '-'），OP/CL/WR 回 OK，RE 回 TX|0||
 *
 * B 的 TODO：
 *   [ ] struct openfile { int cfd; int realfd; char mode; char *name; struct openfile *next; }
 *       挂在 client_t->files 上，记录这个客户端打开的文件
 *   [ ] 全局打开文件表：文件名 → 读者人数、是否有写者，用一个 pthread_mutex_t 保护
 *       “检查能否打开 + 登记”必须在同一次加锁里完成，否则两个客户端可能同时拿到写权限
 *   [ ] OP：fd 已被这个客户端占用 → ER|01|（或自定义错误码，写进 README）
 *           R：文件不存在 → 11；有人在写 → 14
 *           W：有人在读 → 13；有人在写 → 14；用 O_WRONLY|O_CREAT|O_TRUNC 打开
 *   [ ] CL：fd 没打开 → 12；否则 close，更新全局表
 *   [ ] RE：fd 没打开或不是读模式 → 12；read 最多 len 字节，send_tx（EOF 时 n=0）
 *   [ ] WR：fd 没打开或不是写模式 → 12；write 全部 len 字节，回 OK
 *   [ ] LI：opendir 遍历目录，查全局表得到 r/w/-，拼成 "状态 文件名\n"，send_tx
 *   [ ] client_cleanup：关闭 c->files 里的所有文件，更新全局表，释放链表
 *   注意：RE 的 len 可能很大，不要直接 malloc(len)，可以设个上限（如 64KB）分块读
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include "nfsd.h"

static const char *root_dir;

void service_init(const char *root)
{
    root_dir = root;
}

static void debug_print(client_t *c, const msg_t *m)
{
    static const char *names[] = { "LI", "OP", "CL", "RE", "WR" };
    fprintf(stderr, "[%d] %s fd=%d", c->id, names[m->type], m->fd);
    if (m->type == MSG_OP) fprintf(stderr, " mode=%c name=\"%s\"", m->mode, m->name);
    if (m->type == MSG_RE) fprintf(stderr, " len=%zu", m->len);
    if (m->type == MSG_WR) fprintf(stderr, " len=%zu data=\"%.*s\"", m->len, (int)m->len, m->data);
    fprintf(stderr, "\n");
}

void handle_msg(client_t *c, const msg_t *m)
{
    debug_print(c, m);

    switch (m->type) {
    case MSG_LI: {
        /* 占位：列出目录，状态一律 '-' */
        DIR *d = opendir(root_dir);
        if (!d) { send_er(c->sock, ERR_FILE_UNKNOWN); return; }
        char  *out = NULL;
        size_t n = 0;
        FILE  *mem = open_memstream(&out, &n);
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            fprintf(mem, "- %s\n", de->d_name);
        }
        closedir(d);
        fclose(mem);
        send_tx(c->sock, out, n);
        free(out);
        break;
    }
    case MSG_RE:
        send_tx(c->sock, "", 0);
        break;
    default:
        send_ok(c->sock);
        break;
    }
}

void client_cleanup(client_t *c)
{
    (void)c;   /* 占位：B 在这里关闭 c->files 里的所有文件 */
}
