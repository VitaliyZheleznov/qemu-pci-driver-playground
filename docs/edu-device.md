# QEMU EDU device cheat sheet

The EDU device is a tiny educational PCI device built into QEMU
(`hw/misc/edu.c`, spec: `docs/specs/edu.rst` in the QEMU tree).

| Property      | Value                                  |
|---------------|----------------------------------------|
| Vendor:Device | `1234:11e8`                            |
| BAR0          | 1 MiB MMIO                             |
| Interrupts    | INTx (pin A) or 1 MSI vector           |
| DMA mask      | 28 bits by default (`-device edu,dma_mask=...`) |
| DMA buffer    | 4 KiB of device memory at offset `0x40000` |

## BAR0 registers

| Offset | Size | Access | Meaning |
|--------|------|--------|---------|
| `0x00` | 4 | RO | Identification: `0xRRrr00ed` (major.minor + `ed`), e.g. `0x010000ed` |
| `0x04` | 4 | RW | Liveness check: reads back the bitwise inverse of the last write |
| `0x08` | 4 | RW | Factorial: write N, read N! when computation is done |
| `0x20` | 4 | RW | Status: bit0 = factorial busy (RO), bit7 = raise IRQ when factorial done |
| `0x24` | 4 | RO | Interrupt status (ISR): bitmask of pending interrupt reasons |
| `0x60` | 4 | WO | Interrupt raise (IRR): ORs the value into ISR and raises the IRQ |
| `0x64` | 4 | WO | Interrupt acknowledge (IAR): clears written bits in ISR, lowers the IRQ when ISR becomes 0 |
| `0x80` | 8 | RW | DMA source address |
| `0x88` | 8 | RW | DMA destination address |
| `0x90` | 8 | RW | DMA transfer count (bytes) |
| `0x98` | 8 | RW | DMA command |

### DMA command register (`0x98`)

| Bit | Meaning |
|-----|---------|
| 0 | start transfer (cleared by the device when done) |
| 1 | direction: 0 = RAM → EDU, 1 = EDU → RAM |
| 2 | raise interrupt `0x100` (ISR bit 8) when done |

Device-side addresses are `0x40000 .. 0x40fff`; the host-side address is a bus
(DMA) address and must fit the DMA mask.

The transfer is executed by a QEMU timer roughly **100 ms of virtual time**
after the command is written, so it is easy to observe the "DMA in flight"
state from the driver.

## Useful commands

On the host, in the QEMU monitor (`Ctrl-a c`):

```
info pci          # enumerated devices, BARs, IRQ
info qtree        # device tree with properties
info irq
```

In the guest:

```
lspci -nnvvv -d 1234:11e8      # config space, BARs, MSI capability, driver in use
cat /proc/interrupts | grep edu
cat /proc/iomem | grep -A1 edu
```
