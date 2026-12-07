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
  uint32_t irq_status;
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

  if (ioctl(fd, EDU_IOCTL_TRIGGER_IRQ) < 0) {
    perror("ioctl(EDU_IOCTL_TRIGGER_IRQ)");
    close(fd);
    return 1;
  }

  if (ioctl(fd, EDU_IOCTL_GET_IRQ_STATUS, &irq_status) < 0) {
    perror("ioctl(EDU_IOCTL_GET_IRQ_STATUS)");
    close(fd);
    return 1;
  }

  printf("EDU IRQ status: %08x\n", irq_status);

  close(fd);

  return 0;
}
