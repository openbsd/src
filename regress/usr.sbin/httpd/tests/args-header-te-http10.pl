# test that Transfer-Encoding in a HTTP/1.0 request is rejected

use strict;
use warnings;

our %args = (
    client => {
        header => {
            "Transfer-Encoding" => "chunked",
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
