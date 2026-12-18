# test that 100 header fields are accepted

use strict;
use warnings;

# the client adds the Host header
my %header = map { sprintf( "X-Regress-%03d", $_ ) => "foo" } ( 1 .. 99 );

our %args = (
    client => {
        header => \%header,
    },
    httpd => {
        loggrep => {
            qr/too many header fields/ => 0,
        },
    },
    len => 512,
    md5 => path_md5("512")
);

1;
