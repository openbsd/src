# test that captures of server match are expanded in block return

use strict;
use warnings;

our %args = (
    client => {
        header => {
            "Host" => "foo.regress.local",
        },
        httpnok => 1,
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.0 302 Found$/                      => 1,
            qr/^<<< Location: http:\/\/example\.org\/foo\/512$/ => 1,
        },
    },
    httpd => {

        # the first server is the default, it blocks every request
        http => [
            'listen on $listenaddr port $listenport',
            'block return 403',
            '}',
            'server match "^(%w+)%.regress%.local$" {',
            'listen on $listenaddr port $listenport',
            'block return 302 "http://example.org/%1$REQUEST_URI"',
        ],
    },
);

1;
