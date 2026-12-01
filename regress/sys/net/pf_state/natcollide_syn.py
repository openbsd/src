#!/usr/local/bin/python3
# send TCP SYN packets from different sources that nat-to translates equally

import ipaddress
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

def remote_counter(name):
	with os.popen("ssh "+REMOTE_SSH+" pfctl -si") as pfctl:
		for line in pfctl:
			m = re.match(r'\s+%s\s+(\d+)' % name, line)
			if m:
				return int(m.group(1))
	print("ERROR: No %s counter in remote pfctl -si." % name)
	exit(1)

# pf.conf translates TCP packets between FAKE_NET addresses to ports
# 7100 to 7199 with nat-to FAKE_NET_ADDR static-port.  Packets from
# different sources with the same source port get the same translated
# address and port.  pf must refuse all but the first translation.
COLLIDE=20

hosts=[str(h) for h in ipaddress.ip_network(FAKE_NET).hosts()
    if str(h) != FAKE_NET_ADDR]
dst_addr=hosts[0]
src_addr=hosts[1]
collide_addrs=hosts[2:2+COLLIDE]
e=Ether(src=LOCAL_MAC, dst=REMOTE_MAC)
tport=os.getpid() & 0xffff

stkey=remote_stkey()
stateins=remote_counter("state-insert")
translate=remote_counter("translate")
print("Remote pfstkey in use %d, state-insert %d, translate %d." %
    (stkey, stateins, translate))

print("Start sniffer for forwarded SYN packets.")
sniffer = Sniff1(count=1+COLLIDE, timeout=8)
sniffer.filter = \
    "ip and src %s and dst %s and tcp src port %u and tcp dst port 7100 " \
    "and tcp[tcpflags] & tcp-syn != 0" % \
    (FAKE_NET_ADDR, dst_addr, tport)
sniffer.start()
time.sleep(1)

print("Send SYN packet from %s, it is translated." % src_addr)
ip=IP(src=src_addr, dst=dst_addr)
syn=TCP(sport=tport, dport=7100, flags='S', seq=1, window=(2**16)-1)
sendp(e/ip/syn, iface=LOCAL_IF)
time.sleep(1)

print("Send %d SYN packets from same port and other sources." % COLLIDE)
for addr in collide_addrs:
	collide=TCP(sport=tport, dport=7100, flags='S', seq=1001,
	    window=(2**16)-1)
	sendp(e/IP(src=addr, dst=dst_addr)/collide, iface=LOCAL_IF)

sniffer.join(timeout=10)
if sniffer.captured is None:
	print("ERROR: Sniffer did not run.")
	exit(1)

newstkey=remote_stkey()
newstateins=remote_counter("state-insert")
newtranslate=remote_counter("translate")
print("Remote pfstkey in use %d, state-insert %d, translate %d." %
    (newstkey, newstateins, newtranslate))

print("Send reset to cleanup the connection.")
rst=TCP(sport=tport, dport=7100, flags='R', seq=2)
sendp(e/ip/rst, iface=LOCAL_IF)

fwd=[p for p in sniffer.captured if p[TCP].seq == 1]
if len(fwd) != 1:
	print("ERROR: expecting 1 translated SYN, got %d." % len(fwd))
	exit(1)
fwd=[p for p in sniffer.captured if p[TCP].seq == 1001]
if len(fwd) != 0:
	print("ERROR: %d colliding SYN packets were translated." % len(fwd))
	exit(1)
if newtranslate - translate != COLLIDE:
	print("ERROR: expecting %d translation failures, got %d." %
	    (COLLIDE, newtranslate - translate))
	exit(1)
if newstateins != stateins:
	print("ERROR: %d state insert failures, translation not refused." %
	    (newstateins - stateins))
	exit(1)
if newstkey - stkey >= COLLIDE:
	print("ERROR: %d state keys leaked by %d refused translations." %
	    (newstkey - stkey, COLLIDE))
	exit(1)

exit(0)
