#include <stdio.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <stdint.h>
#include <errno.h>
#include <sys/epoll.h>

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

  int epfd = epoll_create1(EPOLL_CLOEXEC);
  if (epfd < 0) {
    perror("epoll_create1");
    close(fd);
    return 1;
  }

  struct epoll_event ev = {
    .events = EPOLLIN,
    .data.fd = fd,
  };

  if (epoll_ctl(epfd, EPOLL_CTL_ADD, fd, &ev) < 0) {
    perror("epoll_ctl");
    close(epfd);
    close(fd);
    return 1;
  }

  if (ioctl(fd, EDU_IOCTL_GET_VERSION, &version) < 0) {
    perror("ioctl(EDU_IOCTL_GET_VERSION)");
    close(epfd);
    close(fd);
    return 1;
  }

  printf("EDU version = %08x\n", version);

  uint32_t direction = EDU_DMA_HOST_TO_DEVICE;

  if (ioctl(fd, EDU_IOCTL_START_DMA, &direction) < 0) {
    perror("START_DMA");
    close(epfd);
    close(fd);
    return 1;
  }

  printf("DMA started, doing other work...\n");

  struct epoll_event events[1];

  int n = epoll_wait(
      epfd,
      events,
      1,
      1000
      );

  if (n < 0) {
    perror("epoll_wait");
    close(epfd);
    close(fd);
    return 1;
  }

  if (n == 0) {
    fprintf(stderr, "epoll timeout\n");
    close(epfd);
    close(fd);
    return 1;
  }

  if (events[0].events & (EPOLLERR | EPOLLHUP)) {
    fprintf(stderr, "DMA device error\n");
    close(epfd);
    close(fd);
    return 1;
  }

  if (events[0].events & EPOLLIN) {
    printf("DMA ready via epoll\n");

    if (ioctl(fd, EDU_IOCTL_WAIT_DMA) < 0) {
      perror("WAIT_DMA");
      close(epfd);
      close(fd);
      return 1;
    }
  }

  printf("DMA completed\n");

  direction = EDU_DMA_DEVICE_TO_HOST;

  if (ioctl(fd, EDU_IOCTL_START_DMA, &direction) < 0) {
    perror("START_DMA");
    close(epfd);
    close(fd);
    return 1;
  }

  printf("DMA started, doing other work...\n");

  n = epoll_wait(
       epfd,
       events,
       1,
       1000
       );

  if (n < 0) {
     perror("epoll_wait");
     close(epfd);
     close(fd);
     return 1;
  }

  if (n == 0) {
    fprintf(stderr, "epoll timeout\n");
    close(epfd);
    close(fd);
    return 1;
  }

  if (events[0].events & (EPOLLERR | EPOLLHUP)) {
    fprintf(stderr, "DMA device error\n");
    close(epfd);
    close(fd);
    return 1;
  }

  if (events[0].events & EPOLLIN) {
    printf("DMA ready via epoll\n");

    if (ioctl(fd, EDU_IOCTL_WAIT_DMA) < 0) {
      perror("WAIT_DMA");
      close(epfd);
      close(fd);
      return 1;
    }
  }

  printf("DMA completed\n");

  close(fd);
  close(epfd);

  return 0;
}
