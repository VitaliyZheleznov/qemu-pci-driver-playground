#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <stdint.h>
#include <errno.h>

#include "edu_ioctl.h"

int main(void)
{
  uint32_t version;
  uint32_t val = 0x12345678;
  int fd = open("/dev/edu0", O_RDWR);

  if (fd < 0) {
    perror("open");
    return 1;
  }

  printf("EDU device opened successfully\n");

  if (ioctl(fd, EDU_IOCTL_GET_VERSION, &version) < 0) {
    perror("ioctl(EDU_IOCTL_GET_VERSION)");
    close(fd);
    return 1;
  }

  printf("EDU version = %08x\n", version);

  if (ioctl(fd, EDU_IOCTL_SET_LIVENESS, &val) < 0) {
    perror("ioctl(EDU_IOCTL_SET_LIVENESS)");
    close(fd);
    return 1;
  }

  printf("Write liveness = %08x\n", val);

  if (ioctl(fd, EDU_IOCTL_GET_LIVENESS, &val) < 0) {
    perror("ioctl(EDU_IOCTL_GET_LIVENESS)");
    close(fd);
    return 1;
  }

  printf("Read liveness = %08x\n", val);

  if (val != ~((uint32_t)0x12345678)) {
    fprintf(stderr, "Liveness test FAILED\n");
    close(fd);
    return 1;
  }

  close(fd);

  return 0;
}
