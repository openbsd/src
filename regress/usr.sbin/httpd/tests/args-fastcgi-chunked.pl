# test chunked POST to FastCGI with the next request in the same packet

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;
            print "POST /one HTTP/1.1\r\nHost: foo.bar\r\n",
                "Transfer-Encoding: chunked\r\n\r\n",
                "5\r\nhello\r\n0\r\n\r\n",
                "GET /two HTTP/1.1\r\nHost: foo.bar\r\n\r\n";
            IO::Handle::flush( \*STDOUT );
            http_response( $self, 512 );
            http_response( $self, 512 );
        },
        loggrep => {
            qr/^<<< HTTP\/1\.1 200 OK$/ => 2,
        },
    },
    fastcgi => {
        options => ["pass chunked"],
        loggrep => {
            qr/^FCGI STDIN: 5$/ => 1,
            qr/^FCGI STDIN: 0$/ => 1,
        },
    },
);

1;
