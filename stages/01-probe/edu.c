#include <linux/module.h>
#include <linux/pci.h>

#define EDU_VENDOR_ID 0x1234
#define EDU_DEVICE_ID 0x11e8

static const struct pci_device_id edu_ids[] = {
  { PCI_DEVICE(EDU_VENDOR_ID, EDU_DEVICE_ID) },
  {0,}
};

static int edu_probe(
    struct pci_dev *pdev,
    const struct pci_device_id *id)
{
  dev_info(&pdev->dev, "EDU Driver\n");
  return 0;
}

static void edu_remove(struct pci_dev *pdev)
{
  dev_info(&pdev->dev, "Remove EDU Driver\n");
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
