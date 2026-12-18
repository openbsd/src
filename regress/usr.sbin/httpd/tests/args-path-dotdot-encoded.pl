# test that encoded dot-dot in the path does not escape the document root

use strict;
use warnings;

our %args = (
    client => {
        path => "%2e%2e/%2E%2E/512",
    },
    len => 512,
    md5 => path_md5("512")
);

1;
