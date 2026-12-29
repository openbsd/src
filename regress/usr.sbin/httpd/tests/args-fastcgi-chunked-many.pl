# test chunked POST to FastCGI followed by many empty chunked bodies

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;
            print "POST /one HTTP/1.1\r\nHost: foo.bar\r\n",
                "Transfer-Encoding: chunked\r\n\r\n",
                "5\r\nhello\r\n0\r\n\r\n", "0\r\n\r\n" x 700;
            IO::Handle::flush( \*STDOUT );
            http_response( $self, 512 );
            http_response( $self, 0 );
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.1 200 OK$/          => 1,
            qr/^<<< HTTP\/1\.0 400 Bad Request$/ => 1,
        },
    },
    fastcgi => {
        options => ["pass chunked"],
        loggrep => {
            qr/^FCGI STDIN: / => 1,
        },
    },
);

1;
