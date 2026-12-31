# test FastCGI closes before Content-Length, no other response may follow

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
            qr/HTTP\/1\.1 200 OK/ => 1,
            qr/x{512}/            => 1,
        },
    },
    fastcgi => {
        func => sub {
            my $self = shift;
            while ( my $fs = $self->{ls}->accept() ) {
                fcgi_request( $self, $fs );
                # no FCGI_END_REQUEST
                my $out = "Content-Length: 1000\r\n\r\n" . "x" x 512;
                print $fs pack( "CCnnx2", 1, 6, 1, length($out) ), $out;
                close($fs)
                    or die ref($self), " fcgi response failed: $!";
            }
        },
        loggrep => {
            qr/^FCGI STDIN: 0$/ => 1,
        },
    },
);

1;
