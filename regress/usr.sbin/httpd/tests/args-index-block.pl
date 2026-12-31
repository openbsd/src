# test directory index in a location with block

use strict;
use warnings;

our %args = (
    client => {
        func => sub {
            my $self = shift;
            alarm(20);
            print "GET / HTTP/1.1\r\nHost: foo.bar\r\n",
                "Connection: close\r\n\r\n";
            IO::Handle::flush( \*STDOUT );
            while (<STDIN>) {
                s/\r?\n//;
                print STDERR "<<< ", substr( $_, 0, 70 ), "\n";
            }
        },
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.\d 403/ => 1,
            qr/^<<< HTTP\/1\.\d /    => 1,
        },
    },
    httpd => {
        fastcgi => undef,
        http    => [
            'directory index "512"',
            'location "/512" {',
            'block return 403',
            '}',
        ],
    },
);

1;
