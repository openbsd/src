# test hsts in error response

use strict;
use warnings;

our %args = (
    client => {
        tls     => 1,
        path    => "nonexistent",
        code    => "404 Not Found",
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 404 Not Found$/                    => 1,
            qr/^<<< Strict-Transport-Security: max-age=31536000$/ => 1,
        },
    },
    httpd => {
        listentls => 1,
        http      => [ "hsts", ],
    },
);

1;
