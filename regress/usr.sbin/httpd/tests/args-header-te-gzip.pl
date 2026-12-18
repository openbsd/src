# test that a transfer coding other than chunked is not implemented

use strict;
use warnings;

our %args = (
    client => {
        header => {
            "Transfer-Encoding" => "gzip, chunked",
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 501 Not Implemented$/ => 1,
        },
    },
    httpd => {
        loggrep => {
            qr/transfer coding not implemented \(501 Not Implemented\)/ => 1,
        },
    },
);

1;
