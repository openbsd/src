# test that dot-dot in the path does not escape the document root

use strict;
use warnings;

our %args = (
    client => {
        path => "../../512",
    },
    len => 512,
    md5 => path_md5("512")
);

1;
