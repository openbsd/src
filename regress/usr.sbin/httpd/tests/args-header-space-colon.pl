# test that whitespace between field name and colon is rejected

use strict;
use warnings;

our %args = (
    client => {
        header => {
            "X-Regress " => "foo",
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^>>> X-Regress : foo$/            => 1,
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
