#!/usr/local/bin/python3
# send TCP SYN packet through REMOTE that nat-to translates on output

import ipaddress
import os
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

# pf.conf translates TCP packets between FAKE_NET addresses to port
# 7101 with nat-to REMOTE_ADDR when REMOTE forwards them.  The reply
# to REMOTE_ADDR must be translated back and forwarded to the source.

hosts=[str(h) for h in ipaddress.ip_network(FAKE_NET).hosts()
    if str(h) != FAKE_NET_ADDR]
dst_addr=hosts[0]
src_addr=hosts[1]
e=Ether(src=LOCAL_MAC, dst=REMOTE_MAC)
ip=IP(src=src_addr, dst=dst_addr)
tport=os.getpid() & 0xffff

print("Start sniffer for forwarded SYN packet.")
sniffer = Sniff1(timeout=5)
sniffer.filter = \
    "ip and src %s and dst %s and tcp dst port 7101 " \
    "and tcp[tcpflags] = tcp-syn" % (REMOTE_ADDR, dst_addr)
sniffer.start()
time.sleep(1)

print("Send SYN packet from %s to %s, it is translated." %
    (src_addr, dst_addr))
syn=TCP(sport=tport, dport=7101, flags='S', seq=1, window=(2**16)-1)
sendp(e/ip/syn, iface=LOCAL_IF)

sniffer.join(timeout=7)
nat_syn = sniffer.packet
if nat_syn is None:
	print("ERROR: No translated SYN packet forwarded.")
	exit(1)
if nat_syn.seq != syn.seq:
	print("ERROR: expecting seq %d, got seq %d in translated SYN." %
	    (syn.seq, nat_syn.seq))
	exit(1)
nport=nat_syn.sport
print("SYN packet was translated to %s port %d." % (REMOTE_ADDR, nport))

print("Start sniffer for forwarded SYN+ACK packet.")
sniffer = Sniff1(timeout=5)
sniffer.filter = \
    "ip and src %s and dst %s and tcp src port 7101 and tcp dst port %u " \
    "and tcp[tcpflags] = tcp-syn|tcp-ack" % (dst_addr, src_addr, tport)
sniffer.start()
time.sleep(1)

print("Send SYN+ACK packet to %s port %d, it is translated back." %
    (REMOTE_ADDR, nport))
synack=TCP(sport=7101, dport=nport, flags='SA', seq=1000, ack=syn.seq+1,
    window=(2**16)-1)
sendp(e/IP(src=dst_addr, dst=REMOTE_ADDR)/synack, iface=LOCAL_IF)

sniffer.join(timeout=7)
nat_synack = sniffer.packet
if nat_synack is None:
	print("ERROR: No translated SYN+ACK packet forwarded.")
	exit(1)
if nat_synack.seq != synack.seq or nat_synack.ack != syn.seq+1:
	print("ERROR: expecting seq %d ack %d, got seq %d ack %d "
	    "in translated SYN+ACK." %
	    (synack.seq, syn.seq+1, nat_synack.seq, nat_synack.ack))
	exit(1)

print("Send reset to cleanup the connection.")
rst=TCP(sport=tport, dport=7101, flags='RA', seq=syn.seq+1,
    ack=synack.seq+1)
sendp(e/ip/rst, iface=LOCAL_IF)

exit(0)
