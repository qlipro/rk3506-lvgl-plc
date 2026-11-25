#!/usr/bin/env python3
"""PC 端 TCP 监听器：用于验证板子（LVGL 串口助手 Modbus-TCP）能否通过网口发数据过来。

用法（在电脑上，Windows PowerShell / cmd 均可）：
    python tcp_listen.py            # 监听 0.0.0.0:502
    python tcp_listen.py 9000       # 监听 0.0.0.0:9000

行为：
  1. 收到板子发来的任意字节，按 HEX 打印；
  2. 若收到的是 Modbus TCP（MBAP+PDU），自动回一个"合法"的读保持寄存器应答，
     这样板子上的终端页就能看到 RX 数据（证明双向连通）；
  3. 想回什么自己改 reply_for()。
"""
import socket
import sys
import datetime
import functools

print = functools.partial(print, flush=True)  # noqa: A001

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 502


def hexdump(data: bytes) -> str:
    return " ".join(f"{b:02X}" for b in data)


def reply_for(req: bytes) -> bytes:
    """给 Modbus TCP 请求造一个应答；不是 Modbus 就原样回显。"""
    if len(req) >= 8:
        header = req[0:7]          # TXID(2) PROTO(2) LEN(2) UNIT(1)
        pdu = req[7:]
        func = pdu[0]
        if func == 0x03:            # read holding registers
            start = int.from_bytes(pdu[1:3], "big")
            qty = int.from_bytes(pdu[3:5], "big")
            qty = max(1, min(qty, 125))
            body = bytearray([0x03, qty * 2])
            for i in range(qty):
                body += (0x1000 + start + i).to_bytes(2, "big")
            return header[0:4] + (len(body) + 1).to_bytes(2, "big") + req[6:7] + bytes(body)
        if func == 0x01:            # read coils
            qty = int.from_bytes(pdu[3:5], "big")
            nbyte = (qty + 7) // 8
            body = bytes([0x01, nbyte]) + b"\x55" * nbyte
            return header[0:4] + (len(body) + 1).to_bytes(2, "big") + req[6:7] + body
    return req                     # 其它情况：原样回显，便于确认收发


def main() -> None:
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", PORT))
    srv.listen(4)
    host = socket.gethostbyname(socket.gethostname())
    print(f"[{datetime.datetime.now():%H:%M:%S}] listening on 0.0.0.0:{PORT} "
          f"(把板子上的 TCP host 填成电脑网口 IP，比如 {host})")
    try:
        while True:
            conn, addr = srv.accept()
            print(f"[{datetime.datetime.now():%H:%M:%S}] connect from {addr[0]}:{addr[1]}")
            conn.settimeout(3.0)
            with conn:
                while True:
                    try:
                        data = conn.recv(4096)
                    except socket.timeout:
                        break
                    if not data:
                        break
                    print(f"  RX {len(data):3d} B  {hexdump(data)}")
                    rsp = reply_for(data)
                    if rsp:
                        conn.sendall(rsp)
                        print(f"  TX {len(rsp):3d} B  {hexdump(rsp)}")
            print(f"[{datetime.datetime.now():%H:%M:%S}] closed")
    except KeyboardInterrupt:
        print("\nbye")
    finally:
        srv.close()


if __name__ == "__main__":
    main()
