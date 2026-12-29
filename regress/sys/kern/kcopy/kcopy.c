#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int kcopy(const void *, void *, size_t);

static unsigned char src_buffer[256] __attribute__((aligned(64)));
static unsigned char dst_buffer[256] __attribute__((aligned(64)));

static int
check_one(int src_offset, int dst_offset, size_t length)
{
	const unsigned char *source = src_buffer + 16 + src_offset;
	unsigned char *dest = dst_buffer + 16 + dst_offset;
	size_t index;
	int error;

	for (index = 0; index < sizeof(src_buffer); index++)
		src_buffer[index] = (unsigned char)(index * 37 + 11);
	memset(dst_buffer, 0xaa, sizeof(dst_buffer));

	error = kcopy(source, dest, length);
	if (error != 0) {
		printf("kcopy failed src+%d dst+%d len %zu: %d\n",
		    src_offset, dst_offset, length, error);
		return 1;
	}

	for (index = 0; index < length; index++) {
		if (dest[index] != source[index]) {
			printf("mismatch src+%d dst+%d len %zu at %zu\n",
			    src_offset, dst_offset, length, index);
			return 1;
		}
	}
	for (index = 1; index <= 16; index++) {
		if (dest[-(int)index] != 0xaa ||
		    dest[length + index - 1] != 0xaa) {
			printf("overcopy src+%d dst+%d len %zu at guard %zu\n",
			    src_offset, dst_offset, length, index);
			return 1;
		}
	}
	return 0;
}

static int
check_correctness(void)
{
	size_t length;
	int failures = 0;
	int dst_offset, src_offset;

	for (src_offset = 0; src_offset < 8; src_offset++) {
		for (dst_offset = 0; dst_offset < 8; dst_offset++) {
			for (length = 0; length <= 64; length++) {
				failures += check_one(src_offset, dst_offset,
				    length);
			}
		}
	}
	return failures;
}

struct atomic_test {
	size_t width;
	unsigned long iterations;
	volatile uint64_t src __attribute__((aligned(64)));
	volatile uint64_t dst __attribute__((aligned(64)));
	volatile unsigned char dummy;
	volatile int start;
	volatile int stop;
	volatile unsigned long torn;
	volatile uint64_t sample;
};

static void *
writer_thread(void *argument)
{
	struct atomic_test *test = argument;
	unsigned long index;

	while (!test->start)
		continue;

	if (test->width == 4) {
		for (index = 0; index < test->iterations; index++) {
			uint32_t value = (index & 1) ? 0xffffffffu : 0u;
			*(volatile uint32_t *)&test->src = value;
			kcopy((const void *)&test->src, (void *)&test->dst, 4);
		}
	} else {
		for (index = 0; index < test->iterations; index++) {
			uint64_t value = (index & 1) ?
			    0xffffffffffffffffULL : 0ULL;
			test->src = value;
			kcopy((const void *)&test->src, (void *)&test->dst, 8);
		}
	}

	test->stop = 1;
	return NULL;
}

static void *
reader_thread(void *argument)
{
	struct atomic_test *test = argument;

	while (!test->start)
		continue;

	if (test->width == 4) {
		while (!test->stop) {
			uint32_t value = *(volatile uint32_t *)&test->dst;
			test->dummy = (unsigned char)value;
			if (value != 0 && value != 0xffffffffu) {
				test->torn++;
				test->sample = value;
			}
		}
	} else {
		while (!test->stop) {
			uint64_t value = test->dst;
			test->dummy = (unsigned char)value;
			if (value != 0 && value != 0xffffffffffffffffULL) {
				test->torn++;
				test->sample = value;
			}
		}
	}
	return NULL;
}

static unsigned long
run_atomic_test(size_t width, unsigned long iterations)
{
	struct atomic_test test;
	pthread_t reader, writer;

	memset(&test, 0, sizeof(test));
	test.width = width;
	test.iterations = iterations;
	test.src = 0;
	test.dst = 0;

	pthread_create(&reader, NULL, reader_thread, &test);
	pthread_create(&writer, NULL, writer_thread, &test);
	test.start = 1;
	pthread_join(writer, NULL);
	pthread_join(reader, NULL);

	printf("  %zu-byte: torn=%lu sample=0x%llx\n", width, test.torn,
	    (unsigned long long)test.sample);
	return test.torn;
}

int
main(int argc, char **argv)
{
	unsigned long iterations = 10000000;
	unsigned long torn, torn4, torn8;
	int failures;

	if (argc > 1)
		iterations = strtoul(argv[1], NULL, 0);

	printf("online cpus: %ld, iterations: %lu\n",
	    sysconf(_SC_NPROCESSORS_ONLN), iterations);

	failures = check_correctness();
	printf("correctness failures: %d\n", failures);

	printf("atomicity test:\n");
	torn4 = run_atomic_test(4, iterations);
	torn8 = 0;
	if (sizeof(void *) >= 8)
		torn8 = run_atomic_test(8, iterations);
	torn = torn4 + torn8;

	printf("torn copies: %lu (%s)\n", torn, torn ? "FAIL" : "PASS");

	return failures != 0 || torn != 0;
}
