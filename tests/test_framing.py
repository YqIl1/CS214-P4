#!/usr/bin/env python3
"""
测试 A 部分：消息切分、校验、多连接。
用法：python3 tests/test_framing.py [./nfsd 的路径]
会在临时目录上启动 nfsd，跑完自动关闭。
"""
import os, socket, subprocess, sys, tempfile, time

NFSD = sys.argv[1] if len(sys.argv) > 1 else "./nfsd"
PORT = 20000 + os.getpid() % 10000
passed = failed = 0


def connect():
    s = socket.create_connection(("127.0.0.1", PORT))
    s.settimeout(2)
    return s


def recv_exact(s, n):
    buf = b""
    while len(buf) < n:
        chunk = s.recv(n - len(buf))
        if not chunk:
            break
        buf += chunk
    return buf


def check(name, got, want):
    global passed, failed
    if got == want:
        passed += 1
        print(f"  ok    {name}")
    else:
        failed += 1
        print(f"  FAIL  {name}\n        got  {got!r}\n        want {want!r}")


def closed(s):
    try:
        return s.recv(1) == b""
    except (socket.timeout, ConnectionResetError):
        return False


def main():
    d = tempfile.mkdtemp()
    for name in ("foo", "bar"):
        open(os.path.join(d, name), "w").close()

    srv = subprocess.Popen([NFSD, str(PORT), d], stderr=subprocess.DEVNULL)
    time.sleep(0.3)
    try:
        print("framing")
        s = connect()
        # 1. 一次发送多条消息
        s.sendall(b"OP|R|1|foo|CL|1|RE|2|10|")
        check("pipelined 3 msgs", recv_exact(s, 12), b"OK|OK|TX|0||")

        # 2. 一个字节一个字节地发
        for b in b"OP|W|001|bar|":
            s.send(bytes([b]))
            time.sleep(0.005)
        check("byte-by-byte", recv_exact(s, 3), b"OK|")

        # 3. WR 的数据里含 '|'
        s.sendall(b"WR|1|6|a|b|c||")
        check("WR data containing '|'", recv_exact(s, 3), b"OK|")

        # 4. 大消息，分块发送
        big = b"x" * 200000
        msg = b"WR|1|%d|" % len(big) + big + b"|"
        for i in range(0, len(msg), 7000):
            s.sendall(msg[i:i + 7000])
        check("200KB WR in chunks", recv_exact(s, 3), b"OK|")

        # 5. WR 长度为 0
        s.sendall(b"WR|1|0||")
        check("WR empty data", recv_exact(s, 3), b"OK|")

        # 6. LI
        s.sendall(b"LI|")
        hdr = recv_exact(s, 5)            # "TX|12|"  -> 先读到长度
        while not hdr.endswith(b"|") or hdr.count(b"|") < 2:
            hdr += recv_exact(s, 1)
        n = int(hdr.split(b"|")[1])
        body = recv_exact(s, n + 1)
        check("LI lists files", sorted(body[:-1].decode().splitlines()), ["- bar", "- foo"])
        s.close()

        print("validation (connection stays open)")
        s = connect()
        for bad in (b"OP|X|1|foo|", b"OP|R|-1|foo|", b"OP|R|1||",
                    b"OP|R|1|a/b|", b"CL|abc|", b"RE|1||", b"OP|RW|1|foo|"):
            s.sendall(bad)
            check(f"bad content {bad.decode()}", recv_exact(s, 6), b"ER|01|")
        s.sendall(b"LI|")
        check("still usable after bad content", recv_exact(s, 3), b"TX|")
        s.close()

        print("fatal (connection closes)")
        for bad in (b"ZZ|", b"OK|", b"WR|1|3|hello|", b"WR|1|x|abc|", b"LIST|"):
            s = connect()
            s.sendall(bad)
            check(f"fatal {bad.decode()}", recv_exact(s, 6), b"ER|01|")
            check(f"  closed after {bad.decode()}", closed(s), True)
            s.close()

        print("concurrency")
        socks = [connect() for _ in range(5)]
        for i, c in enumerate(socks):
            c.sendall(b"OP|R|%d|foo|" % i)
        check("5 clients at once", [recv_exact(c, 3) for c in socks], [b"OK|"] * 5)
        for c in socks:
            c.close()

        # 客户端发了半条消息就断开，服务器不能崩
        s = connect(); s.sendall(b"WR|1|100|abc"); s.close()
        time.sleep(0.1)
        s = connect(); s.sendall(b"LI|")
        check("server alive after half message + disconnect", recv_exact(s, 3), b"TX|")
        s.close()
    finally:
        srv.terminate()
        srv.wait()

    print(f"\n{passed} passed, {failed} failed")
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
