# test FastCGI closes after the end of stdout, response is complete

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
            while (<STDIN>) {
                s/\r?\n//;
                print STDERR "<<< $_\n";
            }
        },
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.1 200 OK$/ => 2,
            qr/^<<< x{512}$/            => 2,
            qr/^<<< 0$/                 => 2,
            qr/500 Internal/            => 0,
        },
    },
    fastcgi => {
        func => sub {
            my $self = shift;
            while ( my $fs = $self->{ls}->accept() ) {
                fcgi_request( $self, $fs );
                # empty FCGI_STDOUT, but no FCGI_END_REQUEST
                my $out = "Content-Type: text/plain\r\n\r\n" . "x" x 512;
                print $fs pack( "CCnnx2", 1, 6, 1, length($out) ), $out,
                    pack( "CCnnx2", 1, 6, 1, 0 );
                close($fs)
                    or die ref($self), " fcgi response failed: $!";
            }
        },
        loggrep => {
            qr/^FCGI STDIN: 0$/ => 2,
        },
    },
);

1;
