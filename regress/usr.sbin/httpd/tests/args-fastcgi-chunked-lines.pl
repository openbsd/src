# test chunked POST to FastCGI with many empty lines before the chunk

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;
            print "GET /one HTTP/1.1\r\nHost: foo.bar\r\n\r\n",
                "POST /two HTTP/1.1\r\nHost: foo.bar\r\n",
                "Transfer-Encoding: chunked\r\n\r\n",
                "\r\n" x 32000, "5\r\nhello\r\n0\r\n\r\n";
            IO::Handle::flush( \*STDOUT );
            http_response( $self, 512 );
            http_response( $self, 512 );
        },
        loggrep => {
            qr/^<<< HTTP\/1\.1 200 OK$/ => 2,
        },
    },
    fastcgi => {
        func => sub {
            my $self = shift;
            while ( my $fs = $self->{ls}->accept() ) {
                fcgi_request( $self, $fs );
                # collect the client data, httpd reads it in one go
                sleep 1;
                fcgi_response( $self, $fs, 512 );
            }
        },
        options => ["pass chunked"],
        loggrep => {
            qr/^FCGI STDIN: 0$/ => 1,
            qr/^FCGI STDIN: 5$/ => 1,
        },
    },
    httpd => {
        http => ["tcp socket buffer 131072"],
    },
);

1;
