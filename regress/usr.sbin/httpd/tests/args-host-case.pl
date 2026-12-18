# test that the Host header matches the server name case-insensitively

use strict;
use warnings;

our %args = (
    client => {
        header => {
            "Host" => "CASE.Regress.LOCAL",
        },
    },
    httpd => {

        # the first server is the default, it blocks every request
        http => [
            'listen on $listenaddr port $listenport',
            'block return 403',
            '}',
            'server "case.regress.local" {',
            'listen on $listenaddr port $listenport',
        ],
    },
    len => 512,
    md5 => path_md5("512")
);

1;
