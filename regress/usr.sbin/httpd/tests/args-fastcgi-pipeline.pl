# test two requests in one packet, FastCGI keeps its connections open

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;
            alarm(20);
            print "GET /one HTTP/1.1\r\nHost: foo.bar\r\n\r\n",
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
        func => sub {
            my $self = shift;
            my @open;
            while ( my $fs = $self->{ls}->accept() ) {
                fcgi_request( $self, $fs );
                # the duplicate survives the close in fcgi_response()
                open( my $dup, '<&', $fs )
                    or die ref($self), " dup failed: $!";
                push @open, $dup;
                fcgi_response( $self, $fs, 512 );
            }
        },
        loggrep => {
            qr/^FCGI STDIN: 0$/ => 2,
        },
    },
);

1;
