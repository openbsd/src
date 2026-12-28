# test GET request answered by a FastCGI server

use strict;
use warnings;

our %args = (
    client => {
        loggrep => {
            qr/^<<< HTTP\/1\.[01] 200 OK$/      => 1,
            qr/^<<< Content-Type: text\/plain$/ => 1,
        },
    },
    fastcgi => {
        loggrep => {
            qr/^FCGI STDIN: 0$/ => 1,
        },
    },
);

1;
