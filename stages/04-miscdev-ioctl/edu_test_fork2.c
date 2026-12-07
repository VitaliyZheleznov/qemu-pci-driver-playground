#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <stdint.h>
#include <errno.h>
#include <sys/wait.h>
#include <stdlib.h>
#include <time.h>

#include "edu_ioctl.h"

int main(void)
{
  int failure_fd[2];
  if (pipe(failure_fd) == -1) {
    perror("pipe");
    return EXIT_FAILURE;
  }
  struct timespec remaining, request = {0, 1000};
  pid_t pid = fork();

  if (pid < 0) {
    perror("fork");
    return EXIT_FAILURE;
  }

  uint32_t version;
  uint32_t val = 0x12345678;
  uint32_t res_val;
  uint32_t failure = 0;
  if (pid == 0) {
    val = 0xAAAAAAAA;
  }
  int fd = open("/dev/edu0", O_RDWR);

  if (fd < 0) {
    perror("open");
    return EXIT_FAILURE;
  }

  printf("EDU device opened successfully\n");

  if (ioctl(fd, EDU_IOCTL_GET_VERSION, &version) < 0) {
    perror("ioctl(EDU_IOCTL_GET_VERSION)");
    close(fd);
    return EXIT_FAILURE;
  }

  printf("EDU version = %08x\n", version);

  for (int i = 0; i < 1000; i++) {
    if (ioctl(fd, EDU_IOCTL_SET_LIVENESS, &val) < 0) {
      perror("ioctl(EDU_IOCTL_SET_LIVENESS)");
      continue;
    }

    nanosleep(&request, &remaining);

    if (ioctl(fd, EDU_IOCTL_GET_LIVENESS, &res_val) < 0) {
      perror("ioctl(EDU_IOCTL_GET_LIVENESS)");
      continue;
    }

    if (val != ~res_val) {
      ++failure;
    }
  }

  if (pid == 0) {
    close(fd);
    close(failure_fd[0]);
    if (write(failure_fd[1], &failure, sizeof(failure)) == -1)
      perror("pipe write failed.");
    close(failure_fd[1]);
    _exit(0);
  }
  
  close(fd);
  close(failure_fd[1]);
  uint32_t failure2 = 0;
  ssize_t n = read(failure_fd[0], &failure2, sizeof(failure2));
  if (n != sizeof(failure2)) {
    fprintf(stderr, "failed to read child result from pipe (got %zd bytes)\n", n);
  }
  close(failure_fd[0]);

  if (pid > 0) {
    int status;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) {
      int exit_status = WEXITSTATUS(status);
      printf("Exit status of the child was %d.\n", exit_status);
    }
  }

  printf("Failures: 1 process: %u, 2 process: %u\n", failure, failure2);

  return 0;
}
