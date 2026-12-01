#!/usr/local/bin/python3
# send bogus TCP SYN packet, pf must reply with challenge ACK

import os
import threading
from addr import *
from scapy.all import *

# We cannot use scapy's sr() function, the receive side ignores
# the packet we expect to see due to mismatching sequence numbers.
# The bogus_syn uses seq 1000000, while the response sent back by pf
# has an ack that fits the regular session opened by syn.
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

ip=IP(src=FAKE_NET_ADDR, dst=REMOTE_ADDR)
tport=os.getpid() & 0xffff

print("Send SYN packet, receive SYN+ACK.")
syn=TCP(sport=tport, dport='echo', seq=1, flags='S', window=(2**16)-1)
synack=sr1(ip/syn, timeout=5)

if synack is None:
	print("ERROR: No matching SYN+ACK packet received.")
	exit(1)

print("Send ACK packet to finish handshake.")
ack=TCP(sport=synack.dport, dport=synack.sport, seq=2, flags='A',
    ack=synack.seq+1)
send(ip/ack)

print("Connection is established, send bogus SYN, expect challenge ACK.")
bogus_syn=TCP(sport=syn.sport, dport=syn.dport, seq=1000000, flags='S',
    window=(2**16)-1)
sniffer = Sniff1(timeout=5)
sniffer.filter = "src %s and tcp port %u and dst %s and tcp port %u " \
    "and tcp[tcpflags] = tcp-ack" % (ip.dst, syn.dport, ip.src, syn.sport)
sniffer.start()
time.sleep(1)
send(ip/bogus_syn)
sniffer.join(timeout=7)
challenge_ack = sniffer.packet

if challenge_ack is None:
	print("ERROR: No matching ACK packet received.")
	exit(1)

if challenge_ack.seq != synack.seq+1:
	print("ERROR: expecting seq %d got %d in challenge ack." % \
	    (synack.seq+1, challenge_ack.seq))
	exit(1)

print("Send reset to cleanup the connection.")
rst=TCP(sport=synack.dport, dport=synack.sport, flags='RA',
    seq=synack.ack, ack=synack.seq)
send(ip/rst)

exit(0)
