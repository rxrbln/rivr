// SPDX-License-Identifier: GPL-2.0-only
/*
 * Batch runner init (PID 1, nolibc) for Linux/i860: runs the programs of
 * the input archive on /dev/sda and writes their results back to the disk.
 * The layout is described in disktool.cc.
 * Copyright (C) 2026 René Rebe <rene@exactco.de>
 */

#include <linux/reboot.h>

#define DISK		"/dev/sda"
#define IN_OFF		(8LL << 20)
#define IN_MAGIC	"RIVRI860"
#define REC_MAGIC	0x31534552u	/* "RES1" */
#define END_MAGIC	0x31444e45u	/* "END1" */
#define REC_SIZE	32
#define END_SIZE	16
#define CHUNK		65536
#define F_TIMEOUT	1
#define F_TRUNCATED	2

static int disk;
static unsigned char *buf;
static off_t out_pos, out_end;

static void drain(void)
{
	ioctl(1, 0x5409, 1);	/* TCSBRK: wait until the console sent it */
}

static void fatal(const char *what, long err)
{
	printf("rivr-i860: fatal: %s: %ld\n", what, err);
	drain();
	reboot(LINUX_REBOOT_CMD_HALT);
	for (;;)
		sleep(1000);
}

static unsigned int le32(const unsigned char *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (unsigned int)p[3] << 24;
}

static long long le64(const unsigned char *p)
{
	return le32(p) | (long long)le32(p + 4) << 32;
}

static void put32(unsigned char *p, unsigned int v)
{
	p[0] = v;
	p[1] = v >> 8;
	p[2] = v >> 16;
	p[3] = v >> 24;
}

static void disk_read(void *dst, size_t n, off_t pos)
{
	ssize_t r;

	while (n) {
		r = pread(disk, dst, n, pos);
		if (r <= 0)
			fatal("disk read", r < 0 ? -errno : 0);
		dst = (char *)dst + r;
		pos += r;
		n -= r;
	}
}

static void disk_write(const void *src, size_t n)
{
	ssize_t r;

	while (n) {
		r = pwrite(disk, src, n, out_pos);
		if (r <= 0)
			fatal("disk write", r < 0 ? -errno : 0);
		src = (const char *)src + r;
		out_pos += r;
		n -= r;
	}
}

/* copy len bytes of the archive at pos into a new file */
static void extract(const char *path, off_t pos, unsigned int len)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0755);
	unsigned int n;

	if (fd < 0)
		fatal("create program", -errno);
	for (; len; len -= n, pos += n) {
		n = len < CHUNK ? len : CHUNK;
		disk_read(buf, n, pos);
		if (write(fd, buf, n) != (ssize_t)n)
			fatal("write program", -errno);
	}
	close(fd);
}

/* append up to len bytes of a file to the result stream */
static void append(const char *path, unsigned int len)
{
	int fd = open(path, O_RDONLY);
	ssize_t n;

	if (fd < 0)
		fatal("open output", -errno);
	while (len && (n = read(fd, buf, len < CHUNK ? len : CHUNK)) > 0) {
		disk_write(buf, n);
		len -= n;
	}
	close(fd);
	if (len)
		fatal("output changed", len);
}

static unsigned int file_size(const char *path)
{
	struct stat st;

	return stat(path, &st) ? 0 : st.st_size;
}

static long long now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

static void child(const char *path, const char *name)
{
	char *argv[] = { (char *)name, NULL }, *envp[] = { NULL };
	int fd;

	setpgid(0, 0);
	fd = open("/dev/null", O_RDONLY);
	dup2(fd, 0);
	fd = open("/run/out", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	dup2(fd, 1);
	fd = open("/run/err", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	dup2(fd, 2);
	for (fd = 3; fd < 16; fd++)
		close(fd);
	chdir("/tmp");
	execve(path, argv, envp);
	dprintf(2, "rivr-i860: execve %s: error %d\n", path, errno);
	_exit(127);
}

/* run one program with a time limit: the wait status and the flags */
static int run(const char *path, const char *name, unsigned int limit_ms, unsigned int *flags)
{
	struct pollfd pfd;
	long long end;
	int status = 0, r, pidfd;
	pid_t pid = fork();

	if (pid < 0)
		fatal("fork", -errno);
	if (!pid)
		child(path, name);
	pidfd = __nolibc_syscall2(__NR_pidfd_open, pid, 0);
	if (pidfd < 0)
		fatal("pidfd_open", pidfd);
	end = now_us() + limit_ms * 1000LL;
	for (;;) {
		long long left = (end - now_us() + 999) / 1000;

		pfd.fd = pidfd;
		pfd.events = POLLIN;
		r = left > 0 ? poll(&pfd, 1, left) : 0;
		if (r > 0)
			break;
		if (r == 0) {
			*flags |= F_TIMEOUT;
			kill(-pid, SIGKILL);
			kill(pid, SIGKILL);
			break;
		}
	}
	close(pidfd);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	/* the rest of its process group and orphans re-parented to init */
	kill(-pid, SIGKILL);
	while (waitpid(-1, &r, WNOHANG) > 0)
		;
	return status;
}

int main(void)
{
	unsigned char h[64], rec[REC_SIZE];
	char name[256], path[272];
	unsigned int count, limit_ms, nonce, i, namelen, size, outlen, errlen, flags;
	off_t pos;
	long long t;
	int status;

	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	mount("proc", "/proc", "proc", 0, NULL);
	buf = malloc(CHUNK);
	if (!buf)
		fatal("malloc", -ENOMEM);
	for (i = 0; (disk = open(DISK, O_RDWR | O_CLOEXEC)) < 0; i++) {
		if (i == 10)
			fatal("open " DISK, -errno);
		sleep(1);
	}
	disk_read(h, sizeof(h), IN_OFF);
	if (memcmp(h, IN_MAGIC, 8) || le32(h + 8) != 1)
		fatal("no batch archive", 0);
	count = le32(h + 12);
	limit_ms = le32(h + 16);
	nonce = le32(h + 20);
	out_pos = le64(h + 24);
	out_end = out_pos + le64(h + 32);
	pos = le64(h + 40);
	printf("rivr-i860: start %u\n", count);

	for (i = 0; i < count; i++) {
		disk_read(h, 8, pos);
		namelen = le32(h);
		size = le32(h + 4);
		if (!namelen || namelen >= sizeof(name))
			fatal("bad archive entry", i);
		disk_read(name, namelen, pos + 8);
		name[namelen] = 0;
		pos += 8 + namelen;
		snprintf(path, sizeof(path), "/bin/%s", name);
		extract(path, pos, size);
		pos += size;

		printf("rivr-i860: run %u\n", i);
		flags = 0;
		t = now_us();
		status = run(path, name, limit_ms, &flags);
		t = now_us() - t;
		unlink(path);

		outlen = file_size("/run/out");
		errlen = file_size("/run/err");
		if (out_pos + REC_SIZE + END_SIZE > out_end)
			fatal("result area full", i);
		if (outlen > out_end - out_pos - REC_SIZE - END_SIZE) {
			outlen = out_end - out_pos - REC_SIZE - END_SIZE;
			flags |= F_TRUNCATED;
		}
		if (errlen > out_end - out_pos - REC_SIZE - END_SIZE - outlen) {
			errlen = out_end - out_pos - REC_SIZE - END_SIZE - outlen;
			flags |= F_TRUNCATED;
		}
		put32(rec, REC_MAGIC);
		put32(rec + 4, i);
		put32(rec + 8, status);
		put32(rec + 12, flags);
		put32(rec + 16, t);
		put32(rec + 20, outlen);
		put32(rec + 24, errlen);
		put32(rec + 28, 0);
		disk_write(rec, REC_SIZE);
		append("/run/out", outlen);
		append("/run/err", errlen);
		unlink("/run/out");
		unlink("/run/err");
		/* the results so far survive a later crash */
		if (fsync(disk))
			fatal("fsync", -errno);
	}

	put32(rec, END_MAGIC);
	put32(rec + 4, count);
	put32(rec + 8, nonce);
	put32(rec + 12, 0);
	disk_write(rec, END_SIZE);
	if (fsync(disk))
		fatal("fsync", -errno);
	close(disk);
	printf("rivr-i860: done %08x\n", nonce);
	drain();
	reboot(LINUX_REBOOT_CMD_HALT);
	for (;;)
		sleep(1000);
	return 0;
}
