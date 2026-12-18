# test that a method not allowed on a file gets 405 with Allow header

use strict;
use warnings;

our %args = (
    client => {
        method  => "DELETE",
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 405 Method Not Allowed$/ => 1,
            qr/^<<< Allow: GET, HEAD$/                  => 1,
        },
    },
    httpd => {
        loggrep => {
            qr/\(405 Method Not Allowed\)/ => 1,
        },
    },
);

1;
