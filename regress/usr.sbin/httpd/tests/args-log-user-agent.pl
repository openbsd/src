use strict;
use warnings;

our %args = (
    client => {
        header => {
            "User-Agent" => "regress\tGET / HTTP/1.0"
        }
    },
    httpd => {
        loggrep => {
            qr/\"regress\\tGET \/ HTTP\/1\.0\"/ => 1,
        },
    },
);

1;
