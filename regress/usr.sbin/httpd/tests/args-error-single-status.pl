# test that an error response has one status line and closes the connection

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;

            # the second request must not be answered
            my @request = (
                "GET /nonexistent HTTP/1.1",
                "Host: foo.bar",
                "",
                "GET /512 HTTP/1.1",
                "Host: foo.bar", "",
            );
            print STDERR map { ">>> $_\n" } @request;
            print map        { "$_\r\n" } @request;
            IO::Handle::flush( \*STDOUT );
            http_response( $self, 0 );
            my $rest = do { local $/; <STDIN> }
              // "";
            print STDERR map { "<<< $_\n" } split( /\r?\n/, $rest );
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\//                    => 1,
            qr/^<<< HTTP\/1\.0 404 Not Found$/ => 1,
            qr/^<<< Connection: close$/        => 1,
        },
    },
    httpd => {
        loggrep => {
            qr/\(404 Not Found\)/ => 1,
        },
    },
);

1;
