# test that block return expands macros into the Location header

use strict;
use warnings;

our %args = (
    client => {
        path    => "redirect?foo=bar",
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 302 Found$/                            => 1,
            qr/^<<< Location: https:\/\/foo\.bar\/redirect\?foo=bar$/ => 1,
        },
    },
    httpd => {
        http => [
            'location "/redirect" {',
            '	block return 302 "https://$HTTP_HOST$REQUEST_URI"', '}',
        ],
    },
);

1;
