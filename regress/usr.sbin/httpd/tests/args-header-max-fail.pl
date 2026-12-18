# test that more than 100 header fields are rejected

use strict;
use warnings;

# the client adds the Host header
my %header = map { sprintf( "X-Regress-%03d", $_ ) => "foo" } ( 1 .. 100 );

our %args = (
    client => {
        header  => \%header,
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 431 Request Header Fields Too Large$/ => 1,
        },
    },
    httpd => {
        loggrep => {
            qr/too many header fields \(431 Request Header Fields Too Large\)/
              => 1,
        },
    },
);

1;
