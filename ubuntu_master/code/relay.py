"""Bridge one SSH stdio stream to a local, administrator-configured Unix socket."""
import os
import selectors
import socket


def bridge(path):
    with socket.socket(socket.AF_UNIX,socket.SOCK_STREAM) as sock, selectors.DefaultSelector() as sel:
        sock.connect(str(path))
        sel.register(0,selectors.EVENT_READ)
        sel.register(sock,selectors.EVENT_READ)
        while True:
            for key,_ in sel.select():
                if key.fd==0:
                    chunk=os.read(0,65536)
                    if not chunk:
                        sel.unregister(0)
                        sock.shutdown(socket.SHUT_WR)
                    else:
                        sock.sendall(chunk)
                else:
                    data=sock.recv(65536)
                    if not data:
                        return
                    while data:
                        data=data[os.write(1,data):]
