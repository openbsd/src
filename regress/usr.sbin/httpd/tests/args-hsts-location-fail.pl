# test hsts inside location is rejected

use strict;
use warnings;

our %args = (
    client => {
        noclient => 1,
    },
    httpd => {
        http   => [ "location \"/512\" { hsts }", ],
        dryrun => qr/hsts inside location/,
    },
    nocheck => 1,
);

1;
