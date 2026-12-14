import contextlib
import http.client
import select
import socket
import struct
import subprocess
import time
import sys
import tempfile
from pathlib import Path


def check(value):
    if not value:
        raise AssertionError("protocol mismatch")


def frame(s, opcode, payload, final=True):
    mask = b"abcd"
    s.sendall(bytes([opcode | (128 if final else 0), 128 | len(payload)])+mask+
              bytes(x ^ mask[i % 4] for i,x in enumerate(payload)))


def read_frame(f):
    code, length = f.read(2)
    return code, f.read(length)


def ws(port):
    s = socket.create_connection(("127.0.0.1", port), timeout=4)
    s.sendall((f"GET /ws HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nUpgrade: websocket\r\n"
               "Connection: Upgrade\r\nSec-WebSocket-Version: 13\r\nAuthorization: fixture\r\n"
               "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n\r\n").encode())
    f = s.makefile("rb")
    check(f.readline().startswith(b"HTTP/1.1 101"))
    headers = http.client.parse_headers(f)
    check(headers["Sec-WebSocket-Accept"] == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=")
    return s,f


def request(port, path, status, expected=None, method="GET", headers=None, body=None):
    con = http.client.HTTPConnection("127.0.0.1",port,timeout=4)
    con.request(method,path,body,headers or {})
    response = con.getresponse()
    content = response.read()
    check(response.status == status and int(response.getheader("Content-Length")) == len(content))
    check(not response.getheader("Access-Control-Allow-Origin"))
    if expected is not None:
        check(content == expected)
    con.close()


def shutdown_with_open_clients(work):
    # Keep every peer open until after the server exits. Closing them first
    # would wake select/recv and conceal a shutdown blocked on network input.
    failed = []
    for case in ("idle", "partial-frame", "partial-header", "partial-body", "callback"):
        app = subprocess.Popen([Path(sys.argv[1]).absolute()], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                               cwd=work, creationflags=subprocess.CREATE_NO_WINDOW)
        try:
            with contextlib.ExitStack() as peers:
                port = int(app.stdout.readline())
                if case in ("idle", "partial-frame", "callback"):
                    client, reader = ws(port)
                    peers.enter_context(client)
                    peers.enter_context(reader)
                    if case == "partial-frame":
                        client.sendall(b"\x81")
                else:
                    client = peers.enter_context(socket.create_connection(("127.0.0.1", port), timeout=4))
                    if case == "partial-header":
                        client.sendall(b"GET /health HTTP/1.1\r\n")
                    else:
                        head = f"POST /echo HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\n"
                        client.sendall(head.encode() + b"Authorization: fixture\r\nContent-Length: 9\r\n\r\npart")
                if case == "callback":
                    control, stream = ws(port)
                    peers.enter_context(control)
                    peers.enter_context(stream)
                request(port, "/health", 200, b"ready")
                # A rejected request or closed peer is not a pending read.
                check(not select.select([client], [], [], .15)[0])
                start = time.monotonic()
                if case == "callback":
                    frame(control, 1, b"stop")
                    # Join the stopped pool, start it again and request exit.
                    app.stdin.write(b"w\nq\n")
                else:
                    app.stdin.write(b"q\n")
                app.stdin.flush()
                try:
                    code = app.wait(timeout=2)
                    check(code == 0)
                    if case == "callback":
                        check(int(app.stdout.readline()) > 0)
                    print(case, "exit ms", round((time.monotonic() - start)*1000, 2), flush=True)
                except subprocess.TimeoutExpired:
                    print(case, "exit timed out", flush=True)
                    failed.append(case)
        finally:
            if app.poll() is None:
                app.kill()
                app.wait(timeout=4)
            app.stdin.close()
            app.stdout.close()
    if failed:
        raise RuntimeError(f"server depended on peer closure in {failed}")


with tempfile.TemporaryDirectory() as work:
    folder = Path(work)/"public"
    folder.mkdir()
    (folder/"index.html").write_bytes(b"fixture")
    private = Path(work)/"private"
    private.write_bytes(b"other")
    (folder/"link").hardlink_to(private)
    if "--shutdown" in sys.argv:
        shutdown_with_open_clients(work)
        sys.exit(0)
    app = subprocess.Popen([Path(sys.argv[1]).absolute()],stdin=subprocess.PIPE,stdout=subprocess.PIPE,cwd=work,
                           creationflags=subprocess.CREATE_NO_WINDOW)
    try:
        if "--heartbeat" in sys.argv:
            port = int(app.stdout.readline())
            client,reader=ws(port)
            dead,dead_reader=ws(port)
            client.settimeout(45)
            dead.settimeout(45)
            start=time.monotonic()
            for _ in range(2):
                check(read_frame(reader)==(137,b"wz"))
                frame(client,10,b"wz")
            check(read_frame(dead_reader)==(137,b"wz"))
            check(dead_reader.read(1)==b"")
            time.sleep(2)
            frame(client,1,b"still here")
            check(read_frame(reader)==(129,b"still here"))
            elapsed=time.monotonic()-start
            print("pong client idle seconds",elapsed,"unresponsive peer disconnected")
            check(elapsed>60)
            reader.close()
            client.close()
            dead_reader.close()
            dead.close()
            app.stdin.write(b"q\n")
            app.stdin.flush()
            check(app.wait(timeout=5)==0)
            sys.exit(0)
        for i in range(100):
            port = int(app.stdout.readline())
            with socket.create_connection(("127.0.0.1",port),timeout=4) as slow:
                slow.sendall(b"GET /health HTTP/1.1\r\n")
                request(port,"/health",200,b"ready")
                if i == 0:
                    request(port,"/static/",200,b"fixture")
                    request(port,"/static/missing",404)
                    request(port,"/static/link",403)
                    request(port,"/static/%2e%2e/private",400)
                    request(port,"/health",403,headers={"Origin":"http://other.invalid"})
                    request(port,"/echo",403,method="POST")
                    request(port,"/echo",204,b"","OPTIONS")
                    request(port,"/echo",200,b"a\0b","POST",{"Authorization":"fixture"},b"a\0b")
                    for payload,code in [(b"\x81\x01x",1002),(b"\x81\xff"+struct.pack("!Q",1048577),1009),
                                         (b"\x09\x80",1002),(b"\x88\x82\x00\x00\x00\x00\x03\xed",1002),(b"\x81\x81AAAA\xbe",1007)]:
                        sock,reader=ws(port)
                        sock.sendall(payload)
                        check(read_frame(reader)==(136,struct.pack("!H",code)))
                        reader.close()
                        sock.close()
                    s,f = ws(port)
                    frame(s,1,b"hello ",False)
                    frame(s,9,b"ping")
                    check(read_frame(f)==(138,b"ping"))
                    frame(s,0,"мир".encode())
                    check(read_frame(f)==(129,"hello мир".encode()))
                    frame(s,8,struct.pack("!H",1000))
                    check(read_frame(f)==(136,b"\x03\xe8"))
                    f.close()
                    s.close()
                s,f = ws(port)
                if i==1:
                    frame(s,1,b"stop")
                app.stdin.write(b"w\n" if i==1 else b"q\n" if i==99 else b"n\n")
                app.stdin.flush()
                f.close()
                s.close()
        check(app.wait(10)==0)
    finally:
        if app.poll() is None:
            app.kill()
            app.wait()
