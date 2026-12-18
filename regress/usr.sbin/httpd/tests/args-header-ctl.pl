# test that a control character in a header value is rejected

use strict;
use warnings;

our %args = (
    client => {
        header => {
            "X-Regress" => "foo\x01bar",
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 400 Bad Request$/ => 1,
        },
    },
    httpd => {
        loggrep => {
            qr/malformed \(400 Bad Request\)/ => 1,
        },
    },
);

1;
