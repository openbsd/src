# test that CONNECT is rejected, httpd is not a forward proxy

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;
            my @request =
              ( "CONNECT foo.bar:443 HTTP/1.0", "Host: foo.bar:443", "", );
            print STDERR map { ">>> $_\n" } @request;
            print map        { "$_\r\n" } @request;
            IO::Handle::flush( \*STDOUT );
            http_response( $self, 0 );
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 501 Not Implemented$/ => 1,
        },
    },
    httpd => {
        loggrep => {
            qr/not implemented \(501 Not Implemented\)/ => 1,
        },
    },
);

1;
