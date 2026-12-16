use strict;
use Config;
BEGIN {
    use Test::More;
    plan skip_all => 'symlinks not available' unless $Config{d_symlink};
    plan skip_all => 'chmod and chown are applied by name on this platform'
        if $^O eq 'MSWin32'
        or $^O eq 'VMS'
        or $] < 5.008008
        or !$Config{d_fchmod}
        or !$Config{d_fchown};
    plan tests => 4;
}
use File::Spec::Functions;

# Replace the directory make_path has just created with a symlink, as a
# user who can write the parent directory could between mkdir and chmod.

my ( $slot, $victim );
BEGIN {
    *CORE::GLOBAL::mkdir = sub {
        my $ok = CORE::mkdir( $_[0], $_[1] );
        if ( $ok and defined $slot and $_[0] eq $slot ) {
            rmdir $slot and symlink $victim, $slot;
        }
        return $ok;
    };
}

use File::Path qw(make_path remove_tree);

my $tmp_base = catdir(
    curdir(),
    sprintf( 'test-%x-%x-%x', time, $$, rand(99999) ),
);
make_path($tmp_base);

$victim = File::Spec->rel2abs( catfile( $tmp_base, 'victim' ) );
open my $fh, '>', $victim or die "$victim: $!";
close $fh;
chmod 0600, $victim;

my $dir = catdir( $tmp_base, 'plain' );
make_path( $dir, { chmod => 0711 } );
is( sprintf( '%04o', ( stat $dir )[2] & 07777 ), '0711',
    'chmod => applied to a directory created normally' );

$dir = catdir( $tmp_base, 'unreadable' );
make_path( $dir, { mode => 0300, chmod => 0755 } );
is( sprintf( '%04o', ( stat $dir )[2] & 07777 ), '0755',
    'chmod => applied to a directory created without read permission' );

$slot = catdir( $tmp_base, 'slot' );
make_path( $slot, { chmod => 0777, error => \my $err } );
is( sprintf( '%04o', ( stat $victim )[2] & 07777 ), '0600',
    'chmod => not applied through a symlink swapped in after mkdir' );
is( scalar @{$err}, 1, 'the swapped directory is reported' );

remove_tree($tmp_base);
