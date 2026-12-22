# The syslogd gets a directory as config file and cannot open it.
# The syslogd uses the fallback config *.ERR to console, *.PANIC to all users.
# The client writes an error, an emergency, and an info message.
# Find error and emergency message in console log, not the info message.
# Find emergency message in user log, not the error message.
# Check that syslogd logs that it cannot open the config file.

use strict;
use warnings;
use Sys::Syslog qw(:macros);

our %args = (
    client => {
	func => sub {
	    my $self = shift;
	    syslog(LOG_ERR, "test fallback config error");
	    syslog(LOG_EMERG, "test fallback config emergency");
	    write_log($self);
	},
    },
    syslogd => {
	conffile => "/var/empty",
	noconf => 1,
	loggrep => {
	    qr/priv_open_config failed/ => 1,
	    qr/cannot open \/var\/empty/ => 1,
	    get_testgrep() => 1,
	},
    },
    server => { noserver => 1 },
    file => { nocheck => 1 },
    pipe => { nocheck => 1 },
    console => {
	loggrep => {
	    qr/test fallback config error/ => 1,
	    qr/test fallback config emergency/ => 1,
	    get_testgrep() => 0,
	},
    },
    user => {
	loggrep => {
	    qr/Message from syslogd/ => 1,
	    qr/test fallback config error/ => 0,
	    qr/test fallback config emergency/ => 1,
	    get_testgrep() => 0,
	},
    },
);

1;
