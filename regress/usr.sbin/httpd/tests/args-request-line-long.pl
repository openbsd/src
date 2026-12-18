# test that a request line longer than SERVER_MAXHEADERLENGTH is rejected

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;

            # no header and no empty line, so httpd reads all we sent
            my $request = "GET /" . ( "a" x 9000 ) . " HTTP/1.0";
            print STDERR ">>> GET /a...a HTTP/1.0\n";
            print "$request\r\n";
            IO::Handle::flush( \*STDOUT );
            http_response( $self, 0 );
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 413 Payload Too Large$/ => 1,
        },
    },
    httpd => {
        loggrep => {
            qr/\(413 Payload Too Large\)/ => 1,
        },
    },
);

1;
