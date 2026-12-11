# The syslogd is started with reduced file descriptor limits.
# The syslogd listens on 127.0.0.1 TLS socket with client verification.
# The client connects with a client certificate.
# The client creates TCP connections to the TLS socket until syslogd
# defers accept.  Then it closes them so that syslogd can listen again.
# The client writes cleartext into a new TCP connection to the TLS socket.
# The client writes a message into its TLS connection.
# Check that syslogd keeps using TLS on the listen socket after the
# accept was deferred, the cleartext must not show up in the log file.

use strict;
use warnings;
use Socket;

my $cleartext = "cleartext after fd exhaustion must not be logged";

our %args = (
    client => {
	connect => { domain => AF_INET, proto => "tls", addr => "127.0.0.1",
	    port => 6514 },
	sslcert => "client.crt",
	sslkey => "client.key",
	func => sub {
	    my $self = shift;
	    local $| = 1;
	    my @s;
	    # open additional connections until syslogd defers
	    for (my $i = 1; $i <= 30; $i++) {
		$s[$i] = IO::Socket::IP->new(
		    Domain              => AF_INET,
		    Proto               => "tcp",
		    PeerAddr            => "127.0.0.1",
		    PeerPort            => 6514,
		) or die ref($self), " id $i tcp socket connect failed: $!";
		print STDERR "<<< id $i tcp connected\n";
		${$self->{syslogd}}->loggrep("accept deferred")
		    and last;
		${$self->{syslogd}}->loggrep("tls logger .* accepted", 1,
		    $i + 1);
	    }
	    ${$self->{syslogd}}->loggrep("accept deferred", 5)
		or die ref($self), " syslogd did not defer accept";
	    # close connections so that syslogd has slots again
	    for (my $i = 1; $i < @s; $i++) {
		close($s[$i]);
	    }
	    ${$self->{syslogd}}->loggrep("Listen again", 5)
		or die ref($self), " syslogd did not listen again";
	    my $c = IO::Socket::IP->new(
		Domain              => AF_INET,
		Proto               => "tcp",
		PeerAddr            => "127.0.0.1",
		PeerPort            => 6514,
	    ) or die ref($self), " cleartext tcp socket connect failed: $!";
	    print STDERR "<<< cleartext tcp connected\n";
	    print $c "$cleartext\n";
	    print STDERR "<<< $cleartext\n";
	    # fixed: TLS handshake fails, unfixed: plain TCP logger
	    my $tcp = qr/tcp logger .* accepted/;
	    my $tls = qr/tls logger .* connection error: handshake failed: /.
		qr/error:.*:SSL routines:/;
	    ${$self->{syslogd}}->loggrep(qr/$tcp|$tls/, 5)
		or die ref($self), " syslogd did not handle cleartext";
	    close($c);
	    write_log($self);
	},
    },
    syslogd => {
	options => ["-S", "127.0.0.1:6514", "-K", "ca.crt"],
	ulimit => {
	    n => 30,	# open files
	},
	loggrep => {
	    qr{Server CAfile ca.crt} => 1,
	    qr/accept deferred/ => '>=1',
	    qr/Listen again/ => '>=1',
	    qr/tls logger .* accepted/ => '>=2',
	    qr/tls logger .* connection error: handshake failed: /.
		qr/error:.*:SSL routines:/ => '>=1',
	    qr/tcp logger/ => 0,
	},
    },
    file => {
	loggrep => {
	    qr/$cleartext/ => 0,
	    get_testgrep() => 1,
	},
    },
);

1;
