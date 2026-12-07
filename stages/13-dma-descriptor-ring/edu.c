#include <linux/module.h>
#include <linux/pci.h>
#include <linux/miscdevice.h>
#include <linux/slab.h>
#include <linux/printk.h>
#include <linux/uaccess.h>
#include <linux/mutex.h>
#include <linux/interrupt.h>
#include <linux/dma-mapping.h>
#include <linux/iopoll.h>
#include <linux/completion.h>
#include <linux/poll.h>
#include <linux/wait.h>

#include "edu_ioctl.h"

#define EDU_VENDOR_ID 0x1234
#define EDU_DEVICE_ID 0x11e8

#define EDU_REG_VERSION 0x00
#define EDU_REG_LIVENESS 0x04
#define EDU_REG_ISR 0x24
#define EDU_REG_IRR 0x60
#define EDU_REG_IAR 0x64
#define EDU_REG_DMA_SRC 0x80
#define EDU_REG_DMA_DST 0x88
#define EDU_REG_DMA_CNT 0x90
#define EDU_REG_DMA_CMD 0x98

#define DMA_SIZE 4096

#define EDU_DMA_RUN BIT(0)
#define EDU_DMA_TO_RAM BIT(1)
#define EDU_DMA_IRQ_EN BIT(2)
#define EDU_IRQ_DMA BIT(8)

#define VF_RING_SIZE 8
#define VF_RING_FILL 3          /* descriptors posted at probe */
#define VF_DMA_DIR DMA_TO_DEVICE

static const struct pci_device_id edu_ids[] = {
  { PCI_DEVICE(EDU_VENDOR_ID, EDU_DEVICE_ID) },
  {0,}
};

struct vf_dma_desc {
    __le64 host_addr;
    __le32 device_offset;
    __le32 length;
    __le32 flags;
    __le32 status;
    __le32 request_id;
    __le32 reserved;
};

struct vf_dma_buffer {
    void *cpu_addr;
    dma_addr_t dma_addr;
    size_t length;
    bool mapped;
};

struct vf_dma_ring {
  struct vf_dma_desc *descs;
  dma_addr_t dma_handle;
  struct vf_dma_buffer buffers[VF_RING_SIZE];
  u32 head;
  u32 tail;
};

typedef enum {
  DMA_IDLE,
  DMA_RUNNING,
  DMA_FAILED
} DMAStatus;

struct edu_device {
 struct pci_dev *pdev;
 void __iomem *bar0;
 struct miscdevice miscdev;
 struct mutex lock;
 int irq;
 atomic64_t irq_count;
 void *dma_buffer;
 dma_addr_t dma_handle;
 size_t dma_size;
 DMAStatus dma_status;
 struct completion dma_done;
 bool wait_in_progress;
 u32 dma_direction;
 wait_queue_head_t dma_wq;
 bool dma_irq_done;
 struct vf_dma_ring ring;
};

static irqreturn_t edu_irq_handler(int irq, void *dev_id)
{
  struct edu_device *edu = dev_id;

  u32 status = ioread32(edu->bar0 + EDU_REG_ISR);
  if (status == 0) {
    return IRQ_NONE;
  }

  iowrite32(status, edu->bar0 + EDU_REG_IAR);
  atomic64_inc(&edu->irq_count);

  if (status & EDU_IRQ_DMA) {
    WRITE_ONCE(edu->dma_irq_done, true);

    complete(&edu->dma_done);

    wake_up_interruptible_poll(
        &edu->dma_wq,
        EPOLLIN | EPOLLRDNORM
        );
  }

  return IRQ_HANDLED;
}

static int edu_dma_wait_idle(struct edu_device *edu)
{
  u32 cmd;
  int ret;

  ret = readl_poll_timeout(
      edu->bar0 + EDU_REG_DMA_CMD,
      cmd,
      !(cmd & EDU_DMA_RUN),
      1000,
      2000000
      );

  if (ret < 0) {
    dev_err(&edu->pdev->dev,
        "DMA did not stop: CMD = 0x%08x\n",
        cmd);
    return ret;
  }

  return 0;
}

static int edu_dma_start(struct edu_device *edu, u32 direction)
{
    u32 command;

    if (direction != EDU_DMA_HOST_TO_DEVICE &&
        direction != EDU_DMA_DEVICE_TO_HOST) {
        return -EINVAL;
    }

    if (edu->dma_status == DMA_FAILED) {
        return -EIO;
    }

    if (edu->dma_status != DMA_IDLE) {
        return -EBUSY;
    }

    if (edu->wait_in_progress) {
        return -EBUSY;
    }

    WRITE_ONCE(edu->dma_irq_done, false);
    reinit_completion(&edu->dma_done);
    edu->dma_direction = direction;
    if (direction == EDU_DMA_HOST_TO_DEVICE) {
        u32 *data = edu->dma_buffer;
        data[0] = 0x11111111;
        data[1] = 0x22222222;
        data[2] = 0x33333333;
        data[3] = 0x44444444;
        data[4] = 0;
        data[5] = 0;
        data[6] = 0;
        data[7] = 0;
    }

    if (direction == EDU_DMA_HOST_TO_DEVICE) {
        writeq((u64)edu->dma_handle,
               edu->bar0 + EDU_REG_DMA_SRC);

        writeq(0x40000,
               edu->bar0 + EDU_REG_DMA_DST);
    } else {
        writeq(0x40000,
               edu->bar0 + EDU_REG_DMA_SRC);

        writeq((u64)edu->dma_handle + 16,
               edu->bar0 + EDU_REG_DMA_DST);
    }

    iowrite32(16, edu->bar0 + EDU_REG_DMA_CNT);

    command = EDU_DMA_RUN | EDU_DMA_IRQ_EN;

    if (direction == EDU_DMA_DEVICE_TO_HOST)
        command |= EDU_DMA_TO_RAM;

    edu->dma_status = DMA_RUNNING;
    iowrite32(command, edu->bar0 + EDU_REG_DMA_CMD);

    return 0;
}

static int edu_dma_wait(struct edu_device *edu)
{
    unsigned long remaining;
    u32 cmd;
    int ret = 0;

    mutex_lock(&edu->lock);

    if (edu->dma_status == DMA_FAILED) {
        ret = -EIO;
        goto out_unlock;
    }

    if (edu->dma_status != DMA_RUNNING) {
        ret = -EINVAL;
        goto out_unlock;
    }

    if (edu->wait_in_progress) {
        ret = -EBUSY;
        goto out_unlock;
    }

    edu->wait_in_progress = true;
    mutex_unlock(&edu->lock);

    remaining = wait_for_completion_timeout(
        &edu->dma_done,
        msecs_to_jiffies(1000)
    );

    mutex_lock(&edu->lock);
    edu->wait_in_progress = false;

    if (!remaining) {
        edu->dma_status = DMA_FAILED;
        ret = -ETIMEDOUT;
        goto out_unlock;
    }

    cmd = ioread32(edu->bar0 + EDU_REG_DMA_CMD);

    if (cmd & EDU_DMA_RUN) {
        edu->dma_status = DMA_FAILED;
        ret = -EIO;
        goto out_unlock;
    }

    if (edu->dma_direction == EDU_DMA_DEVICE_TO_HOST) {
      u32 *data = edu->dma_buffer;
      for(int i = 0; i < 4; ++i) {
        dev_info(&edu->pdev->dev, "data[%d] = 0x%08x", i, data[i + 4]);
        if (data[i] != data[i + 4]) {
          dev_err(&edu->pdev->dev, "DMA mismatch at %d\n", i);
          ret = -EIO;
        }
      }
    }

    WRITE_ONCE(edu->dma_irq_done, false);
    edu->dma_status = DMA_IDLE;

out_unlock:
    mutex_unlock(&edu->lock);
    return ret;
}

static int edu_open(struct inode *inode, struct file *file)
{
  struct edu_device *edu;

  edu = container_of(file->private_data,
      struct edu_device,
      miscdev);

  file->private_data = edu;
  pr_info("EDU Driver open %s\n", edu->miscdev.name);
  return 0;
}

static int edu_release(struct inode *inode, struct file *file)
{
  struct edu_device *edu = file->private_data;

  pr_info("EDU Driver release %s\n", edu->miscdev.name);
  return 0;
}

// File operations

static long edu_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
  struct edu_device *edu = file->private_data;

  switch(cmd) {
    case EDU_IOCTL_GET_VERSION: {
      u32 version = ioread32(edu->bar0 + EDU_REG_VERSION);
      if(copy_to_user((void __user *)arg, &version, sizeof(version)))
        return -EFAULT;
      return 0;
    }
    case EDU_IOCTL_SET_LIVENESS: {
      u32 val;
      if(copy_from_user(&val, (void __user *)arg, sizeof(val)))
        return -EFAULT;
      mutex_lock(&edu->lock);
      iowrite32(val, edu->bar0 + EDU_REG_LIVENESS);
      mutex_unlock(&edu->lock);
      return 0;
    }
    case EDU_IOCTL_GET_LIVENESS: {
      u32 val = ioread32(edu->bar0 + EDU_REG_LIVENESS);
      if(copy_to_user((void __user *)arg, &val, sizeof(val)))
        return -EFAULT;
      return 0;
    }
    case EDU_IOCTL_TEST_LIVENESS: {
      struct edu_liveness_test val;
      if(copy_from_user(&val, (void __user *)arg, sizeof(val)))
        return -EFAULT;
      mutex_lock(&edu->lock);
      iowrite32(val.input, edu->bar0 + EDU_REG_LIVENESS);
      val.output = ioread32(edu->bar0 + EDU_REG_LIVENESS);
      mutex_unlock(&edu->lock);
      if(copy_to_user((void __user *)arg, &val, sizeof(val)))
        return -EFAULT;
      return 0;
    }
    case EDU_IOCTL_TRIGGER_IRQ: {
      iowrite32(0x1, edu->bar0 + EDU_REG_IRR);
      return 0;
    }
    case EDU_IOCTL_GET_IRQ_STATUS: {
      u32 val = ioread32(edu->bar0 + EDU_REG_ISR);
      if (copy_to_user((void __user *)arg, &val, sizeof(val)))
        return -EFAULT;
      return 0;
    }
    case EDU_IOCTL_START_DMA: {
      u32 direction;
      int ret;

      if (copy_from_user(&direction,
            (void __user *)arg,
            sizeof(direction))) {
          return -EFAULT;
      }

      mutex_lock(&edu->lock);
      ret = edu_dma_start(edu, direction);
      mutex_unlock(&edu->lock);

      return ret;
    }
    case EDU_IOCTL_WAIT_DMA:
      return edu_dma_wait(edu);
    default:
      return -ENOTTY;
  }
}

static __poll_t edu_poll(
    struct file *file,
    poll_table *wait)
{
  struct edu_device *edu = file->private_data;
  __poll_t mask = 0;

  poll_wait(file, &edu->dma_wq, wait);

  if (READ_ONCE(edu->dma_irq_done)) {
    mask |= EPOLLIN | EPOLLRDNORM;
  }

  return mask;
}

static const struct file_operations edu_fops = {
 .owner          = THIS_MODULE,
 .open           = edu_open,
 .release        = edu_release,
 .unlocked_ioctl = edu_ioctl,
 .poll           = edu_poll,
};

// Driver init

static void edu_ring_cleanup(struct edu_device *edu)
{
    struct pci_dev *pdev = edu->pdev;
    struct vf_dma_ring *ring = &edu->ring;

    /* Retire every posted descriptor: head catches up with tail. */
    while (ring->head != ring->tail) {
      struct vf_dma_buffer *buffer = &ring->buffers[ring->head];

      if (buffer->mapped) {
        dma_unmap_single(
          &pdev->dev,
          buffer->dma_addr,
          buffer->length,
          VF_DMA_DIR
        );
        buffer->mapped = false;
      }
      kfree(buffer->cpu_addr);
      buffer->cpu_addr = NULL;
      buffer->length = 0;
      ring->head = (ring->head + 1) % VF_RING_SIZE;
    }
    dev_info(&pdev->dev, "HEAD=%u TAIL=%u\n",
             ring->head, ring->tail);
}

static int edu_ring_fill(struct edu_device *edu)
{
    struct pci_dev *pdev = edu->pdev;
    struct vf_dma_ring *ring = &edu->ring;
    size_t offset = 0;

    for (int i = 0; i < VF_RING_FILL; ++i) {
      u32 slot = ring->tail;
      struct vf_dma_desc *desc = &ring->descs[slot];
      struct vf_dma_buffer *buffer = &ring->buffers[slot];
      size_t len = 64 * (i + 1);

      /* One slot is always kept free to tell "full" from "empty". */
      if ((slot + 1) % VF_RING_SIZE == ring->head) {
          return -ENOSPC;
      }

      buffer->cpu_addr = kzalloc(len, GFP_KERNEL);
      if (!buffer->cpu_addr) {
          return -ENOMEM;
      }
      buffer->dma_addr = dma_map_single(&pdev->dev, buffer->cpu_addr, len, VF_DMA_DIR);
      if (dma_mapping_error(&pdev->dev, buffer->dma_addr)) {
          kfree(buffer->cpu_addr);
          buffer->cpu_addr = NULL;
          return -ENOMEM;
      }
      buffer->length = len;
      buffer->mapped = true;
      desc->host_addr = cpu_to_le64(buffer->dma_addr);
      desc->device_offset = cpu_to_le32(offset);
      desc->length = cpu_to_le32(len);
      desc->request_id = cpu_to_le32(i + 1);
      ring->tail = (slot + 1) % VF_RING_SIZE;
      offset += len;

      dev_info(&pdev->dev,
          "DESC[%u] id=%u len=%u offset=0x%04x\n",
          slot,
          le32_to_cpu(desc->request_id),
          le32_to_cpu(desc->length),
          le32_to_cpu(desc->device_offset)
          );
    }
    dev_info(&pdev->dev, "HEAD=%u TAIL=%u\n",
             ring->head, ring->tail);
    return 0;
}

static int edu_probe(
    struct pci_dev *pdev,
    const struct pci_device_id *id)
{
  struct edu_device *edu;
  u16 command;
  int ret;

  edu = kzalloc(sizeof(*edu), GFP_KERNEL);
  if (!edu) {
    return -ENOMEM;
  }

  edu->pdev = pdev;
  mutex_init(&edu->lock);

  ret = pci_enable_device(pdev);
  if (ret < 0) {
    goto err_enable_device;
  }

  pci_read_config_word(pdev, PCI_COMMAND, &command);

  dev_info(&pdev->dev, "PCI command before: 0x%04x\n", command);

  pci_set_master(pdev);

  pci_read_config_word(pdev, PCI_COMMAND, &command);

  dev_info(&pdev->dev, "PCI command after: 0x%04x\n", command);

  ret = pci_request_regions(pdev, "edu");
  if (ret < 0) {
    goto err_request_regions;
  }

  edu->bar0 = pci_iomap(pdev, 0, 0);
  if (!edu->bar0) {
    ret = -ENOMEM;
    goto err_mem_map;
  }
  u32 version = ioread32(edu->bar0 + EDU_REG_VERSION);

  dev_info(&pdev->dev, "EDU Driver version = 0x%08x\n", version);

  init_completion(&edu->dma_done);
  init_waitqueue_head(&edu->dma_wq);
  WRITE_ONCE(edu->dma_irq_done, false);

  ret = pci_alloc_irq_vectors(pdev, 1, 1, PCI_IRQ_MSI);
  if (ret < 0) {
    goto err_pci_alloc_irq;
  }

  edu->irq = pci_irq_vector(pdev, 0);
  atomic64_set(&edu->irq_count, 0);

  ret = request_irq(edu->irq, edu_irq_handler, 0,
      "edu", edu);
  if (ret < 0) {
    goto err_request_irq;
  }

  ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(28));
  if (ret < 0) {
    goto err_dma_init;
  }

  edu->dma_size = DMA_SIZE;

  edu->dma_buffer = dma_alloc_coherent(&pdev->dev, edu->dma_size, &edu->dma_handle, GFP_KERNEL);
  if (!edu->dma_buffer) {
    ret = -ENOMEM;
    goto err_dma_init;
  }

  dev_info(&pdev->dev,
      "DMA CPU address: %p, DMA bus address: %pad\n",
      edu->dma_buffer,
      &edu->dma_handle);

  edu->dma_status = DMA_IDLE;

  size_t ring_size = VF_RING_SIZE * sizeof(struct vf_dma_desc);
  edu->ring.descs = dma_alloc_coherent(&pdev->dev, ring_size, &edu->ring.dma_handle, GFP_KERNEL);
  if (!edu->ring.descs) {
    ret = -ENOMEM;
    goto err_ring_init;
  }

  dev_info(&pdev->dev,
      "Descriptor ring DMA address: %pad\n",
      &edu->ring.dma_handle);
  dev_info(&pdev->dev,
      "Ring size: %d\n", VF_RING_SIZE);
  dev_info(&pdev->dev,
      "Descriptor size: %zu\n",
      sizeof(struct vf_dma_desc));

  ret = edu_ring_fill(edu);
  if (ret < 0) {
    goto err_release;
  }

  edu->miscdev.minor = MISC_DYNAMIC_MINOR;
  edu->miscdev.name = "edu0";
  edu->miscdev.fops = &edu_fops;
  ret = misc_register(&edu->miscdev);
  if (ret < 0) {
    goto err_release;
  }

  pci_set_drvdata(pdev, edu);
  return 0;

err_release:
  edu_ring_cleanup(edu);
  dma_free_coherent(&pdev->dev, ring_size, edu->ring.descs, edu->ring.dma_handle);
err_ring_init:
  dma_free_coherent(&pdev->dev, edu->dma_size, edu->dma_buffer, edu->dma_handle);
err_dma_init:
  free_irq(edu->irq, edu);
err_request_irq:
  pci_free_irq_vectors(pdev);
err_pci_alloc_irq:
  pci_iounmap(pdev, edu->bar0);
err_mem_map:
  pci_release_regions(pdev);
err_request_regions:
  pci_clear_master(pdev);
  pci_disable_device(pdev);
err_enable_device:
  mutex_destroy(&edu->lock);
  kfree(edu);
  return ret;
}

static void edu_remove(struct pci_dev *pdev)
{
  struct edu_device *edu = pci_get_drvdata(pdev);
  int ret;
  size_t ring_size = VF_RING_SIZE * sizeof(struct vf_dma_desc);

  misc_deregister(&edu->miscdev);

  /* Do not free the DMA buffer while the device may still write into it. */
  mutex_lock(&edu->lock);
  if (edu->dma_status != DMA_IDLE) {
    ret = edu_dma_wait_idle(edu);

    if (ret < 0) {
      dev_err(&edu->pdev->dev,
          "DMA remains active during removal\n");
    }
  }
  mutex_unlock(&edu->lock);

  free_irq(edu->irq, edu);
  edu_ring_cleanup(edu);
  dma_free_coherent(&pdev->dev, ring_size, edu->ring.descs, edu->ring.dma_handle);
  dma_free_coherent(&pdev->dev, edu->dma_size, edu->dma_buffer, edu->dma_handle);
  pci_free_irq_vectors(pdev);
  pci_iounmap(pdev, edu->bar0);
  pci_release_regions(pdev);
  pci_clear_master(pdev);
  pci_disable_device(pdev);
  mutex_destroy(&edu->lock);
  kfree(edu);

  dev_info(&pdev->dev, "EDU Driver remove\n");
}

static struct pci_driver edu_driver = {
  .name = "edu_driver",
  .id_table = edu_ids,
  .probe = edu_probe,
  .remove = edu_remove
};

MODULE_DEVICE_TABLE(pci, edu_ids);

module_pci_driver(edu_driver)

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Vitaliy Zheleznov");
MODULE_DESCRIPTION("Virtual FPGA Lab EDU PCI Driver");
