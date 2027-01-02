# args-tls-ecdsa.pl -- receive a message over SMTPS with an EC key

use strict;
use warnings;

our %args = (
    client => {
        func    => \&smtp_client,
        ssl     => 1,
        to      => 'test@localhost',
        loggrep => [
            qr/ssl version: TLSv1_[23]/,
            qr/250 .* Message accepted for delivery/,
        ],
    },
    smtpd => {
        listen_opts => 'smtps pki localhost',
        config  => [
            'pki localhost cert "$objdir/server-ec.crt"',
            'pki localhost key "$objdir/server-ec.key"',
            'table vusers { test@localhost = build }',
            'action "local" lmtp "$connectaddr:$connectport" virtual <vusers>',
            'match from local for local action "local"',
        ],
        loggrep => [
            qr/smtp tls ciphers=TLSv1\.[23]:/,
            qr/stat=Delivered/,
        ],
    },
    server => {
        func    => \&lmtp_server,
        loggrep => qr/RCPT: RCPT TO:<build>/,
    },
);

1;
