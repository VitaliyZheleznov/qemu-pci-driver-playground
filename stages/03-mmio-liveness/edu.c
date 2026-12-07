#include <linux/module.h>
#include <linux/pci.h>

#define EDU_VENDOR_ID 0x1234
#define EDU_DEVICE_ID 0x11e8

#define EDU_REG_VERSION 0x00
#define EDU_REG_LIVENESS 0x04

static const struct pci_device_id edu_ids[] = {
  { PCI_DEVICE(EDU_VENDOR_ID, EDU_DEVICE_ID) },
  {0,}
};

static int edu_probe(
    struct pci_dev *pdev,
    const struct pci_device_id *id)
{
  void __iomem *base;
  int ret;
  ret = pci_enable_device(pdev);
  if (ret < 0) {
    return ret;
  }

  ret = pci_request_regions(pdev, "edu");
  if (ret < 0) {
    goto err_request_regions;
  }

  base = pci_iomap(pdev, 0, 0);
  if (!base) {
    ret = -ENOMEM;
    goto err_mem_map;
  }
  u32 version = ioread32(base + EDU_REG_VERSION);
  
  dev_info(&pdev->dev, "EDU Driver version = 0x%08x\n", version);

  u32 write_num = 0x12345678;
  dev_info(&pdev->dev, "EDU Driver write 0x04 = 0x%08x\n", write_num);
  iowrite32(write_num, base + EDU_REG_LIVENESS);

  u32 read_num = ioread32(base + EDU_REG_LIVENESS);
  dev_info(&pdev->dev, "EDU Driver read 0x04 = 0x%08x\n", read_num);

  if (~write_num != read_num) {
    ret = -EIO;
    goto err_release;
  }

  pci_set_drvdata(pdev, base);
  return 0;

err_release:
  pci_iounmap(pdev, base);
err_mem_map:
  pci_release_regions(pdev);
err_request_regions:
  pci_disable_device(pdev);
  return ret;
}

static void edu_remove(struct pci_dev *pdev)
{
  void __iomem *base = pci_get_drvdata(pdev);

  pci_iounmap(pdev, base);
  pci_release_regions(pdev);
  pci_disable_device(pdev);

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
