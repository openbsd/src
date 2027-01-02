# args-tls-require.pl -- tls-require rejects a session without STARTTLS

use strict;
use warnings;

our %args = (
    client => {
        func    => \&smtp_client,
        to      => 'test@localhost',
        loggrep => qr/MAIL FROM rejected: 530 5\.5\.1 .*STARTTLS/,
    },
    smtpd => {
        listen_opts => 'tls-require pki localhost',
        config  => [
            'pki localhost cert "$objdir/server.crt"',
            'pki localhost key "$objdir/server.key"',
            'table vusers { test@localhost = build }',
            'action "local" lmtp "$connectaddr:$connectport" virtual <vusers>',
            'match from local for local action "local"',
        ],
        loggrep => {
            qr/failed-command .*result="530 5\.5\.1/ => 1,
            qr/stat=Delivered/ => 0,
        },
    },
    server => {
        noserver => 1,
    },
);

1;
