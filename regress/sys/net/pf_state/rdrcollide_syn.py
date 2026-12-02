#!/usr/local/bin/python3
# send TCP SYN packets whose redirected state keys collide on stack side

import os
import re
import threading
from addr import *
from scapy.all import *

class Sniff1(threading.Thread):
	filter = None
	captured = None
	packet = None
	count = None
	timeout = None
	def __init__(self, count=1, timeout=3):
		self.count = count
		self.timeout = timeout
		# clear packets buffered by scapy bpf
		sniff(iface=LOCAL_IF, timeout=1)
		super(Sniff1, self).__init__()
	def run(self):
		self.captured = sniff(iface=LOCAL_IF, filter=self.filter,
		    count=self.count, timeout=self.timeout)
		if self.captured:
			self.packet = self.captured[0]

def remote_stkey():
	with os.popen("ssh "+REMOTE_SSH+" vmstat -m") as vmstat:
		for line in vmstat:
			if line.startswith("pfstkey "):
				return int(line.split()[4])
	print("ERROR: No pfstkey pool in remote vmstat -m.")
	exit(1)

def remote_stateins():
	with os.popen("ssh "+REMOTE_SSH+" pfctl -si") as pfctl:
		for line in pfctl:
			m = re.match(r'\s+state-insert\s+(\d+)', line)
			if m:
				return int(m.group(1))
	print("ERROR: No state-insert counter in remote pfctl -si.")
	exit(1)

# pf.conf redirects ports 7000 to 7099 to port discard.  The wire side
# state keys differ by port, the stack side state keys are equal.
COLLIDE=20

ip=IP(src=FAKE_NET_ADDR, dst=REMOTE_ADDR)
tport=os.getpid() & 0xffff

print("Send SYN packet to port 7000, receive SYN+ACK.")
syn=TCP(sport=tport, dport=7000, flags='S', seq=1, window=(2**16)-1)
synack=sr1(ip/syn, timeout=5)
if synack is None:
	print("ERROR: No SYN+ACK from redirected discard port received.")
	exit(1)

stkey=remote_stkey()
stateins=remote_stateins()
print("Remote pfstkey in use %d, state-insert counter %d." %
    (stkey, stateins))

print("Start sniffer for SYN+ACK packets to colliding SYN.")
sniffer = Sniff1(timeout=5)
sniffer.filter = \
    "ip and src %s and dst %s and tcp dst port %u " \
    "and not tcp src port 7000 and tcp[tcpflags] & tcp-syn != 0" % \
    (ip.dst, ip.src, tport)
sniffer.start()
time.sleep(1)

print("Send %d SYN packets from same port to ports 7001 to %d." %
    (COLLIDE, 7000+COLLIDE))
for port in range(7001, 7001+COLLIDE):
	collide=TCP(sport=tport, dport=port, flags='S', seq=1,
	    window=(2**16)-1)
	send(ip/collide)

sniffer.join(timeout=7)
if sniffer.captured is None:
	print("ERROR: Sniffer did not run.")
	exit(1)
if sniffer.packet is not None:
	print("ERROR: SYN+ACK received, colliding state was inserted.")
	exit(1)

newstkey=remote_stkey()
newstateins=remote_stateins()
print("Remote pfstkey in use %d, state-insert counter %d." %
    (newstkey, newstateins))

print("Send reset to cleanup the connection.")
rst=TCP(sport=synack.dport, dport=synack.sport, flags='RA',
    seq=synack.ack, ack=synack.seq+1)
send(ip/rst)

if newstateins - stateins != COLLIDE:
	print("ERROR: expecting %d state insert failures, got %d." %
	    (COLLIDE, newstateins - stateins))
	exit(1)
if newstkey - stkey >= COLLIDE / 2:
	print("ERROR: %d state keys leaked by %d failed state inserts." %
	    (newstkey - stkey, COLLIDE))
	exit(1)

exit(0)
