# test HEAD with the next request in the same packet

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;
            alarm(20);
            print "HEAD /512 HTTP/1.1\r\nHost: foo.bar\r\n\r\n",
                "GET /512 HTTP/1.1\r\nHost: foo.bar\r\n\r\n";
            IO::Handle::flush( \*STDOUT );
            foreach my $method (qw(HEAD GET)) {
                $self->{method} = $method;
                http_response( $self, 512 );
            }
        },
        loggrep => {
            qr/^<<< HTTP\/1\.1 200 OK$/ => 2,
        },
    },
    len => 512,
    md5 => path_md5("512"),
);

1;
