# test that hsts is not sent without tls

use strict;
use warnings;

our %args = (
    client => {
        loggrep => {
            qr/Strict-Transport-Security/ => 0,
        },
    },
    httpd => {
        http => [ "hsts", ],
    },
    len => 512,
    md5 => path_md5("512")
);

1;
