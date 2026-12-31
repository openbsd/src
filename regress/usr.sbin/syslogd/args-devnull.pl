# The syslogd has /dev/null as additional log file in its config.
# The client writes a message to Sys::Syslog native method.
# The syslogd writes it into a file and through a pipe and to tty.
# The syslogd passes it via UDP to the loghost.
# The server receives the message on its UDP socket.
# Find the message in client, file, pipe, console, user, syslogd, server log.
# Check that syslogd can open /dev/null and uses it as log file.

use strict;
use warnings;

our %args = (
    syslogd => {
	conf => "\$selector\t/dev/null\n",
	loggrep => {
	    qr{priv_open_log} => 0,
	    qr{Logging to FILE /dev/null} => '>=1',
	    get_testgrep() => 1,
	},
    },
);

1;
