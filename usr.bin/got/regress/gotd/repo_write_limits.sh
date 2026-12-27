#!/bin/sh
#
# Copyright (c) 2026 Robert Nagy <robert@openbsd.org>
#
# Permission to use, copy, modify, and distribute this software for any
# purpose with or without fee is hereby granted, provided that the above
# copyright notice and this permission notice appear in all copies.
#
# THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
# WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
# MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
# ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
# WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
# ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
# OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.

. ../cmdline/common.sh
. ./common.sh

# Random data does not compress, which keeps pack file sizes predictable.
make_random_file() {
	local path="$1"
	local kbytes="$2"

	dd if=/dev/random of="$path" bs=1024 count="$kbytes" status=none
}

# Verify that the server's main branch still points at the given commit.
check_server_main() {
	local testroot="$1"
	local commit_id="$2"

	got clone -l ${GOTD_TEST_REPO_URL} | grep main > $testroot/stdout
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got clone -l failed unexpectedly" >&2
		return 1
	fi

	echo "HEAD: refs/heads/main" > $testroot/stdout.expected
	echo "refs/heads/main: $commit_id" >> $testroot/stdout.expected
	cmp -s $testroot/stdout.expected $testroot/stdout
	ret=$?
	if [ $ret -ne 0 ]; then
		diff -u $testroot/stdout.expected $testroot/stdout
		return 1
	fi

	return 0
}

test_send_blob_too_large() {
	local testroot=`test_init send_blob_too_large 1`

	got clone -a -q ${GOTD_TEST_REPO_URL} $testroot/repo-clone
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got clone failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi
	local old_commit_id=`git_show_head $testroot/repo-clone`

	got checkout -q $testroot/repo-clone $testroot/wt >/dev/null
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got checkout failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	# 128K exceeds the 64K blob size limit
	make_random_file $testroot/wt/large 128
	(cd $testroot/wt && got add large >/dev/null)
	(cd $testroot/wt && got commit -m 'add large file' >/dev/null)
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got commit failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	got send -q -r $testroot/repo-clone 2> $testroot/stderr
	ret=$?
	if [ $ret -eq 0 ]; then
		echo "got send succeeded unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	if ! egrep -q '(gotsh|got-send-pack): blob object [0-9a-f]+ exceeds size limit of 65536 bytes' \
		$testroot/stderr; then
		echo -n "error message unexpected or missing: " >&2
		cat $testroot/stderr >&2
		test_done "$testroot" 1
		return 1
	fi

	check_server_main $testroot $old_commit_id
	ret=$?
	test_done "$testroot" $ret
}

test_send_blob_too_large_delta() {
	local testroot=`test_init send_blob_too_large_delta 1`

	got clone -a -q ${GOTD_TEST_REPO_URL} $testroot/repo-clone
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got clone failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi
	local old_commit_id=`git_show_head $testroot/repo-clone`

	got checkout -q $testroot/repo-clone $testroot/wt >/dev/null
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got checkout failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	# Add a file which is below the limit in one commit, then grow it
	# beyond the limit in a second commit. Both versions are sent in
	# the same pack file, where one will be stored as a delta of the other.
	make_random_file $testroot/wt/growing 100
	(cd $testroot/wt && got add growing >/dev/null)
	(cd $testroot/wt && got commit -m 'add growing file' >/dev/null)
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got commit failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	make_random_file $testroot/more 48
	cat $testroot/more >> $testroot/wt/growing
	(cd $testroot/wt && got commit -m 'grow file' >/dev/null)
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got commit failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	got send -q -r $testroot/repo-clone 2> $testroot/stderr
	ret=$?
	if [ $ret -eq 0 ]; then
		echo "got send succeeded unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	if ! egrep -q '(gotsh|got-send-pack): blob object [0-9a-f]+ exceeds size limit of 65536 bytes' \
		$testroot/stderr; then
		echo -n "error message unexpected or missing: " >&2
		cat $testroot/stderr >&2
		test_done "$testroot" 1
		return 1
	fi

	check_server_main $testroot $old_commit_id
	ret=$?
	test_done "$testroot" $ret
}

test_send_tree_too_large() {
	local testroot=`test_init send_tree_too_large 1`

	got clone -a -q ${GOTD_TEST_REPO_URL} $testroot/repo-clone
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got clone failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi
	local old_commit_id=`git_show_head $testroot/repo-clone`

	got checkout -q $testroot/repo-clone $testroot/wt >/dev/null
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got checkout failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	for i in `seq 50`; do
		longfilename=`perl -e "print \"a$i\"x50"`
		touch $testroot/wt/$longfilename
		
	done
	(cd $testroot/wt && got add -R * >/dev/null)
	(cd $testroot/wt && got commit -m 'add large tree' >/dev/null)
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got commit failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	got send -q -r $testroot/repo-clone 2> $testroot/stderr
	ret=$?
	if [ $ret -eq 0 ]; then
		echo "got send succeeded unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	if ! egrep -q '(gotsh|got-send-pack): tree object [0-9a-f]+ exceeds size limit of 8192 bytes' \
		$testroot/stderr; then
		echo -n "error message unexpected or missing: " >&2
		cat $testroot/stderr >&2
		test_done "$testroot" 1
		return 1
	fi

	check_server_main $testroot $old_commit_id
	ret=$?
	test_done "$testroot" $ret
}

test_send_commit_too_large() {
	local testroot=`test_init send_commit_too_large 1`

	got clone -a -q ${GOTD_TEST_REPO_URL} $testroot/repo-clone
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got clone failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi
	local old_commit_id=`git_show_head $testroot/repo-clone`

	got checkout -q $testroot/repo-clone $testroot/wt >/dev/null
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got checkout failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	make_random_file $testroot/large-bin 16
	hexdump $testroot/large-bin > $testroot/large-message
	echo "new" > $testroot/wt/new
	(cd $testroot/wt && got add new >/dev/null)
	(cd $testroot/wt && got commit -N -F $testroot/large-message >/dev/null)
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got commit failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	got send -q -r $testroot/repo-clone 2> $testroot/stderr
	ret=$?
	if [ $ret -eq 0 ]; then
		echo "got send succeeded unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	if ! egrep -q '(gotsh|got-send-pack): commit object [0-9a-f]+ exceeds size limit of 16384 bytes' \
		$testroot/stderr; then
		echo -n "error message unexpected or missing: " >&2
		cat $testroot/stderr >&2
		test_done "$testroot" 1
		return 1
	fi

	check_server_main $testroot $old_commit_id
	ret=$?
	test_done "$testroot" $ret
}

test_send_object_too_large() {
	local testroot=`test_init send_object_too_large 1`

	got clone -a -q ${GOTD_TEST_REPO_URL} $testroot/repo-clone
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got clone failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi
	local old_commit_id=`git_show_head $testroot/repo-clone`

	got checkout -q $testroot/repo-clone $testroot/wt >/dev/null
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got checkout failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	echo "new" > $testroot/wt/new
	(cd $testroot/wt && got add new >/dev/null)
	(cd $testroot/wt && got commit -m "new file" >/dev/null)

	cat > $testroot/editor.sh <<EOF
#!/bin/sh
perl -e 'print "a"x1048' > "\$1"
EOF
	chmod +x $testroot/editor.sh

	# Tag objects are covered by the generic objectsize limit in this test.
	env EDITOR="$testroot/editor.sh" got tag \
		-r $testroot/repo-clone 1.0 >/dev/null
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got tag failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	got send -q -r $testroot/repo-clone -t 1.0 2> $testroot/stderr
	ret=$?
	if [ $ret -eq 0 ]; then
		echo "got send succeeded unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	if ! egrep -q '(gotsh|got-send-pack): object [0-9a-f]+ exceeds size limit of 1024 bytes' \
		$testroot/stderr; then
		echo -n "error message unexpected or missing: " >&2
		cat $testroot/stderr >&2
		test_done "$testroot" 1
		return 1
	fi

	check_server_main $testroot $old_commit_id
	ret=$?
	test_done "$testroot" $ret
}

test_send_within_limit() {
	local testroot=`test_init send_within_limit 1`

	got clone -a -q ${GOTD_TEST_REPO_URL} $testroot/repo-clone
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got clone failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	got checkout -q $testroot/repo-clone $testroot/wt >/dev/null
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got checkout failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi

	make_random_file $testroot/wt/small 48
	(cd $testroot/wt && got add small >/dev/null)
	echo "modified alpha" > $testroot/wt/alpha
	(cd $testroot/wt && got commit -m 'add small file' >/dev/null)
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got commit failed unexpectedly" >&2
		test_done "$testroot" 1
		return 1
	fi
	local commit_id=`git_show_head $testroot/repo-clone`

	got send -q -r $testroot/repo-clone 2> $testroot/stderr
	ret=$?
	if [ $ret -ne 0 ]; then
		echo "got send failed unexpectedly" >&2
		cat $testroot/stderr >&2
		test_done "$testroot" 1
		return 1
	fi

	check_server_main $testroot $commit_id
	ret=$?
	test_done "$testroot" $ret
}

test_parseargs "$@"
run_test test_send_blob_too_large
run_test test_send_blob_too_large_delta
run_test test_send_tree_too_large
run_test test_send_commit_too_large
run_test test_send_object_too_large
run_test test_send_within_limit
