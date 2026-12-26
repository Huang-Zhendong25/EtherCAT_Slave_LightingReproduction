"""Check SSH stdio forwarding without capabilities, real interfaces or the system socket."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
CHILD = """
import sys
from pathlib import Path
import server

def no_hardware(*args):
    raise AssertionError("this test must never start a native session")

def fake_guard(nic):
    assert nic == 'testnic'

directory = Path(sys.argv.pop(1))
server.Session = no_hardware
server.guard_nic = fake_guard
server.Path = lambda value: directory if value == '/run' else Path(value)
server.serve()
"""


def packet(data):
    return json.dumps(data, ensure_ascii=False, separators=(",", ":")).encode() + b"\n"


def check(mode, directory):
    endpoint = directory / f"lustage-{mode}-testnic.sock"
    request = packet(dict(v=1, id=1, op="hello", data={}))
    request += packet(dict(v=1, id=2, op="echo", data={"text":"x"*85000}))
    first = packet(dict(id=1, ok=True, data=dict(mode=mode)))
    last = packet(dict(id=2, ok=True, data={"text":"回读"*15000}))
    received = []
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as listener:
        listener.bind(str(endpoint))
        listener.listen(1)
        listener.settimeout(4)

        def peer():
            conn, _ = listener.accept()
            with conn:
                conn.settimeout(4)
                conn.sendall(first)
                while True:
                    block = conn.recv(4096)
                    if not block:
                        break
                    received.append(block)
                # Client closed stdin. Server must still get its complete reply through.
                conn.sendall(last[:17])
                conn.sendall(last[17:])

        thread = threading.Thread(target=peer, daemon=True)
        thread.start()
        env = os.environ.copy()
        env.pop("LUSTAGE_SOCKET_SERVICE", None)
        child = subprocess.run([sys.executable, "-B", "-c", CHILD, os.path.relpath(directory, ROOT/"code"),
                                "--mode", mode, "--nic", "testnic"], input=request,
                               cwd=ROOT/"code", capture_output=True, timeout=8, env=env)
        thread.join(5)
        assert not thread.is_alive() and child.returncode == 0, child.stderr[:250]
        assert b"".join(received) == request, "request truncated"
        assert child.stdout == first + last, (mode, len(child.stdout), len(child.stderr))
        assert not child.stderr, child.stderr[:250]
    print("PASS", mode, "SSH stdin/stdout, split UTF-8 reply, >64 KiB, half-close")


if __name__ == "__main__":
    # AF_UNIX names are length limited even on a deeply nested test checkout.
    os.chdir(ROOT)
    with tempfile.TemporaryDirectory(dir="output") as temp:
        for backend in ("real", "maintenance"):
            check(backend, Path(os.path.relpath(temp)))
