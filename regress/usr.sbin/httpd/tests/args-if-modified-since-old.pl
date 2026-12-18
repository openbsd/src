# test that a file modified since the given time is sent

use strict;
use warnings;

our %args = (
    client => {
        header => {
            "If-Modified-Since" => "Thu, 01 Jan 1970 00:00:01 GMT",
        },
    },
    len => 512,
    md5 => path_md5("512")
);

1;
