# test that a horizontal tab in a header value is accepted

use strict;
use warnings;

our %args = (
    client => {
        header => {
            "X-Regress" => "foo\tbar",
        },
    },
    httpd => {
        loggrep => {
            qr/malformed/ => 0,
        },
    },
    len => 512,
    md5 => path_md5("512")
);

1;
