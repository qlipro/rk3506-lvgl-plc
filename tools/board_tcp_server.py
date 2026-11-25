import socket, sys

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 1502
srv = socket.socket()
srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
srv.bind(("0.0.0.0", PORT))
srv.listen(1)
print(f"board listening on 0.0.0.0:{PORT}", flush=True)
conn, addr = srv.accept()
print("connected from", addr, flush=True)
data = conn.recv(256)
print("RX", len(data), "B:", data.hex(" "), flush=True)
if len(data) >= 12 and data[7] == 0x03:
    start = (data[8] << 8) | data[9]
    qty = (data[10] << 8) | data[11]
    pdu = bytes([data[6], 0x03, qty * 2]) + b"".join(
        ((0x1000 + start + i).to_bytes(2, "big")) for i in range(qty)
    )
    mbap = data[0:4] + len(pdu).to_bytes(2, "big")
    rsp = mbap + pdu
else:
    rsp = data
conn.sendall(rsp)
print("TX", len(rsp), "B:", rsp.hex(" "), flush=True)
conn.close()
srv.close()
print("done", flush=True)
