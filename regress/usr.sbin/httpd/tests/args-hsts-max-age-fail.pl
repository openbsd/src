# test hsts with invalid max-age is rejected

use strict;
use warnings;

our %args = (
    client => {
        noclient => 1,
    },
    httpd => {
        http   => [ "hsts max-age -1", ],
        dryrun => qr/invalid number of seconds: -1/,
    },
    nocheck => 1,
);

1;
