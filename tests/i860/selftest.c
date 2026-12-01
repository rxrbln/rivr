// SPDX-License-Identifier: GPL-2.0-only
/*
 * Test program of tests/i860/selftest.sh (nolibc): the behaviour follows
 * the name it runs under.
 * Copyright (C) 2026 René Rebe <rene@exactco.de>
 */

#ifndef PAD
#define PAD 1
#endif

/* initialized data that makes the executable PAD KB larger */
#define K4(x) x, x + 1, x + 2, x + 3
#define K16(x) K4(x), K4(x + 4), K4(x + 8), K4(x + 12)
#define K64(x) K16(x), K16(x + 16), K16(x + 32), K16(x + 48)
#define K256(x) K64(x), K64(x + 64), K64(x + 128), K64(x + 192)
static const unsigned int pad[PAD][256] = { [0 ... PAD - 1] = { K256(1) } };

int main(int argc, char **argv)
{
	const char *n = argc ? argv[0] : "";
	unsigned int sum = 0, i, j;
	char b[256];
	int *volatile bad = (int *)16;

	if (!strcmp(n, "hello")) {
		printf("hello world\n");
	} else if (!strcmp(n, "stderr")) {
		printf("to stdout\n");
		fprintf(stderr, "to stderr\n");
		return 3;
	} else if (!strcmp(n, "segv")) {
		printf("before the fault\n");
		*bad = 1;
	} else if (!strcmp(n, "loop")) {
		for (;;)
			;
	} else if (!strcmp(n, "binary")) {
		for (i = 0; i < 256; i++)
			b[i] = 255 - i;
		write(1, b, 256);
		write(2, b, 3);
	} else if (!strcmp(n, "big")) {
		for (i = 0; i < 4000; i++)
			printf("line %u of the big output\n", i);
	} else if (!strcmp(n, "abort")) {
		kill(getpid(), SIGABRT);
	} else if (!strcmp(n, "orphan")) {
		/* a child that outlives its parent must not stall the batch */
		if (fork() == 0)
			for (;;)
				sleep(1);
		printf("parent exits\n");
	} else if (!strcmp(n, "stdin")) {
		printf("read %d\n", (int)read(0, b, sizeof(b)));
	} else {
		for (i = 0; i < PAD; i++)
			for (j = 0; j < 256; j++)
				sum += pad[i][j];
		printf("%s %u %u\n", n, PAD, sum);
		return atoi(n + 1) & 255;
	}
	return 0;
}
