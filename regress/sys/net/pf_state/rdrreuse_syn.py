#!/usr/local/bin/python3
# send TCP SYN packet whose redirected state key reuses a closed state

import os
import re
from addr import *
from scapy.all import *

def remote_stateins():
	with os.popen("ssh "+REMOTE_SSH+" pfctl -si") as pfctl:
		for line in pfctl:
			m = re.match(r'\s+state-insert\s+(\d+)', line)
			if m:
				return int(m.group(1))
	print("ERROR: No state-insert counter in remote pfctl -si.")
	exit(1)

def remote_states():
	states = []
	with os.popen("ssh "+REMOTE_SSH+" pfctl -ss") as pfctl:
		for line in pfctl:
			if "%s:%d " % (FAKE_NET_ADDR, tport) in line:
				print(line, end='')
				states.append(line)
	return states

# pf.conf redirects ports 7000 to 7099 to port discard.  The wire side
# state keys differ by port, the stack side state keys are equal.

ip=IP(src=FAKE_NET_ADDR, dst=REMOTE_ADDR)
tport=os.getpid() & 0xffff

print("Send SYN packet to port 7000, receive SYN+ACK.")
syn=TCP(sport=tport, dport=7000, flags='S', seq=1, window=(2**16)-1)
synack=sr1(ip/syn, timeout=5)
if synack is None:
	print("ERROR: No SYN+ACK from redirected discard port received.")
	exit(1)

print("Send reset, pf moves both peers of the state to TIME_WAIT.")
rst=TCP(sport=synack.dport, dport=synack.sport, flags='RA',
    seq=synack.ack, ack=synack.seq+1)
send(ip/rst)

print("Check remote state of port 7000 is closed.")
states=remote_states()
if len([s for s in states
    if ":7000)" in s and "TIME_WAIT:TIME_WAIT" in s]) != 1:
	print("ERROR: No closed state for port 7000 on remote.")
	exit(1)

stateins=remote_stateins()

# The stack side state key of the new connection exists in the closed
# state.  pf reuses the existing key and removes the old state.  The
# new key is freed, pf must translate with the reused one.
print("Send SYN packet from same port to port 7001, receive SYN+ACK.")
syn=TCP(sport=tport, dport=7001, flags='S', seq=1001, window=(2**16)-1)
synack=sr1(ip/syn, timeout=5)
if synack is None:
	print("ERROR: No SYN+ACK from reused state key received.")
	exit(1)
if synack.ack != syn.seq+1:
	print("ERROR: expecting ack %d, got ack %d in SYN+ACK." %
	    (syn.seq+1, synack.ack))
	exit(1)

print("Check remote state of port 7001 replaced state of port 7000.")
states=remote_states()
if len([s for s in states if ":7001)" in s]) != 1:
	print("ERROR: No state for port 7001 on remote.")
	exit(1)
if len([s for s in states if ":7000)" in s]) != 0:
	print("ERROR: Old state for port 7000 not removed on remote.")
	exit(1)

print("Send reset to cleanup the connection.")
rst=TCP(sport=synack.dport, dport=synack.sport, flags='RA',
    seq=synack.ack, ack=synack.seq+1)
send(ip/rst)

newstateins=remote_stateins()
if newstateins != stateins:
	print("ERROR: %d state insert failures, state key not reused." %
	    (newstateins - stateins))
	exit(1)

exit(0)
