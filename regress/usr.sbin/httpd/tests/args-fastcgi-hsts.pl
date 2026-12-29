# test hsts in FastCGI response

use strict;
use warnings;

our %args = (
    client => {
        tls     => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.[01] 200 OK$/ => 1,
qr/^<<< Strict-Transport-Security: max-age=600; includeSubDomains; preload$/
              => 1,
        },
    },
    httpd => {
        listentls => 1,
        http      => [ "hsts { max-age 600, subdomains, preload }", ],
    },
    fastcgi => {
        loggrep => {
            qr/^FCGI STDIN: 0$/ => 1,
        },
    },
);

1;
