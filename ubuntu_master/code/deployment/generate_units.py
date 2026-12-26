"""Only generate configuration in an output directory. Never installs or starts it."""
import argparse
import re
from pathlib import Path

p=argparse.ArgumentParser()
p.add_argument("--nic",required=True)
p.add_argument("--operator",default="firefly")
p.add_argument("--out",type=Path,default=Path(__file__).resolve().parents[2]/"output/units")
args=p.parse_args()
if not re.fullmatch("[a-zA-Z0-9][a-zA-Z0-9_.-]{0,14}",args.nic):
    p.error("Invalid physical interface")
if not re.fullmatch("[a-z_][a-z0-9_-]{0,30}",args.operator):
    p.error("Invalid SSH account")
args.out.mkdir(parents=True,exist_ok=True)
for mode in ("real","maintenance"):
    name=f"lustage-{mode}-{args.nic}"
    (args.out/(name+".socket")).write_text(f"""[Unit]
Description=Lustage {mode} local socket on {args.nic}
[Socket]
ListenStream=/run/{name}.sock
SocketUser={args.operator}
SocketMode=0600
Accept=yes
MaxConnections=1
RemoveOnStop=yes
[Install]
WantedBy=sockets.target
""")
    (args.out/(name+"@.service")).write_text(f"""[Unit]
Description=Lustage {mode} one isolated SSH session
[Service]
User=lustage-ec
StateDirectory=lustage
StateDirectoryMode=0700
WorkingDirectory=/opt/lustage/code
Environment=LUSTAGE_SOCKET_SERVICE=yes
ExecStart=/usr/bin/python3 -I -B -c "import sys;sys.path.insert(0,'/opt/lustage/code');from server import serve;serve()" --mode {mode} --nic {args.nic} --state-dir /var/lib/lustage
StandardInput=socket
StandardOutput=socket
StandardError=journal
NoNewPrivileges=yes
AmbientCapabilities=CAP_NET_RAW CAP_NET_ADMIN
CapabilityBoundingSet=CAP_NET_RAW CAP_NET_ADMIN
LimitRTPRIO=50
LimitMEMLOCK=512M
ProtectSystem=strict
ProtectHome=yes
PrivateTmp=yes
RestrictAddressFamilies=AF_UNIX AF_NETLINK AF_INET AF_INET6 AF_PACKET
UMask=0077
""")
print("Generated four units only:",args.out)
