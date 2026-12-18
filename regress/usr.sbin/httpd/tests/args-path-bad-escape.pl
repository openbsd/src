# test that an invalid percent-encoding in the path is rejected

use strict;
use warnings;

our %args = (
    client => {
        path    => "%zz",
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 400 Bad Request$/ => 1,
        },
    },
    httpd => {
        loggrep => {
            qr/bad request \(400 Bad Request\)/ => 1,
        },
    },
);

1;
