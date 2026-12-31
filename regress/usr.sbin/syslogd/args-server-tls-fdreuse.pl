# The TLS server closes the connection to syslogd.
# The client connects to the TCP socket of syslogd before the TLS reconnect.
# Its connection gets the file descriptor of the closed loghost connection.
# The client writes a message to Sys::Syslog native method.
# The syslogd does a TLS reconnect and passes it to loghost.
# Find the message in client, file, pipe, syslogd, server log.
# Check that the client does not receive the message meant for the loghost.
# Check that syslogd does not write with the freed TLS context.

use strict;
use warnings;
use IO::Socket::IP;
use Socket;

our %args = (
    client => {
	func => sub { write_between2logs(shift, sub {
	    my $self = shift;
	    ${$self->{syslogd}}->loggrep(
		qr/loghost .* connection close/, 5)
		or die ref($self), " no connection close in syslogd.log";
	    my $cs = IO::Socket::IP->new(
		Proto    => "tcp",
		Domain   => AF_INET,
		PeerAddr => "127.0.0.1",
		PeerPort => 514,
	    ) or die ref($self), " tcp socket connect failed: $!";
	    ${$self->{syslogd}}->loggrep(qr/tcp logger .* accepted/, 5)
		or die ref($self), " no logger accepted in syslogd.log";
	    write_message($self, get_secondlog());
	    ${$self->{server}}->loggrep(get_secondlog(), 5);
	    $cs->blocking(0);
	    my $n = sysread($cs, my $buf, 8192);
	    die ref($self), " received from syslogd: $buf" if $n;
	    die ref($self), " connection closed by syslogd" if defined($n);
	    ${$self->{server}}->loggrep(get_secondlog())
		or die ref($self), " no second message in server.log";
	})},
	loggrep => {
	    get_between2loggrep(),
	},
    },
    syslogd => {
	options => ["-T", "127.0.0.1:514"],
	# Messages from syslogd itself to the loghost would hide the bug.
	loghost => '$objdir/file-0.log',
	conf => "uucp.*\t\@tls://127.0.0.1:\$connectport\n",
	loggrep => {
	    qr/Logging to FORWTLS \@tls:\/\/127.0.0.1:\d+/ => '>=4',
	    qr/syslogd\[\d+\]: tcp logger .* accepted/ => 1,
	    # The stale write event would use the freed TLS context and fail.
	    qr/loghost .* connection error/ => 0,
	    get_between2loggrep(),
	},
    },
    server => {
	listen => { domain => AF_INET, proto => "tls", addr => "127.0.0.1" },
	func => sub { accept_between2logs(shift, sub {
	    my $self = shift;
	    shutdown(\*STDOUT, 1)
		or die ref($self), " shutdown write failed: $!";
	})},
	loggrep => {
	    qr/^Accepted$/ => 2,
	    get_secondlog() => 1,
	    get_between2loggrep(),
	},
    },
    file => {
	loggrep => {
	    get_secondlog() => 1,
	    get_between2loggrep(),
	},
    },
    multifile => [
	{ loggrep => { get_secondlog() => 1 } },
    ],
);

1;
