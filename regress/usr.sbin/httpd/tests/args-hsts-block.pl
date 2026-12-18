# test hsts with all options in a block

use strict;
use warnings;

our %args = (
    client => {
        tls     => 1,
        loggrep => {
qr/^<<< Strict-Transport-Security: max-age=600; includeSubDomains; preload$/
              => 1,
        },
    },
    httpd => {
        listentls => 1,
        http => [ "hsts {", "	max-age 600", "	subdomains", "	preload", "}", ],
    },
    len => 512,
    md5 => path_md5("512")
);

1;
