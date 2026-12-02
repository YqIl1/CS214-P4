CC      = gcc
CFLAGS  = -g -std=c99 -Wall -Wextra -pthread -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
LDFLAGS = -pthread
# 调试：make SAN=1 打开 AddressSanitizer；make TSAN=1 打开 ThreadSanitizer（查数据竞争）
ifdef SAN
CFLAGS  += -fsanitize=address,undefined
LDFLAGS += -fsanitize=address,undefined
endif
ifdef TSAN
CFLAGS  += -fsanitize=thread
LDFLAGS += -fsanitize=thread
endif

OBJS = main.o conn.o service.o

nfsd: $(OBJS)
	$(CC) $(LDFLAGS) -o $@ $^

%.o: %.c nfsd.h conn.h
	$(CC) $(CFLAGS) -c $<

clean:
	rm -f nfsd *.o

.PHONY: clean
