use strict;
use Test::More;
use File::Path qw(make_path remove_tree);
use File::Spec::Functions;

my $tmp_base = catdir(
    curdir(),
    sprintf( 'test-%x-%x-%x', time, $$, rand(99999) ),
);

# far longer than PATH_MAX, in many short components
my $long = join '/', $tmp_base, ('a') x 3000;
$! = 0;
-d $long;
plan skip_all => 'over-long paths do not fail with ENAMETOOLONG here'
    unless $!{ENAMETOOLONG};
plan tests => 5;

make_path($tmp_base);
make_path( $long, { error => \my $err } );
is( scalar @{$err}, 1, 'one error for an over-long path' );
ok( !-e catdir( $tmp_base, 'a' ), 'nothing created for an over-long path' );
undef $err;

remove_tree($tmp_base);

{
    # Modification of one-liner provided by submitter

    my $tmp_base = catdir(
        curdir(),
        sprintf( 'test-%x-%x-%x', time, $$, rand(99999) ),
    );

    make_path($tmp_base);
    my $long = join '/', $tmp_base, ('a') x 32000;
    make_path( $long, { error => \my $err } );
    is( scalar @{$err}, 1, 'one error for an over-long path' );
    ok( !-e catdir( $tmp_base, 'a' ), 'nothing created for an over-long path' );
    SKIP: {
        skip "Not Linux", 1 unless $^O eq 'linux';
        my ($hwm) = `grep VmHWM /proc/$$/status 2>/dev/null` =~ /(\d+)/;
        my $msg = sprintf "%s peak RSS %d MiB, %.0f s CPU\n", $@
            ? "croaked,"
            : "ok,", $hwm/1024, (times)[0];
        like( $msg,
            qr/^ok,\speak\sRSS/,
            "peak RSS ok"
        );
    }

    undef $err;
    remove_tree($tmp_base);
}
