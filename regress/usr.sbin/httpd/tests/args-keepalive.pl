# test multiple requests over one persistent HTTP/1.1 connection

use strict;
use warnings;

my $len     = 512;
my @lengths = ( $len, $len, $len );
our %args = (
    client => {
        path      => "$len",
        http_vers => ["1.1"],
        lengths   => \@lengths,
        loggrep   => {
            qr/^connect sock: /              => 1,
            qr/^<<< HTTP\/1\.1 200 OK$/      => 3,
            qr/^<<< Connection: keep-alive$/ => 3,
        },
    },
    md5     => [ ( path_md5("$len") ) x @lengths ],
    lengths => \@lengths,
);

1;
