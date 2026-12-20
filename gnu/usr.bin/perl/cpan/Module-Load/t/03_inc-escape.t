### Module::Load must only load module names from @INC ###
use strict;
use warnings;

BEGIN {
    if( $ENV{PERL_CORE} ) {
        chdir '../lib/Module/Load' if -d '../lib/Module/Load';
        unshift @INC, '../../..';
    }
}

BEGIN { chdir 't' if -d 't' }

use lib qw[../lib to_load];
use Module::Load;
use File::Spec;
use File::Temp qw[tempdir];
use Test::More 'no_plan';

my $want = Module::Load::_to_file( 'Must::Be::Loaded', 1 );

### any number of leading separators is dropped, a leading 0 is kept
for my $mod ( '::Must::Be::Loaded',     '::::Must::Be::Loaded',
              '::::::Must::Be::Loaded', "''Must'Be'Loaded",
              "::'Must::Be::Loaded" ) {
    is( Module::Load::_to_file( $mod, 1 ), $want, "'$mod' is '$want'" );
}
like( Module::Load::_to_file( '0::::Must::Be::Loaded', 1 ), qr/^0/,
                                "'0::::Must::Be::Loaded' keeps the 0" );

eval { load '::::Must::Be::Loaded' };
is( $@, '',                     "Loading '::::Must::Be::Loaded'" );
ok( defined $INC{$want},        "  '$want' found in \%INC" );

### a file that is not in @INC must not be run
SKIP: {
    my $dir  = tempdir( CLEANUP => 1 );
    my @dirs = File::Spec->splitdir( $dir );
    my $mod  = join '::', '', @dirs, 'Escaped';

    skip "the temporary directory is not made of word characters only", 2
        if $^O eq 'MSWin32' or $^O eq 'VMS'
        or $dirs[0] ne '' or grep { /\W/ } @dirs;

    open my $fh, '>', File::Spec->catfile( $dir, 'Escaped.pm' ) or die $!;
    print $fh "\$main::ESCAPED++;\n1;\n";
    close $fh;

    $main::ESCAPED = 0;
    eval { load $mod };
    like( $@, qr/^Can't locate /, "'$mod' is not found" );
    is( $main::ESCAPED, 0,      "  and the file outside \@INC did not run" );
}
