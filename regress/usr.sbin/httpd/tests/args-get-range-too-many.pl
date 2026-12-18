# test that more than SERVER_MAX_RANGES (4) ranges are not satisfiable

use strict;
use warnings;

our %args = (
    client => {
        path   => "512",
        header => {
            "Range" => "bytes=0-9,10-19,20-29,30-39,40-49",
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 416 Range Not Satisfiable$/ => 1,
            qr/^<<< Content-Range: bytes \*\/512$/         => 1,
        },
    },
    httpd => {
        loggrep => {
            qr/\(416 Range Not Satisfiable\)/ => 1,
        },
    },
);

1;
