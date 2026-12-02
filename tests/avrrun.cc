// rivr - runs a freestanding AVR program under qemu-system-avr: USART0 is
// stdout, the runtime's exit writes the exit code to USART1, whose first
// byte ends qemu and is this program's exit status (124 on a timeout)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cstdio>
#include <cstdlib>
#include <string>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

int main(int argc, char** argv) {
  int secs = 60, a = 1;
  if (argc > 3 && std::string(argv[1]) == "-t") {
    secs = atoi(argv[2]);
    a = 3;
  }
  if (a + 1 != argc) {
    fprintf(stderr, "usage: avrrun [-t seconds] prog.elf\n");
    return 2;
  }
  const char* qemu = getenv("QEMU_AVR") ? getenv("QEMU_AVR") : "qemu-system-avr";
  int p[2];
  if (pipe(p)) {
    perror("pipe");
    return 2;
  }
  pid_t pid = fork();
  if (pid < 0) {
    perror("fork");
    return 2;
  }
  if (!pid) {
    close(p[0]);
    int null = open("/dev/null", O_RDONLY);
    if (null < 0 || dup2(null, 0) < 0 || (p[1] != 3 && dup2(p[1], 3) < 0))
      _exit(2);
    execlp(qemu, qemu, "-machine", "mega2560", "-bios", argv[a], "-display", "none", "-monitor", "none",
           "-serial", "stdio", "-serial", "file:/dev/fd/3", (char*)nullptr);
    perror(qemu);
    _exit(2);
  }
  close(p[1]);
  pollfd pf{p[0], POLLIN, 0};
  int r = poll(&pf, 1, secs * 1000), code = 124;
  unsigned char c;
  if (r > 0 && read(p[0], &c, 1) == 1)
    code = c;
  else if (r > 0)
    code = 125;
  else
    fprintf(stderr, "avrrun: no exit after %d s\n", secs);
  kill(pid, SIGKILL);
  int st;
  waitpid(pid, &st, 0);
  if (code == 125)
    fprintf(stderr, "avrrun: qemu ended without an exit code\n");
  return code;
}
