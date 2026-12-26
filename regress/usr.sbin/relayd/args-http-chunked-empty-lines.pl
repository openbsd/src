# test that many empty lines before a chunk size do not exhaust the stack

use strict;
use warnings;

our %args = (
    client => {
	func => sub {
	    my $self = shift;
	    errignore();
	    write_syswrite($self, "POST /1 HTTP/1.1\r\nHost: foo.bar\r\n".
		"Transfer-Encoding: chunked\r\n\r\n".
		"\r\n" x 300000 . "0\r\n\r\n");
	    http_response($self, 0);
	},
	method => "POST",
	sndbuf => 1048576,
	nocheck => 1,
    },
    relayd => {
	# a large receive buffer allows to read many lines at once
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
	    # the relay removes the empty lines
	    my $line = <STDIN> // "";
	    $line eq "0\r\n"
		or die ref($self), " last chunk expected";
	    print STDERR "last chunk\n";
	    print "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n";
	    IO::Handle::flush(\*STDOUT);
	},
	loggrep => { qr/^last chunk$/ => 1 },
	nocheck => 1,
    },
);

1;
