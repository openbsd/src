# test that many small chunks in the input buffer do not exhaust the stack

use strict;
use warnings;

my $chunks = "1\r\na\r\n" x 150000;
my $len = length($chunks);
our %args = (
    client => {
	func => sub {
	    my $self = shift;
	    errignore();
	    write_syswrite($self, "POST /1 HTTP/1.1\r\nHost: foo.bar\r\n".
		"Transfer-Encoding: chunked\r\n\r\n". $chunks. "0\r\n\r\n");
	    http_response($self, 0);
	},
	method => "POST",
	sndbuf => 1048576,
	nocheck => 1,
    },
    relayd => {
	# a large receive buffer allows to read many chunks at once
	protocol => [ "http", "tcp socket buffer 1048576", "pass" ],
	loggrep => { qr/lost child/ => 0 },
    },
    server => {
	func => sub {
	    my $self = shift;
	    errignore();
	    local $/ = "\r\n";
	    while (<STDIN>) {
		last if $_ eq "\r\n";
	    }
	    my $body = "";
	    while (<STDIN>) {
		last if $_ eq "0\r\n";
		$body .= $_;
	    }
	    $body eq $chunks
		or die ref($self), " bad body, length ", length($body);
	    print STDERR "LEN: ", length($body), "\n";
	    print "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
	    IO::Handle::flush(\*STDOUT);
	},
	loggrep => { qr/^LEN: $len$/ => 1 },
	nocheck => 1,
    },
);

1;
