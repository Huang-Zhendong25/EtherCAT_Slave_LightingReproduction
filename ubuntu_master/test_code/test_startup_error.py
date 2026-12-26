"""Exercise a failed native scan without loading SOEM or opening a network device."""
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CHILD = """
import os, sys
from pathlib import Path
if os.name == 'nt':
    # Windows test only. The Linux test exercises the actual fcntl lock.
    from unittest.mock import Mock
    sys.modules['fcntl'] = Mock(LOCK_EX=2, LOCK_NB=4)
import server
def fail_scan(*args):
    raise RuntimeError('slave 1: SDO read 0x1018:01')
server.BASE = Path(sys.argv.pop(1))
server.Session = fail_scan
server.serve()
"""


def check():
    hello = b'{"v":1,"id":37,"op":"hello","data":{}}\n'
    with tempfile.TemporaryDirectory() as temp:
        cmd = [sys.executable, "-B", "-c", CHILD, temp, "--mode", "sim"]
        if os.name == "nt":
            child = subprocess.run(cmd, input=hello, cwd=ROOT/"code", capture_output=True, timeout=6)
            response, log = child.stdout, child.stderr
        else:
            # Match systemd StandardInput=socket / StandardOutput=socket.
            client, service = socket.socketpair()
            with client, service:
                client.settimeout(6)
                client.sendall(hello)
                with subprocess.Popen(cmd, cwd=ROOT/"code", stdin=service, stdout=service,
                                      stderr=subprocess.PIPE) as child:
                    service.close()
                    try:
                        with client.makefile("rb") as reader:
                            response = reader.readline()
                            assert reader.read() == b""
                        _, log = child.communicate(timeout=4)
                    finally:
                        if child.poll() is None:
                            child.kill()
        assert child.returncode == 0, log
        error = "slave 1: SDO read 0x1018:01"
        assert json.loads(response) == {"id":37, "ok":False, "error":error}, response
        assert error.encode() in log, log
        print("PASS failed handshake returns SDO cause with original request id and logs it")


if __name__ == "__main__":
    check()
