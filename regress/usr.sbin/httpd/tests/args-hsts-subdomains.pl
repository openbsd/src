# test hsts with subdomains

use strict;
use warnings;

our %args = (
    client => {
        tls     => 1,
        loggrep => {
qr/^<<< Strict-Transport-Security: max-age=31536000; includeSubDomains$/
              => 1,
        },
    },
    httpd => {
        listentls => 1,
        http      => [ "hsts subdomains", ],
    },
    len => 512,
    md5 => path_md5("512")
);

1;
