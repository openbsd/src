# test FastCGI ends the request before the body is read, body is not a request

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;
            alarm(20);
            my $body = "GET /hidden HTTP/1.1\r\nHost: foo.bar\r\n"
                . "Connection: close\r\n\r\n";
            print "POST /one HTTP/1.1\r\nHost: foo.bar\r\n",
                "Content-Length: ", length($body), "\r\n\r\n";
            IO::Handle::flush( \*STDOUT );
            http_response( $self, 512 );
            # httpd may have closed the connection
            print $body;
            IO::Handle::flush( \*STDOUT );
            while (<STDIN>) {
                s/\r?\n//;
                print STDERR "<<< $_\n";
            }
        },
        loggrep => {
            qr/^<<< HTTP\/1\.1 200 OK$/ => 1,
            qr/HTTP\/1\.\d \d+/         => 1,
        },
    },
    fastcgi => {
        func => sub {
            my $self = shift;
            while ( my $fs = $self->{ls}->accept() ) {
                # read up to the end of the parameters, not the body
                my ( $type, $len );
                do {
                    read( $fs, my $header, 8 ) == 8
                        or die ref($self), " read fcgi header failed: $!";
                    ( $type, $len ) = unpack( "xCx2n", $header );
                    read( $fs, my $content, $len ) == $len
                        or die ref($self), " read fcgi content failed: $!";
                } until ( $type == 4 && $len == 0 );
                print STDERR "FCGI PARAMS\n";
                fcgi_response( $self, $fs, 512 );
            }
        },
        loggrep => {
            qr/^FCGI PARAMS$/ => 1,
        },
    },
);

1;
