# test that Content-Length together with Transfer-Encoding is rejected

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self    = shift;
            my @request = (
                "GET /512 HTTP/1.1",
                "Host: foo.bar",
                "Content-Length: 0",
                "Transfer-Encoding: chunked",
                "",
            );
            print STDERR map { ">>> $_\n" } @request;
            print map        { "$_\r\n" } @request;
            IO::Handle::flush( \*STDOUT );
            http_response( $self, 0 );
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 400 Bad Request$/ => 1,
        },
    },
    httpd => {
        loggrep => {
            qr/malformed \(400 Bad Request\)/ => 1,
        },
    },
);

1;
