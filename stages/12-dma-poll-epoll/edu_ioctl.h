#ifndef EDU_IOCTL_H
#define EDU_IOCTL_H

#include <linux/ioctl.h>
#include <linux/types.h>

struct edu_liveness_test {
  __u32 input;
  __u32 output;
};

#define EDU_IOCTL_MAGIC 'E'

#define EDU_IOCTL_GET_VERSION \
  _IOR(EDU_IOCTL_MAGIC, 0x01, __u32)
#define EDU_IOCTL_SET_LIVENESS \
  _IOW(EDU_IOCTL_MAGIC, 0x02, __u32)
#define EDU_IOCTL_GET_LIVENESS \
  _IOR(EDU_IOCTL_MAGIC, 0x03, __u32)
#define EDU_IOCTL_TEST_LIVENESS \
  _IOWR(EDU_IOCTL_MAGIC, 0x04, struct edu_liveness_test)
#define EDU_IOCTL_TRIGGER_IRQ \
  _IO(EDU_IOCTL_MAGIC, 0x05)
#define EDU_IOCTL_GET_IRQ_STATUS \
  _IOR(EDU_IOCTL_MAGIC, 0x06, __u32)
/* 0x07 was EDU_IOCTL_TEST_DMA (stages 09-11), replaced by START/WAIT */
#define EDU_IOCTL_START_DMA \
    _IOW(EDU_IOCTL_MAGIC, 0x08, __u32)
#define EDU_IOCTL_WAIT_DMA \
    _IO(EDU_IOCTL_MAGIC, 0x09)

#define EDU_DMA_HOST_TO_DEVICE 0
#define EDU_DMA_DEVICE_TO_HOST 1

#endif

