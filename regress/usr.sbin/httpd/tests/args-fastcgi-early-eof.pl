# test FastCGI closes before the body is read, body is not a request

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
            # wait until httpd has seen the close
            sleep(1);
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
                # empty FCGI_STDOUT, but no FCGI_END_REQUEST
                my $out = "Content-Type: text/plain\r\n\r\n" . "x" x 512;
                print $fs pack( "CCnnx2", 1, 6, 1, length($out) ), $out,
                    pack( "CCnnx2", 1, 6, 1, 0 );
                close($fs)
                    or die ref($self), " fcgi response failed: $!";
            }
        },
        loggrep => {
            qr/^FCGI PARAMS$/ => 1,
        },
    },
);

1;
