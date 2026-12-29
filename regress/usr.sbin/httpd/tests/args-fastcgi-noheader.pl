# test FastCGI ends the request without header and stays connected

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;
            alarm(20);
            print "GET /one HTTP/1.1\r\nHost: foo.bar\r\n\r\n";
            IO::Handle::flush( \*STDOUT );
            http_response( $self, 0 );
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 500 Internal Server Error$/ => 1,
        },
    },
    fastcgi => {
        func => sub {
            my $self = shift;
            my @open;
            while ( my $fs = $self->{ls}->accept() ) {
                fcgi_request( $self, $fs );
                # only FCGI_END_REQUEST
                print $fs pack( "CCnnx2x8", 1, 3, 1, 8 );
                IO::Handle::flush($fs);
                push @open, $fs;
            }
        },
        loggrep => {
            qr/^FCGI STDIN: 0$/ => 1,
        },
    },
);

1;
