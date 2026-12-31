# test divert-to with tcp keepalive and server in other routing domain
# create a divert-to in rule with rtable on the remote machine
# client and server write into TCP stream and read from it
# connection is idle longer than keepalive timeout of the server
# client and server write into TCP stream and read from it again

use strict;
use warnings;

# keepidle=3 keepintvl=1, connection is dropped after 3 + 8 * 1 seconds
our %args = (
    protocol => "tcp",
    client => {
	func => \&write_read_idle_stream,
	idle => 15,
    },
    server => {
	func => \&write_read_idle_stream,
	idle => 15,
	keepalive => 1,
    },
    divert => "to",
    rtable => 11,
    block => 1,
);
