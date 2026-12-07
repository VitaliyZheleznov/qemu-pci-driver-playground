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

#define DMA_START 0x40000
#define DMA_SIZE 4096
#define DMA_CNT 16

#define EDU_DMA_RUN BIT(0)
#define EDU_DMA_TO_RAM BIT(1)
#define EDU_DMA_IRQ_EN BIT(2)
#define EDU_IRQ_DMA BIT(8)

static const struct pci_device_id edu_ids[] = {
  { PCI_DEVICE(EDU_VENDOR_ID, EDU_DEVICE_ID) },
  {0,}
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
    complete(&edu->dma_done);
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

    edu->dma_status = DMA_IDLE;

out_unlock:
    mutex_unlock(&edu->lock);
    return ret;
}

static int edu_dma_test(struct edu_device *edu) {
  if (edu->dma_status == DMA_RUNNING) {
    return -EBUSY;
  }
  if (edu->dma_status == DMA_FAILED) {
    return -EIO;
  }
  edu->dma_status = DMA_RUNNING;
  unsigned long remaining;
  struct pci_dev *pdev = edu->pdev;
  u32 *data = edu->dma_buffer;
  data[0] = 0x11111111;
  data[1] = 0x22222222;
  data[2] = 0x33333333;
  data[3] = 0x44444444;

  dev_info(&pdev->dev, "DMA started\n");
  reinit_completion(&edu->dma_done);

  writeq((u64)edu->dma_handle, edu->bar0 + EDU_REG_DMA_SRC);
  iowrite32(DMA_START, edu->bar0 + EDU_REG_DMA_DST);
  iowrite32(DMA_CNT, edu->bar0 + EDU_REG_DMA_CNT);
  iowrite32(EDU_DMA_RUN | EDU_DMA_IRQ_EN, edu->bar0 + EDU_REG_DMA_CMD);

  remaining = wait_for_completion_timeout(
      &edu->dma_done,
      msecs_to_jiffies(1000));

  if (!remaining) {
    dev_err(&pdev->dev, "DMA interrupt timeout\n");
    edu->dma_status = DMA_FAILED;
    return -ETIMEDOUT;
  }

  reinit_completion(&edu->dma_done);

  iowrite32(DMA_START, edu->bar0 + EDU_REG_DMA_SRC);
  writeq((u64)edu->dma_handle + DMA_CNT, edu->bar0 + EDU_REG_DMA_DST);
  iowrite32(DMA_CNT, edu->bar0 + EDU_REG_DMA_CNT);
  iowrite32(EDU_DMA_RUN | EDU_DMA_TO_RAM | EDU_DMA_IRQ_EN,
      edu->bar0 + EDU_REG_DMA_CMD);

  remaining = wait_for_completion_timeout(
      &edu->dma_done,
      msecs_to_jiffies(1000));

  if (!remaining) {
    dev_err(&pdev->dev, "DMA interrupt timeout\n");
    edu->dma_status = DMA_FAILED;
    return -ETIMEDOUT;
  }

  dev_info(&pdev->dev, "DMA completed\n");

  for(int i = 0; i < 4; ++i) {
    dev_info(&pdev->dev, "data[%d] = 0x%08x", i, data[i + 4]);
    if (data[i] != data[i + 4]) {
      dev_err(&pdev->dev, "DMA mismatch at %d\n", i);
      edu->dma_status = DMA_IDLE;
      return -EIO;
    }
  }
  edu->dma_status = DMA_IDLE;
  return 0;
}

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
    case EDU_IOCTL_TEST_DMA: {
      int ret;
      mutex_lock(&edu->lock);
      ret = edu_dma_test(edu);
      mutex_unlock(&edu->lock);
      return ret;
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

static const struct file_operations edu_fops = {
  .owner          = THIS_MODULE,
 .open           = edu_open,
 .release        = edu_release,
 .unlocked_ioctl = edu_ioctl,
};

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

