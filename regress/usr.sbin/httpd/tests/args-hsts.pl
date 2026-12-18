# test hsts with default max-age

use strict;
use warnings;

our %args = (
    client => {
        tls     => 1,
        loggrep => {
            qr/^<<< Strict-Transport-Security: max-age=31536000$/ => 1,
        },
    },
    httpd => {
        listentls => 1,
        http      => [ "hsts", ],
    },
    len => 512,
    md5 => path_md5("512")
);

1;
