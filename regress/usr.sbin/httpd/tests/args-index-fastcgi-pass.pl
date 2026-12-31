# test FastCGI directory index with authenticate, password

use strict;
use warnings;

# password "pass" for user "user", inside of the chroot
mkdir "htdocs";
open( my $fh, '>', "htdocs/htpasswd" ) or die "open htpasswd failed: $!";
print $fh "user:", crypt( "pass", '$2b$04$abcdefghijklmnopqrstuu' ), "\n";
close($fh) or die "close htpasswd failed: $!";
chmod( 0644, "htdocs/htpasswd" );

our %args = (
    client => {
        func => sub {
            my $self = shift;
            alarm(20);
            print "GET / HTTP/1.1\r\nHost: foo.bar\r\n",
                "Authorization: Basic dXNlcjpwYXNz\r\n",
                "Connection: close\r\n\r\n";
            IO::Handle::flush( \*STDOUT );
            while (<STDIN>) {
                s/\r?\n//;
                print STDERR "<<< ", substr( $_, 0, 70 ), "\n";
            }
        },
        nocheck => 1,
        loggrep => {
            qr/^<<< HTTP\/1\.\d 200/ => 1,
            qr/^<<< HTTP\/1\.\d /    => 1,
        },
    },
    httpd => {
        fastcgi => undef,
        http    => [
            'directory index "512"',
            'location "/512" {',
            'authenticate "test" with "/htpasswd"',
            'fastcgi socket tcp $connectaddr $connectport',
            '}',
        ],
    },
    fastcgi => {
        loggrep => {
            qr/^FCGI STDIN: 0$/ => 1,
        },
    },
);

1;
