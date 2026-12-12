/* Experimental LS2K1000LA device-tree boot fixture. GPL-2.0-or-later. */
#include "qemu/osdep.h"
#include "cpu.h"
#include "exec/address-spaces.h"
#include "hw/boards.h"
#include "hw/char/serial.h"
#include "hw/intc/loongarch_ipi.h"
#include "hw/intc/loongson_liointc.h"
#include "hw/irq.h"
#include "hw/loader.h"
#include "hw/pci-host/gpex.h"
#include "hw/pci/pci_device.h"
#include "hw/qdev-properties.h"
#include "hw/sysbus.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "sysemu/reset.h"
#include "sysemu/sysemu.h"
#include <sys/un.h>

static FILE *monitor_read, *monitor_write;
static AddressSpace iocsr_space;
static MemoryRegion soc_bus, iocsr, pci_cfg;
static uint8_t flash[4 * MiB], spi_reg[8] = {[1] = 1, [4] = 1, [5] = 0x11};
static unsigned phase, opcode, address, wel;

static uint64_t xfer(hwaddr addr, uint64_t val, unsigned size, bool write) {
    const char suffix[] = {0, 'b', 'w', 0, 'l', 0, 0, 0, 'q'};
    char reply[96];
    if (write) {
        fprintf(monitor_write, "write%c 0x%" PRIx64 " 0x%" PRIx64 "\n", suffix[size], addr,
                val);
    } else {
        fprintf(monitor_write, "read%c 0x%" PRIx64 "\n", suffix[size], addr);
    }
    fflush(monitor_write);
    if (!fgets(reply, sizeof(reply), monitor_read) || strncmp(reply, "OK", 2)) {
        error_report("Peripheral simulator lost at 0x%" PRIx64, addr);
        exit(1);
    }
    return write ? 0 : g_ascii_strtoull(reply + 2, NULL, 0);
}
static uint64_t soc_read(void *opaque, hwaddr addr, unsigned size) {
    return xfer(addr, 0, size, false);
}
static void soc_write(void *opaque, hwaddr addr, uint64_t val, unsigned size) {
    xfer(addr, val, size, true);
}
static const MemoryRegionOps soc_ops = {.read = soc_read,
                                        .write = soc_write,
                                        .endianness = DEVICE_LITTLE_ENDIAN,
                                        .valid = {.min_access_size = 1, .max_access_size = 8},
                                        .impl = {.min_access_size = 1, .max_access_size = 8}};

/* The January donor does not decode the high 64-bit word of either pixel PLL.
 * Tables 5-16 and 5-18 define the L2 divider in bits 5:0 of each word. */
static uint64_t pix_div_read(void *opaque, hwaddr offset, unsigned size)
{
    const uint8_t *divisor = opaque;

    return offset == 0 ? *divisor : 0;
}

static void pix_div_write(void *opaque, hwaddr offset, uint64_t value, unsigned size)
{
    uint8_t *divisor = opaque;

    if (offset == 0) {
        *divisor = value & 0x3f;
    }
}

static void pix_div_reset(void *opaque)
{
    uint8_t *divisor = opaque;

    *divisor = 0;
}

static const MemoryRegionOps pix_div_ops = {
    .read = pix_div_read,
    .write = pix_div_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {.min_access_size = 1, .max_access_size = 8},
    .impl = {.min_access_size = 1, .max_access_size = 8},
};

static uint64_t spi_read(void *opaque, hwaddr addr, unsigned size) {
    if (addr == 2) {
        spi_reg[1] |= 1;
    }
    return spi_reg[addr];
}
static void spi_write(void *opaque, hwaddr addr, uint64_t v, unsigned size) {
    if (addr == 5 && (v & 0x10)) {
        if (phase && (opcode == 0x02 || opcode == 0x20)) {
            wel = 0;
        }
        phase = 0;
    }
    if (addr != 2) {
        if (addr != 1) {
            spi_reg[addr] = v;
        }
        return;
    }
    unsigned result = 0xff;
    if (!phase) {
        opcode = v;
        address = 0;
        if (opcode == 0x06) {
            wel = 1;
        }
    } else if (opcode == 0x05) {
        result = wel << 1;
    } else if (opcode == 0x9f && phase <= 3) {
        const uint8_t id[] = {0xef, 0x40, 0x16};
        result = id[phase - 1];
    } else if (opcode == 0x03 || opcode == 0x02 || opcode == 0x20) {
        if (phase <= 3) {
            address = (address << 8) | v;
            if (phase == 3 && opcode == 0x20 && wel) {
                memset(flash + (address & (sizeof(flash) - 4096)), 0xff, 4096);
            }
        } else if (opcode == 0x03) {
            result = flash[address++ % sizeof(flash)];
        } else if (opcode == 0x02 && wel) {
            flash[address++ % sizeof(flash)] &= v;
        }
    }
    phase++;
    spi_reg[2] = result;
    spi_reg[1] &= ~1;
}
static const MemoryRegionOps spi_ops = {.read = spi_read,
                                        .write = spi_write,
                                        .endianness = DEVICE_LITTLE_ENDIAN,
                                        .valid = {.min_access_size = 1, .max_access_size = 1},
                                        .impl = {.min_access_size = 1, .max_access_size = 1}};

static uint64_t pci_read(void *opaque, hwaddr addr, unsigned size) {
    if ((addr >> 24) & 15) {
        return UINT32_MAX;
    }
    return pci_data_read(opaque, addr & 0xffffff, size);
}
static void pci_write(void *opaque, hwaddr addr, uint64_t val, unsigned size) {
    if (!((addr >> 24) & 15)) {
        pci_data_write(opaque, addr & 0xffffff, val, size);
    }
}
static const MemoryRegionOps cfg_ops = {
    .read = pci_read, .write = pci_write, .endianness = DEVICE_LITTLE_ENDIAN};
static void map_region(MemoryRegion *mr, hwaddr base, hwaddr offset, uint64_t len) {
    MemoryRegion *alias = g_new0(MemoryRegion, 1);
    memory_region_init_alias(alias, NULL, "edu-alias", mr, offset, len);
    memory_region_add_subregion_overlap(get_system_memory(), base, alias, 1);
}
static int map_pin(PCIDevice *dev, int pin) { return PCI_FUNC(dev->devfn) & 3; }
static const CPUArchIdList *board_cpu_ids(MachineState *m) {
    if (!m->possible_cpus) {
        m->possible_cpus =
            g_malloc0(sizeof(CPUArchIdList) + sizeof(CPUArchId) * m->smp.max_cpus);
        m->possible_cpus->len = m->smp.max_cpus;
        for (int i = 0; i < m->smp.max_cpus; i++) {
            m->possible_cpus->cpus[i].arch_id = i;
            m->possible_cpus->cpus[i].type = m->cpu_type;
            m->possible_cpus->cpus[i].vcpus_count = 1;
        }
    }
    return m->possible_cpus;
}
static void board_init(MachineState *m) {
    struct sockaddr_un sa = {.sun_family = AF_UNIX};
    const char *socket_path = getenv("EDU_QTEST");
    DeviceState *ipi, *intc[2], *host;
    static MemoryRegion spi, boot, pix_div[2];
    static uint8_t pix_divisor[2];
    FILE *f;
    if (!m->firmware || !socket_path) {
        error_report("supply -bios and EDU_QTEST");
        exit(1);
    }
    int sock = socket(AF_UNIX, SOCK_STREAM, 0);
    g_strlcpy(sa.sun_path, socket_path, sizeof(sa.sun_path));
    if (connect(sock, (struct sockaddr *)&sa, sizeof(sa))) {
        perror("connect");
        exit(1);
    }
    monitor_read = fdopen(dup(sock), "r");
    monitor_write = fdopen(sock, "w");
    memory_region_init_io(&soc_bus, NULL, &soc_ops, NULL, "ls2k-soc", 1ULL << 48);
    memory_region_add_subregion_overlap(get_system_memory(), 0, &soc_bus, -10);
    for (unsigned i = 0; i < ARRAY_SIZE(pix_div); i++) {
        memory_region_init_io(&pix_div[i], NULL, &pix_div_ops, &pix_divisor[i],
                              i == 0 ? "pix0-l2" : "pix1-l2", sizeof(uint64_t));
        memory_region_add_subregion(get_system_memory(), 0x1fe004b8 + i * 0x10, &pix_div[i]);
        qemu_register_reset(pix_div_reset, &pix_divisor[i]);
    }
    memory_region_init(&iocsr, NULL, "iocsr", UINT64_MAX);
    address_space_init(&iocsr_space, &iocsr, "IOCSR");
    ipi = qdev_new(TYPE_LOONGARCH_IPI);
    qdev_prop_set_uint32(ipi, "num-cpu", m->smp.cpus);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(ipi), &error_fatal);
    memory_region_add_subregion(&iocsr, SMP_IPI_MAILBOX,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(ipi), 0));
    memory_region_add_subregion(&iocsr, MAIL_SEND_ADDR,
                                sysbus_mmio_get_region(SYS_BUS_DEVICE(ipi), 1));
    board_cpu_ids(m);
    for (int i = 0; i < m->smp.cpus; i++) {
        CPUState *cpu = cpu_create(m->cpu_type);
        m->possible_cpus->cpus[i].cpu = OBJECT(cpu);
        LoongArchCPU *la = LOONGARCH_CPU(cpu);
        la->phy_id = i;
        la->env.address_space_iocsr = &iocsr_space;
        la->env.ipistate = ipi;
        /* Linux sizes its kernel scratch-register mask from this read-only CSR.
         * The pinned LA464 translator implements SAVE0..7; upstream advertises eight. */
        la->env.CSR_PRCFG1 = FIELD_DP64(la->env.CSR_PRCFG1, CSR_PRCFG1, SAVE_NUM, 8);
        la->env.cpucfg[1] = FIELD_DP32(la->env.cpucfg[1], CPUCFG1, UAL, 0);
        la->env.cpucfg[2] = FIELD_DP32(la->env.cpucfg[2], CPUCFG2, LASX, 0);
        qdev_connect_gpio_out(ipi, i, qdev_get_gpio_in(DEVICE(cpu), IRQ_IPI));
    }
    for (int bank = 0; bank < 2; bank++) {
        intc[bank] = qdev_new(TYPE_LOONGSON_LIOINTC);
        SysBusDevice *d = SYS_BUS_DEVICE(intc[bank]);
        sysbus_realize_and_unref(d, &error_fatal);
        MemoryRegion *regs = sysbus_mmio_get_region(d, 0);
        map_region(regs, 0x1fe01400 + bank * 0x40, 0, 0x40);
        for (int cpu = 0; cpu < m->smp.cpus; cpu++) {
            map_region(regs, 0x1fe01040 + cpu * 0x100 + bank * 8, 0x40 + cpu * 8, 8);
            sysbus_connect_irq(d, cpu * 4 + bank,
                               qdev_get_gpio_in(DEVICE(qemu_get_cpu(cpu)), 2 + bank));
        }
    }
    for (int i = 0; i < 6; i++) {
        serial_mm_init(get_system_memory(), 0x1fe20000 + i * 0x100, 0,
                       qdev_get_gpio_in(intc[0], i), 7812500, serial_hd(i),
                       DEVICE_LITTLE_ENDIAN);
    }
    map_region(m->ram, 0, 0, 256 * MiB);
    MemoryRegion *ddr = g_new0(MemoryRegion, 1);
    memory_region_init_alias(ddr, NULL, "ddr-controller", &soc_bus, 0xff00000, 0x10000);
    memory_region_add_subregion_overlap(get_system_memory(), 0xff00000, ddr, 3);
    map_region(m->ram, 0x80000000, 0, m->ram_size);
    map_region(m->ram, 0x100000000ULL, 0, m->ram_size);
    memset(flash, 0xff, sizeof(flash));
    f = fopen(m->firmware, "rb");
    if (!f || !fread(flash, 1, sizeof(flash), f)) {
        error_report("cannot read firmware");
        exit(1);
    }
    fclose(f);
    memory_region_init_rom(&boot, NULL, "spi-xip", MiB, &error_fatal);
    memory_region_add_subregion(get_system_memory(), 0x1c000000, &boot);
    rom_add_blob_fixed("spi-reset", flash, MiB, 0x1c000000);
    memory_region_init_io(&spi, NULL, &spi_ops, NULL, "spi", 8);
    memory_region_add_subregion(get_system_memory(), 0x1fff0220, &spi);
    host = qdev_new(TYPE_GPEX_HOST);
    SysBusDevice *h = SYS_BUS_DEVICE(host);
    sysbus_realize_and_unref(h, &error_fatal);
    PCIBus *bus = PCI_HOST_BRIDGE(host)->bus;
    pci_bus_map_irqs(bus, map_pin);
    memory_region_init_io(&pci_cfg, NULL, &cfg_ops, bus, "ls2k-config", 512 * MiB);
    memory_region_add_subregion(get_system_memory(), 0xfe00000000ULL, &pci_cfg);
    map_region(sysbus_mmio_get_region(h, 1), 0x40000000, 0x40000000, 512 * MiB);
    map_region(sysbus_mmio_get_region(h, 2), 0x18000000, 0, 65536);
    sysbus_connect_irq(h, 1, qdev_get_gpio_in(intc[1], 18));
    sysbus_connect_irq(h, 2, qdev_get_gpio_in(intc[1], 19));
}
static void board_class(MachineClass *mc) {
    mc->desc = "LS2K1000LA CPU / peripheral boot fixture";
    mc->possible_cpu_arch_ids = board_cpu_ids;
    mc->init = board_init;
    mc->max_cpus = 2;
    mc->default_cpus = 2;
    mc->default_ram_size = 2 * GiB;
    mc->default_ram_id = "edu.ram";
    mc->default_cpu_type = LOONGARCH_CPU_TYPE_NAME("la464");
}
DEFINE_MACHINE("edu-fixture", board_class)
