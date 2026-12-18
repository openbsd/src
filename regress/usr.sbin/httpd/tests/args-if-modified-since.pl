# test that a file not modified since the given time gets 304 without body

use strict;
use warnings;
use POSIX;

# now, the file was created before the test
my $since = POSIX::strftime( "%a, %d %b %Y %H:%M:%S GMT", gmtime( time() ) );

our %args = (
    client => {
        header => {
            "If-Modified-Since" => $since,
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 304 Not Modified$/ => 1,
            qr/^<<< Last-Modified: /              => 1,
            qr/^<<< Content-Length: /             => 0,
        },
    },
);

1;
