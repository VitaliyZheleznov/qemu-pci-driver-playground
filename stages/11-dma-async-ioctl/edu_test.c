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

  uint32_t direction = EDU_DMA_HOST_TO_DEVICE;

  if (ioctl(fd, EDU_IOCTL_START_DMA, &direction) < 0) {
    perror("START_DMA");
    close(fd);
    return 1;
  }

  printf("DMA started, doing other work...\n");

  if (ioctl(fd, EDU_IOCTL_WAIT_DMA) < 0) {
    perror("WAIT_DMA");
    close(fd);
    return 1;
  }

  printf("DMA completed\n");

  direction = EDU_DMA_DEVICE_TO_HOST;

  if (ioctl(fd, EDU_IOCTL_START_DMA, &direction) < 0) {
    perror("START_DMA");
    close(fd);
    return 1;
  }

  printf("DMA started, doing other work...\n");

  if (ioctl(fd, EDU_IOCTL_WAIT_DMA) < 0) {
    perror("WAIT_DMA");
    close(fd);
    return 1;
  }

  printf("DMA completed\n");

  close(fd);

  return 0;
}
