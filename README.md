# qemu-pci-driver-playground

Hands-on Linux PCI driver development using the QEMU EDU device, with
progressive implementations covering MMIO, interrupts, DMA, synchronization,
and userspace interfaces.

Each directory in [`stages/`](stages) is a self-contained, buildable driver.
Every stage builds on the previous one, so reading them in order (or diffing
neighbours, e.g. `diff -u stages/09-*/edu.c stages/10-*/edu.c`) shows exactly
one new concept at a time.

## Stages

| #  | Directory | What it shows | Userspace test |
|----|-----------|---------------|----------------|
| 01 | [`01-probe`](stages/01-probe) | Minimal `pci_driver`: ID table, `probe`/`remove`, `module_pci_driver` | — (dmesg) |
| 02 | [`02-bar0-mmio-read`](stages/02-bar0-mmio-read) | `pci_enable_device`, `pci_request_regions`, `pci_iomap`, reading the ID register | — (dmesg) |
| 03 | [`03-mmio-liveness`](stages/03-mmio-liveness) | MMIO write + read-back (liveness register returns `~value`), probe error unwinding | — (dmesg) |
| 04 | [`04-miscdev-ioctl`](stages/04-miscdev-ioctl) | `/dev/edu0` via `miscdevice`, `ioctl` + `copy_to/from_user`; **no locking on purpose** — the fork tests show a write/read race between two processes | `edu_test`, `edu_test_fork`, `edu_test_fork2` |
| 05 | [`05-ioctl-mutex`](stages/05-ioctl-mutex) | Fixing the race: atomic write+read ioctl (`TEST_LIVENESS`) under a `mutex` | `edu_test`, `edu_test_fork` |
| 06 | [`06-irq-intx`](stages/06-irq-intx) | Legacy INTx interrupt, shared handler, ISR/IAR acknowledge, `TRIGGER_IRQ` ioctl | `edu_test` |
| 07 | [`07-irq-msi-bus-master`](stages/07-irq-msi-bus-master) | `pci_set_master`, PCI command register, switching to MSI with `pci_alloc_irq_vectors` | `edu_test` |
| 08 | [`08-dma-coherent-alloc`](stages/08-dma-coherent-alloc) | `dma_set_mask_and_coherent` (28-bit EDU limit), `dma_alloc_coherent`, CPU vs bus address | — (dmesg) |
| 09 | [`09-dma-polling`](stages/09-dma-polling) | First real DMA: RAM → EDU → RAM round trip, completion by polling with `readl_poll_timeout` | `edu_test` |
| 10 | [`10-dma-irq-completion`](stages/10-dma-irq-completion) | DMA completion signalled by interrupt, `struct completion` + timeout | `edu_test` |
| 11 | [`11-dma-async-ioctl`](stages/11-dma-async-ioctl) | Asynchronous API: `START_DMA` returns immediately, `WAIT_DMA` blocks; state machine | `edu_test` |
| 12 | [`12-dma-poll-epoll`](stages/12-dma-poll-epoll) | `.poll` file operation + wait queue, userspace waits with `epoll`; the synchronous `TEST_DMA` ioctl is removed | `edu_test` |
| 13 | [`13-dma-descriptor-ring`](stages/13-dma-descriptor-ring) | Descriptor ring in coherent memory, streaming mappings with `dma_map_single`, head/tail (software model, preparation for a ring-based device) | — (dmesg) |

The register map of the EDU device is in [`docs/edu-device.md`](docs/edu-device.md).

## Scope and known limitations

These are **learning drivers**: each stage keeps only what is needed to show
its topic. The following simplifications are deliberate — keep them in mind
before reusing the code in a real driver.

- **One device.** The misc device name `edu0` is hard-coded, so only one EDU
  device is supported. With two (`-device edu -device edu`) the second probe
  fails in `misc_register`. A real driver would allocate an index (IDA) and
  name the node `edu%d`.
- **One application at a time (stages 11–13).** The asynchronous DMA state
  machine assumes a single well-behaved user: if a process calls `START_DMA`
  and exits without `WAIT_DMA`, the state stays `RUNNING` and the next
  `START_DMA` returns `-EBUSY` until the module is reloaded. After a timeout
  the state becomes `FAILED` and also needs a reload. Nothing is reset in
  `release()`.
- **Device lifetime vs. open files (stages 04–13).** `remove()` frees
  `struct edu_device` immediately, while an open file descriptor still points
  to it. `rmmod` is safe (the open file holds a module reference via
  `.owner`), but unbinding the device with an open `/dev/edu0` is a
  use-after-free:
  ```sh
  lspci -D -d 1234:11e8 | cut -d' ' -f1 > /sys/bus/pci/drivers/edu_driver/unbind   # in the guest
  device_del edu0                                                                 # QEMU monitor, --topology bridge (hotpluggable slot)
  ```
  A production driver refcounts the device structure (`kref`, released from
  the last `release()`), marks it as gone in `remove()` and makes the file
  operations return `-ENODEV` afterwards.
- **No DMA in flight on removal.** Since stage 09 `remove()` waits (by
  polling the DMA command register) for an unfinished transfer before
  freeing the DMA buffer.

## Repository layout

```
stages/NN-name/     driver (edu.c), ioctl ABI (edu_ioctl.h), tests (edu_test*.c), Makefile
scripts/
  run-qemu.sh       start the guest with the EDU device (host)
  create-image.sh   create a qcow2 disk and boot the installer ISO (host)
  guest-setup.sh    install compiler + kernel headers, mount the 9p share (guest)
  stage.sh          build / load / test a stage (guest)
docs/
  edu-device.md     EDU registers and useful debug commands
images/, iso/       local guest disks and ISOs (git-ignored)
```

## Quick start

### 1. Host requirements

- `qemu-system-x86_64` with the `edu` device (any upstream build has it:
  `qemu-system-x86_64 -device help | grep edu`)
- `qemu-img`
- KVM is optional; without `/dev/kvm` the scripts fall back to TCG.

The modules are built **inside the guest** against the guest kernel, so the
host needs no kernel headers.

### 2. Create a guest (once)

Download the Alpine *virtual* x86_64 ISO into `iso/alpine.iso`, then:

```sh
scripts/create-image.sh                  # iso/alpine.iso -> images/alpine.qcow2
# in the guest: login root, run `setup-alpine`, install in "sys" mode, `poweroff`
```

Any other distribution works too — you only need a compiler and headers for
the running kernel.

### 3. Start the guest

```sh
scripts/run-qemu.sh --share                     # EDU on the root bus, repo shared via 9p
scripts/run-qemu.sh --share --topology bridge   # EDU behind pcie-root-port + pcie-pci-bridge
scripts/run-qemu.sh --machine pc --accel tcg    # i440fx, no KVM
```

`Ctrl-a x` quits QEMU, `Ctrl-a c` toggles the QEMU monitor (`info pci`).
SSH is forwarded to `localhost:2222` (`--ssh-port 0` to disable).

### 4. Prepare the guest (once)

Copy `scripts/guest-setup.sh` into the guest (or use the 9p share) and run as root:

```sh
sh guest-setup.sh --mount        # installs build-base + linux-<flavour>-dev, mounts /mnt/playground
```

If 9p is not available in your guest kernel, copy the repository with
`scp -P 2222 -r . root@localhost:playground` instead.

### 5. Build, load and test a stage

```sh
cd /mnt/playground
scripts/stage.sh all 09          # build + insmod + run tests + show dmesg
scripts/stage.sh unload
```

Or by hand:

```sh
cd stages/09-dma-polling
make
gcc -o edu_test edu_test.c
insmod edu.ko && dmesg | tail
./edu_test
rmmod edu
```

## Debugging tips

- `lspci -nnvvv -d 1234:11e8` — config space, BAR, MSI capability, bound driver.
- `cat /proc/interrupts | grep edu` — IRQ counter after `TRIGGER_IRQ`/DMA.
- `scripts/run-qemu.sh --gdb --stopped` — attach `gdb` to the guest kernel on `:1234`.
- `EXTRA_ARGS='-trace pci_*' scripts/run-qemu.sh` — QEMU PCI trace events
  (`qemu-system-x86_64 -trace help` lists them).
