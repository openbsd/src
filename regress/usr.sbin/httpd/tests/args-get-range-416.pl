# test that a range beyond the end of the file is not satisfiable

use strict;
use warnings;

our %args = (
    client => {
        path   => "512",
        header => {
            "Range" => "bytes=600-700",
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
