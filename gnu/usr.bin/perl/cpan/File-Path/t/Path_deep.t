use strict;
use Cwd;
use Test::More tests => 4;
use lib './t';
use FilePathTest qw(_run_for_verbose _verbose_expected);
use File::Path qw(make_path remove_tree);
use File::Spec::Functions;

my $tmp_base = catdir(
    curdir(),
    sprintf( 'test-%x-%x-%x', time, $$, rand(99999) ),
);

# messages below a root still name the whole path from that root: a file
# three levels down, a file beside that subtree, and a second root
my @file = (
    catfile( $tmp_base, qw(one a b c f) ),
    catfile( $tmp_base, qw(one z) ),
    catfile( $tmp_base, qw(two y) ),
);
make_path( catdir( $tmp_base, qw(one a b c) ), catdir( $tmp_base, 'two' ) );
for my $file (@file) {
    open my $fh, '>', $file or die "$file: $!";
    close $fh;
}

my $out = _run_for_verbose(
    sub {
        remove_tree( catdir( $tmp_base, 'one' ), catdir( $tmp_base, 'two' ),
            { verbose => 1 } );
    }
);
for my $file (@file) {
    like( $out, qr/^\Q@{[ _verbose_expected('unlink', $file) ]}\E/m,
        "verbose unlink names $file from its root" );
}
ok( !-e catdir( $tmp_base, 'one' ) && !-e catdir( $tmp_base, 'two' ),
    'trees removed' );

remove_tree($tmp_base);

