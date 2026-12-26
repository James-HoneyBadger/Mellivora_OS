// SPDX-License-Identifier: GPL-3.0-only
#include "uhci.hpp"
#include "hub.hpp"
#ifdef HB_BOOT_STORAGE_QEMU
#ifndef HB_BOOT_QEMU
#error Storage probe must be emulator-only
#endif
#include "storage.hpp"
#include "adapters.hpp"
#ifdef HB_BOOT_HANDOFF_QEMU
#include "native.hpp"
#endif
#endif

namespace hbboot::usb {
namespace {
using input::Kind;
constexpr unsigned MAX = 4;
constexpr uint32_t END = 1, ACTIVE = 1u << 23, NAK = 1u << 19;
constexpr uint32_t FAILED = 0x7E0000u & ~NAK;
constexpr uint8_t IN = 0x69, OUT = 0xE1, SETUP = 0x2D;
constexpr uint16_t RUN = 1, HALTED = 0x20;
constexpr unsigned CMD = 0, STS = 2, INTR = 4, FRNUM = 6, FLBASE = 8;
constexpr unsigned PORT = 0x10;
struct alignas(16) QH { volatile uint32_t head, element, pad[2]; };
struct alignas(16) TD { volatile uint32_t next, status, token, buffer; };
struct alignas(4096) DMA {
    volatile uint32_t frame[1024];
    QH qh;
    TD td;
    uint8_t buffer[64];
#ifdef HB_BOOT_HANDOFF_QEMU
    // File-backed, page-aligned DMA buffers for 32-sector READ(10).
    alignas(4096) TD chain[256];
    alignas(4096) uint8_t burst_buffer[16384];
#endif
};
// File-backed, owned by the loaded image, never heap-allocated.
__attribute__((section(".data.usb"))) DMA dma[MAX] = {};
struct Device {
    input::Device hid{};
    input::ReportState reports{};
    uint8_t address{}, ep0{8}, toggle{};
    uint32_t due{};
    bool connected{}, low{};
#ifdef HB_BOOT_STORAGE_QEMU
    adapters::Inspection inspection{};
    bool storage_seen{};
#ifdef HB_BOOT_HANDOFF_QEMU
    storage::Cursor cursor{};
    uint8_t catalog_hash[32]{};
#endif
#endif
};
struct Hub {
    hub::Endpoint ep{};
    hub::Descriptor desc{};
    uint8_t toggle{};
    uint32_t due{};
    bool active{};
};
struct Root {
    Device device{};
    Hub hub{};
    Device children[hub::max_ports]{};
};
struct Controller {
    uint32_t pci{};
    uint16_t io{};
    uint16_t frame{};
    uint32_t ms{};
    bool active{};
    Root ports[2]{};
};
__attribute__((section(".data.usb"))) Controller hosts[MAX] = {};
unsigned count __attribute__((section(".data.usb"))) = 0;
extern "C" char atv_image_end;

inline void barrier() { asm volatile("" ::: "memory"); }
inline uint16_t in16(uint16_t p) { uint16_t v; asm volatile("inw %1,%0":"=a"(v):"Nd"(p)); return v; }
inline uint32_t in32(uint16_t p) { uint32_t v; asm volatile("inl %1,%0":"=a"(v):"Nd"(p)); return v; }
inline void out16(uint16_t p,uint16_t v) { asm volatile("outw %0,%1"::"a"(v),"Nd"(p):"memory"); }
inline void out32(uint16_t p,uint32_t v) { asm volatile("outl %0,%1"::"a"(v),"Nd"(p):"memory"); }
inline uint32_t phys(const volatile void* p) { return uint32_t(reinterpret_cast<uintptr_t>(p)); }
inline uint32_t readpci(uint32_t dev, unsigned reg) {
    out32(0xCF8, dev | (reg & 0xFCu)); return in32(0xCFC);
}
inline void writepci16(uint32_t dev, unsigned reg, uint16_t data) {
    out32(0xCF8, dev | (reg & 0xFCu)); out16(uint16_t(0xCFC + (reg & 2u)), data);
}
inline unsigned port_reg(const Controller& c, unsigned port) { return c.io + PORT + port * 2; }
uint32_t now(Controller& c) {
    unsigned frame = in16(c.io + FRNUM) & 0x7FFu;
    c.ms += (frame - c.frame) & 0x7FFu;
    c.frame = uint16_t(frame);
    return c.ms;
}
bool wait(Controller& c, unsigned ms) {
    uint32_t begin = now(c);
    for (unsigned spins = 0; spins < 3000000; ++spins) {
        if (uint32_t(now(c) - begin) >= ms) return true;
        if (in16(c.io + STS) & (HALTED | 0x18)) return false;
        asm volatile("pause");
    }
    return false;
}
bool stop(Controller& c) {
    out16(c.io + CMD, 0);
    for (unsigned spins = 0; spins < 100000; ++spins)
        if (in16(c.io + STS) & HALTED) return true;
    return false;
}
void disable(Controller& c) {
    // Disable bus mastering even if the controller does not acknowledge stop.
    stop(c);
    writepci16(c.pci, 4, uint16_t(readpci(c.pci, 4)) & ~4u);
    c.active = false;
    for (auto& root : c.ports) root = {};
}

bool dma_valid(const atv_boot_info& info, uint32_t args) {
    uint32_t cr0; asm volatile("mov %%cr0,%0":"=r"(cr0));
    if (cr0 & 0x80000000u) return false; // no assumed virtual-to-physical mappings
#ifdef HB_BOOT_MELLIVORA
    // The guarded Mellivora trampoline exclusively reserves 1..52 MiB.
    // Fixed USB blob lives in a disjoint reserved part of the kernel window.
    (void)info;(void)args;
    const volatile uint32_t* boot=reinterpret_cast<volatile uint32_t*>(0x007f0000);
    const uint32_t base=0x004d0000u,end=phys(&atv_image_end);
    return boot[11]==0x31565441u&&boot[17]==0x4b4f3156u&&
        boot[8]&&boot[8]<=base-0x100000u&&end>base&&end<=0x00500000u&&
        phys(dma)>=base&&phys(dma)<=end-sizeof dma&&!(phys(dma)&4095u);
#else
    uint32_t end = phys(&atv_image_end);
    if (info.kernel_addr != 0x100000u || end <= info.kernel_addr ||
        info.kernel_bytes < end - info.kernel_addr ||
        !atv_ram_range(info.kernel_addr, info.kernel_bytes) ||
        phys(dma) < info.kernel_addr || phys(dma) > end - sizeof dma ||
        (phys(dma) & 4095u) || !atv_map_metadata_valid(&info))
        return false;
    uint32_t image_end = info.kernel_addr + info.kernel_bytes;
    if ((args < image_end && info.kernel_addr < args + ATV_BOOTARGS_MIN) ||
        (info.map_addr < image_end && info.kernel_addr < info.map_addr + info.map_bytes))
        return false;
    // Only accept a loader-owned EFI descriptor that contains the image.
    // No guesses about allocatable RAM or DMA addresses outside the image.
    const auto* map = reinterpret_cast<const uint8_t*>(info.map_addr);
    auto le32 = [](const uint8_t* p) {
        return uint32_t(p[0]) | uint32_t(p[1]) << 8 |
               uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
    };
    bool covered = false;
    for (unsigned off = 0; off < info.map_bytes; off += info.map_stride) {
        const uint8_t* p = map + off;
        uint32_t kind = le32(p), lo = le32(p + 8), pages = le32(p + 24);
        if (le32(p + 12)) continue; // above 4 GiB, cannot overlap image
        if (le32(p + 28) || !pages || pages > 0x100000u || (lo & 4095u))
            return false;
        uint64_t hi = uint64_t(lo) + uint64_t(pages) * 4096u;
        if (lo < image_end && hi > info.kernel_addr) {
            if (kind != 1 && kind != 2) return false;
            if (lo <= info.kernel_addr && hi >= image_end) {
                if (covered) return false;
                covered = true;
            } else return false;
        }
    }
    return covered;
#endif
}

bool enable(unsigned i, uint32_t pci) {
    auto& c = hosts[i]; auto& m = dma[i];
    uint32_t bar = readpci(pci, 0x20);
    // I/O BAR4 only; do not probe/reassign BARs. Legacy SMI must be disabled.
    if (!(bar & 1u) || (bar & 0xFFFF0000u) || (bar & 0x1Eu) ||
        (bar & ~0x1Fu) < 0x1000u || (bar & ~0x1Fu) > 0xFFE0u ||
        (readpci(pci, 0xC0) & 0x00BFu)) return false;
    c.pci = pci; c.io = uint16_t(bar & ~0x1Fu);
    for (unsigned j = 0; j < i; ++j)
        if (hosts[j].active && hosts[j].io == c.io) return false;
    // I/O access without bus mastering until the controller has stopped.
    writepci16(pci, 4, uint16_t(readpci(pci, 4) | 1u) & ~4u);
    if (!stop(c)) return false;
    out16(c.io + INTR, 0);
    out16(c.io + CMD, 2); // host controller reset
    bool reset = false;
    for (unsigned n = 0; n < 100000; ++n)
        if (!(in16(c.io + CMD) & 2)) { reset = true; break; }
    if (!reset || !stop(c)) return false;
    m.qh.head = END; m.qh.element = END;
    m.td.next = END; m.td.status = 0;
    for (unsigned f = 0; f < 1024; ++f) m.frame[f] = phys(&m.qh) | 2;
    barrier();
    out16(c.io + STS, 0x1F);
    out16(c.io + FRNUM, 0);
    out32(c.io + FLBASE, phys(m.frame));
    writepci16(pci, 4, uint16_t(readpci(pci, 4) | 5u));
    c.frame = 0; c.ms = 0;
    out16(c.io + CMD, RUN | 0x40u); // configure flag, no interrupts
    c.active = true;
    if (!wait(c, 2)) { disable(c); return false; }
    return true;
}

// Single transaction per QH. Unlink, wait two frames
// before recycling any descriptor/buffer. Stop & disable DMA on failure
// to observe a running frame clock.
int packet(unsigned h, const Device& dev, uint8_t pid, uint8_t address,
           uint8_t ep, unsigned toggle, uint8_t* data, unsigned len, unsigned timeout) {
    auto& c = hosts[h]; auto& m = dma[h];
    if (!c.active || len > sizeof m.buffer || address > 127 || ep > 15) return -1;
    if (pid != IN) for (unsigned i = 0; i < len; ++i) m.buffer[i] = data[i];
    else for (unsigned i = 0; i < len; ++i) m.buffer[i] = 0;
    m.td.next = END;
    m.td.token = pid | (uint32_t(address) << 8) | (uint32_t(ep) << 15) |
                 (uint32_t(toggle & 1u) << 19) | ((len ? len - 1 : 0x7FFu) << 21);
    m.td.buffer = phys(m.buffer);
    m.td.status = ACTIVE | (3u << 27) | (dev.low ? 1u << 26 : 0) | 0x7FFu;
    barrier();
    m.qh.element = phys(&m.td);
    uint32_t before = now(c);
    for (unsigned spins = 0; spins < 3000000; ++spins) {
        if (!(m.td.status & ACTIVE) || uint32_t(now(c) - before) >= timeout) break;
        if (in16(c.io + STS) & (HALTED | 0x18)) break;
        asm volatile("pause");
    }
    m.qh.element = END;
    barrier();
    if (!wait(c, 2)) { disable(c); return -1; }
    uint32_t status = m.td.status;
    if (status & (FAILED | ACTIVE)) return status & ACTIVE ? -2 : -1;
    unsigned actual = ((status & 0x7FFu) + 1u) & 0x7FFu;
    if (actual > len) { disable(c); return -1; }
    if (pid == IN) for (unsigned i = 0; i < actual; ++i) data[i] = m.buffer[i];
    return int(actual);
}

int control(unsigned h, Device& dev, uint8_t type, uint8_t request,
            uint16_t value, uint16_t index, uint8_t* data, uint16_t len) {
    if (len > 512 || (len && !(type & 0x80))) return -1;
    uint8_t setup[8] = {type, request, uint8_t(value), uint8_t(value >> 8),
                        uint8_t(index), uint8_t(index >> 8), uint8_t(len), uint8_t(len >> 8)};
    if (packet(h, dev, SETUP, dev.address, 0, 0, setup, 8, 50) != 8) return -1;
    unsigned done = 0, toggle = 1;
    while (done < len) {
        unsigned want = len - done;
        if (want > dev.ep0) want = dev.ep0;
        int got = packet(h, dev, IN, dev.address, 0, toggle, data + done, want, 50);
        if (got < 0) return -1;
        done += unsigned(got); toggle ^= 1;
        if (unsigned(got) < want) break;
    }
    if (packet(h, dev, (type & 0x80) ? OUT : IN, dev.address, 0, 1,
               nullptr, 0, 50) != 0) return -1;
    return int(done);
}
#ifdef HB_BOOT_STORAGE_QEMU
struct StorageContext { unsigned host; Device* device; };
int bulk(void* context,bool in,unsigned ep,unsigned toggle,uint8_t* data,unsigned n) {
    auto& ctx=*static_cast<StorageContext*>(context);
    return packet(ctx.host,*ctx.device,in?IN:OUT,ctx.device->address,
                  uint8_t(ep),toggle,data,n,50);
}
#ifdef HB_BOOT_HANDOFF_QEMU
int bulk_burst(void* context,unsigned ep,unsigned toggle,uint8_t* data,unsigned len){
    auto& ctx=*static_cast<StorageContext*>(context);
    unsigned h=ctx.host;auto& c=hosts[h];auto& m=dma[h];auto& d=*ctx.device;
    if(!c.active||d.low||!data||!ep||ep>15||!d.address||d.address>127||
       !len||len>sizeof m.burst_buffer||(len&63u))return -1;
    unsigned n=len/64;
    for(unsigned i=0;i<n;++i){
        auto& t=m.chain[i];
        t.next=i+1==n?END:phys(&m.chain[i+1])|4u;
        t.token=IN|(uint32_t(d.address)<<8)|(ep<<15)|
            (((toggle+i)&1u)<<19)|(63u<<21);
        t.buffer=phys(m.burst_buffer+i*64);
        // Short packet detection ensures truncated data cannot consume CSW.
        t.status=ACTIVE|(3u<<27)|(1u<<29)|0x7ffu;
    }
    barrier();m.qh.element=phys(m.chain);
    uint32_t start=now(c);
    for(unsigned spins=0;spins<12000000;++spins){
        if(!(m.chain[n-1].status&ACTIVE))break;
        if(uint32_t(now(c)-start)>=250||(in16(c.io+STS)&(HALTED|0x18)))break;
        asm volatile("pause");
    }
    m.qh.element=END;barrier();
    if(!wait(c,2)){disable(c);return -1;}
    for(unsigned i=0;i<n;++i){
        uint32_t status=m.chain[i].status;
        if((status&(FAILED|ACTIVE))||((status&0x7ffu)+1u)!=64)return -1;
    }
    for(unsigned i=0;i<len;++i)data[i]=m.burst_buffer[i];
    return int(len);
}
bool sectors(void* context,uint32_t lba,unsigned count,uint8_t* dest,unsigned capacity){
    return static_cast<storage::Reader*>(context)->read_blocks(lba,count,dest,capacity);
}
#endif
bool sector(void* context,uint32_t lba,uint8_t (&data)[512]) {
    return static_cast<storage::Reader*>(context)->read(lba,data);
}
#endif
// The caller has reset exactly one port and guarantees other address-zero
// devices are isolated. Unconfigured or failed devices are disabled by the
// caller before the next reset, even if SET_ADDRESS itself failed.
bool enumerate_device(unsigned h, Device& d, uint8_t address, Hub* parent_hub) {
    auto& c = hosts[h];
    uint8_t desc[512];
    if (!address || control(h, d, 0x80, 6, 0x0100, 0, desc, 8) != 8 ||
        desc[0] != 18 || desc[1] != 1) return false;
    unsigned max = desc[7];
    if (max != 8 && (d.low || (max != 16 && max != 32 && max != 64))) return false;
    d.ep0 = uint8_t(max);
    if (control(h, d, 0, 5, address, 0, nullptr, 0) != 0 ||
        !wait(c, 4)) return false;
    d.address = address;
    if (control(h, d, 0x80, 6, 0x0100, 0, desc, 18) != 18 ||
        desc[0] != 18 || desc[1] != 1 || !desc[17]) return false;
    uint16_t vendor = hub::le16(desc+8), product = hub::le16(desc+10);
    bool is_hub = desc[4] == 9;
    // Only full-speed, single-tier external hubs and boot HID / Apple IR.
    if (is_hub) {
        if (!parent_hub || d.low || desc[5] || desc[6]) return false;
    } else if (desc[4] != 0 && desc[4] != 3) return false;
    if (control(h, d, 0x80, 6, 0x0200, 0, desc, 9) != 9 ||
        desc[0] != 9 || desc[1] != 2) return false;
    unsigned total = hub::le16(desc+2);
    if (total < 9 || total > sizeof desc ||
        control(h, d, 0x80, 6, 0x0200, 0, desc, uint16_t(total)) != int(total)) return false;
    if (is_hub) {
        hub::Endpoint ep;
        if (!hub::select(desc, total, ep) ||
            control(h, d, 0, 9, ep.config, 0, nullptr, 0) != 0) return false;
        int n = control(h, d, 0xA0, 6, 0x2900, 0, desc, 64);
        hub::Descriptor info;
        if (n < 0 || !hub::descriptor(desc, unsigned(n), info) ||
            ep.packet < hub::bitmap_bytes(info.ports)) return false;
        parent_hub->ep = ep;
        parent_hub->desc = info;
        return true;
    }
#ifdef HB_BOOT_STORAGE_QEMU
    storage::Endpoint storage_ep;
    // Direct root-port, full-speed, single-interface BOT only. Do not
    // configure storage in the physical or existing emulator images.
    if(parent_hub && !d.low && storage::select(desc,total,storage_ep)) {
        if(control(h,d,0,9,storage_ep.config,0,nullptr,0)!=0) return false;
        StorageContext context{h,&d};
        storage::Reader reader(storage_ep,bulk,&context);
        d.storage_seen=true;
        d.inspection.media=adapters::Media::rejected;
#ifdef HB_BOOT_HANDOFF_QEMU
        if(reader.open()) {
            uint8_t raw[512];
            payload::Catalog catalog;
            if(reader.read(0,raw)&&payload::catalog(raw,reader.sectors(),catalog)) {
                d.inspection.media=adapters::Media::catalog;
                for(unsigned i=0;i<4;++i)
                    if(catalog.targets[i].present)d.inspection.targets[i]=adapters::Result::available;
                for(unsigned i=0;i<32;++i)d.catalog_hash[i]=catalog.digest[i];
            }
        }
        d.cursor=reader.cursor();
#else
        if(reader.open()) d.inspection=adapters::inspect(sector,&reader,reader.sectors());
#endif
        return c.active;
    }
#endif
    input::Device hid;
    if (!input::select_hid(desc, total, vendor, product, d.low, hid)) return false;
    if (control(h, d, 0, 9, hid.config, 0, nullptr, 0) != 0) return false;
    if (hid.kind != Kind::infrared &&
        control(h, d, 0x21, 0x0B, 0, hid.interface, nullptr, 0) != 0) return false;
    d.hid = hid;
    d.toggle = 0;
    d.due = now(c);
    return true;
}

bool hub_feature(unsigned h, Root& root, unsigned port, unsigned feature, bool set) {
    if (!port || port > root.hub.desc.ports) return false;
    return control(h, root.device, 0x23, set ? 3 : 1, uint16_t(feature),
                   uint16_t(port), nullptr, 0) == 0;
}
bool hub_port_status(unsigned h, Root& root, unsigned port, hub::PortStatus& s) {
    uint8_t data[4];
    return port && port <= root.hub.desc.ports &&
        control(h, root.device, 0xA3, 0, 0, uint16_t(port), data, 4) == 4 &&
        hub::status(data, 4, s);
}
bool clear_changes(unsigned h, Root& root, unsigned port, uint16_t changes) {
    for (unsigned bit = 0; bit < 5; ++bit)
        if ((changes & (1u << bit)) && !hub_feature(h, root, port, 16+bit, false))
            return false;
    return true;
}
bool hub_healthy(unsigned h, Root& root) {
    uint8_t data[4];
    // Local power loss or over-current (including a latched change) is
    // a reason to disengage the entire hub, never power-cycle it blindly.
    return control(h, root.device, 0xA0, 0, 0, 0, data, 4) == 4 &&
           !(hub::le16(data) & 3) && !(hub::le16(data+2) & 3);
}
bool pause_ms(Controller& c, unsigned ms) {
    while (ms) {
        unsigned slice = ms > 20 ? 20 : ms;
        if (!wait(c, slice)) return false;
        ms -= slice;
    }
    return true;
}
bool isolate_child(unsigned h, Root& root, unsigned p) {
    // Clear PORT_ENABLE, not PORT_POWER: unsupported devices stay
    // electrically isolated from USB traffic until a physical reconnect.
    root.children[p-1] = {};
    return hub_feature(h, root, p, hub::port_enable, false);
}

// Called on initial scan or a new connection. False means the hub can no
// longer be trusted to isolate address-zero traffic; the root is disabled.
bool attach_child(unsigned h, unsigned r, unsigned p, hub::PortStatus s) {
    auto& c = hosts[h]; auto& root = c.ports[r];
    auto& d = root.children[p-1];
    d = {};
    if (hub::unsafe(s) || !clear_changes(h, root, p, s.change)) return false;
    if (!(s.status & hub::connected)) return true;
    if (!hub::usable(s)) return isolate_child(h, root, p);
    if ((s.status & hub::enabled) &&
        !hub_feature(h, root, p, hub::port_enable, false)) return false;
    // Debounce in bounded slices, then check position, power and speed again.
    if (!pause_ms(c, 100) || !hub_port_status(h, root, p, s) || hub::unsafe(s))
        return false;
    if (s.change & 1) return isolate_child(h, root, p); // leave change pending
    if (!hub::usable(s) || (s.status & hub::resetting))
        return isolate_child(h, root, p);
    if (!hub_feature(h, root, p, hub::port_reset, true) || !pause_ms(c, 50))
        return false;
    for (unsigned n = 0; n < 5; ++n) {
        if (!hub_port_status(h, root, p, s) || hub::unsafe(s)) return false;
        if (!(s.status & hub::resetting)) break;
        if (!pause_ms(c, 10)) return false;
    }
    if (s.change & 1) return isolate_child(h, root, p);
    if (!clear_changes(h, root, p, s.change)) return false;
    if (!hub::usable(s) || !(s.status & hub::enabled) ||
        (s.status & hub::resetting)) return isolate_child(h, root, p);
    d.connected = true;
    d.low = (s.status & hub::low_speed) != 0;
    if (!enumerate_device(h, d, hub::child_address(r,p), nullptr))
        return isolate_child(h, root, p);
    return true;
}
bool setup_hub(unsigned h, unsigned r) {
    auto& c = hosts[h]; auto& root = c.ports[r];
    auto& u = root.hub;
    if (!hub_healthy(h, root)) return false;
    for (unsigned p = 1; p <= u.desc.ports; ++p)
        if (u.desc.power_mode != 2 && !hub_feature(h, root, p, hub::port_power, true))
            return false;
    if (!pause_ms(c, u.desc.delay_ms > 20 ? u.desc.delay_ms : 20)) return false;
    // Quiesce every downstream port before resetting any individual child.
    // This prevents collisions if the previous loader left ports enabled.
    for (unsigned p = 1; p <= u.desc.ports; ++p) {
        hub::PortStatus s;
        if (!hub_port_status(h, root, p, s) || hub::unsafe(s)) return false;
        if ((s.status & hub::enabled) && !isolate_child(h, root, p)) return false;
    }
    for (unsigned p = 1; p <= u.desc.ports; ++p) {
        hub::PortStatus s;
        if (!hub_port_status(h, root, p, s) || !attach_child(h, r, p, s)) return false;
    }
    u.active = true;
    u.due = now(c);
    return true;
}
void isolate_root(Controller& c, unsigned p) {
    if (c.active) out16(port_reg(c,p), 0x000A);
    c.ports[p] = {};
    c.ports[p].device.connected = c.active && (in16(port_reg(c,p)) & 1u);
}
bool enumerate(unsigned h, unsigned p) {
    auto& c = hosts[h]; auto& root = c.ports[p];
    unsigned port = port_reg(c,p);
    root = {};
    auto& d = root.device;
    d.connected = (in16(port) & 1) != 0;
    if (!d.connected) return false;
    out16(port, 0x0200); // reset, keep disabled
    if (!wait(c, 50)) { isolate_root(c,p); return false; }
    out16(port, 0);
    if (!wait(c, 10)) { isolate_root(c,p); return false; }
    out16(port, 0x000E);
    if (!wait(c, 10) || (in16(port)&5) != 5) { isolate_root(c,p); return false; }
    d.low = (in16(port) & 0x100) != 0;
    if (!enumerate_device(h, d, uint8_t(p+1), &root.hub) ||
        (root.hub.desc.ports && !setup_hub(h,p))) {
        isolate_root(c,p);
        return false;
    }
    return true;
}

bool poll_hub(unsigned h, unsigned r) {
    auto& c = hosts[h]; auto& root = c.ports[r]; auto& u = root.hub;
    if (int32_t(now(c) - u.due) < 0) return true;
    uint8_t data[64];
    int got = packet(h, root.device, IN, root.device.address, u.ep.number,
                     u.toggle, data, u.ep.packet, 2);
    u.due = now(c) + u.ep.interval;
    if (got == -2) return true; // NAK: no topology change
    if (got < 0) return false;
    u.toggle ^= 1;
    uint16_t changed;
    if (!hub::bitmap(data, unsigned(got), u.desc.ports, changed)) return false;
    if ((changed & 1) && !hub_healthy(h, root)) return false;
    for (unsigned p = 1; p <= u.desc.ports; ++p) {
        if (!(changed & (1u << p))) continue;
        hub::PortStatus s;
        if (!hub_port_status(h, root, p, s) || hub::unsafe(s)) return false;
        auto& d = root.children[p-1];
        if (s.change & 1) {
            if (!attach_child(h,r,p,s)) return false;
        } else {
            // Loss of enable is an error, not a license to reset repeatedly.
            if (!clear_changes(h,root,p,s.change)) return false;
            if (d.connected && (!hub::usable(s) || !(s.status & hub::enabled)) &&
                !isolate_child(h,root,p)) return false;
        }
    }
    return true;
}

bool poll_device(unsigned h, Device& d, Key& event) {
    auto& c = hosts[h];
    if (!c.active || d.hid.kind == Kind::none || int32_t(now(c) - d.due) < 0)
        return false;
    uint8_t data[64];
    int got = packet(h,d,IN,d.address,d.hid.endpoint,d.toggle,data,d.hid.packet,2);
    d.due = now(c) + d.hid.interval;
    if (got >= 0) {
        d.toggle ^= 1;
        return input::report(d.hid.kind,d.reports,data,size_t(got),now(c),event);
    }
    if (got == -1) d.hid = {}; // STALL/error: reconnect to retry
    return false;
}

void status_update(Status& status) {
    status.controllers = status.keyboards = status.mice = status.receivers = status.hubs = 0;
#ifdef HB_BOOT_STORAGE_QEMU
    status.storage={};
    status.storage_count=0;
#endif
    auto add = [&status](const Device& d) {
#ifdef HB_BOOT_STORAGE_QEMU
        if(d.storage_seen) {
            ++status.storage_count;
            status.storage=d.inspection;
        }
#endif
        switch (d.hid.kind) {
        case Kind::keyboard: ++status.keyboards; break;
        case Kind::mouse: ++status.mice; break;
        case Kind::infrared: ++status.receivers; break;
        default: break;
        }
    };
    for (unsigned h = 0; h < count; ++h) if (hosts[h].active) {
        ++status.controllers;
        for (auto& root : hosts[h].ports) {
            add(root.device);
            if (root.hub.active) {
                ++status.hubs;
                for (unsigned p = 0; p < root.hub.desc.ports; ++p) add(root.children[p]);
            }
        }
    }
#ifdef HB_BOOT_STORAGE_QEMU
    if(status.storage_count>1) {
        status.storage={};
        status.storage.media=adapters::Media::rejected;
    }
#endif
}
}

bool start(const atv_boot_info& info, uint32_t args, Status& status) {
    status = {};
    if (!dma_valid(info, args)) return false;
    status.dma_safe = true;
#ifdef HB_BOOT_HANDOFF_QEMU
    status.handoff_research=true;
#endif
    count = 0;
#ifdef HB_BOOT_QEMU
    // PIIX3/PIIX4 emulator only, bus 0.
    for (unsigned slot = 0; slot < 32 && count < MAX; ++slot)
        for (unsigned fn = 0; fn < 8 && count < MAX; ++fn) {
            uint32_t pci = 0x80000000u | slot << 11 | fn << 8;
            uint32_t id = readpci(pci, 0);
            if ((id == 0x70208086u || id == 0x71128086u) &&
                (readpci(pci, 8) >> 8) == 0x0C0300u && enable(count, pci)) ++count;
        }
#else
    // Intel ICH7 Apple TV companion controllers only. No EHCI routing writes.
    for (unsigned fn = 0; fn < 4; ++fn) {
        uint32_t pci = 0x80000000u | 0x1Du << 11 | fn << 8;
        if (readpci(pci, 0) == ((0x27C8u + fn) << 16 | 0x8086u) &&
            (readpci(pci, 8) >> 8) == 0x0C0300u && enable(count, pci)) ++count;
    }
#endif
    for (unsigned h = 0; h < count; ++h) {
        if (!hosts[h].active) continue;
        for (unsigned p = 0; p < 2; ++p) out16(port_reg(hosts[h],p), 0x000A);
        for (unsigned p = 0; p < 2 && hosts[h].active; ++p) enumerate(h,p);
    }
    status_update(status);
    return status.controllers != 0;
}

bool poll(Key& event, Status& status) {
    bool found = false;
    for (unsigned h = 0; h < count; ++h) {
        auto& c = hosts[h];
        if (!c.active) continue;
        if (in16(c.io + STS) & (HALTED | 0x18)) { disable(c); continue; }
        for (unsigned p = 0; p < 2 && c.active; ++p) {
            auto& root = c.ports[p];
            uint16_t port = in16(port_reg(c,p));
            bool connected = (port & 1u) != 0;
            if ((port & 2u) || connected != root.device.connected) {
                if (connected) enumerate(h,p);
                else isolate_root(c,p);
                continue;
            }
            if (root.hub.active) {
                if (!poll_hub(h,p)) { isolate_root(c,p); continue; }
                for (unsigned child = 0; child < root.hub.desc.ports && !found; ++child)
                    found = poll_device(h,root.children[child],event);
            } else if (!found) found = poll_device(h,root.device,event);
        }
    }
    status_update(status);
    return found;
}
#ifdef HB_BOOT_HANDOFF_QEMU
bool confirm(const atv_boot_info& info,uint32_t args,unsigned target,Status& status){
    using adapters::Result;
    if(target>3||status.storage_count!=1||status.storage.media!=adapters::Media::catalog||
       status.storage.targets[target]!=Result::available)return false;
    for(unsigned h=0;h<count;++h){
        auto& c=hosts[h];if(!c.active)continue;
        for(unsigned p=0;p<2;++p){
            auto& d=c.ports[p].device;
            if(!d.storage_seen||d.inspection.media!=adapters::Media::catalog)continue;
            auto stable=[&](){return c.active&&(in16(port_reg(c,p))&7u)==5u;};
            StorageContext context{h,&d};
            storage::Reader reader(d.cursor,bulk,&context,bulk_burst);
            uint8_t raw[512];payload::Catalog catalog;native::Prepared prepared;
            bool verified=stable()&&reader.read(0,raw)&&
                payload::catalog(raw,reader.sectors(),catalog)&&
                payload::equal(catalog.digest,d.catalog_hash,32)&&
                native::prepare(info,args,target,catalog.targets[target],sector,&reader,prepared,sectors)&&stable();
            d.cursor=reader.cursor();
            if(!verified){
                d.inspection.targets[target]=Result::invalid;
                status_update(status);return false;
            }
            // No descriptor or old image may be overwritten until every
            // controller has stopped and PCI bus mastering reads back off.
            bool safe=true;
            for(unsigned i=0;i<count;++i){
                auto& host=hosts[i];
                if(host.active&&!stop(host))safe=false;
                writepci16(host.pci,4,uint16_t(readpci(host.pci,4))&~4u);
                if(readpci(host.pci,4)&4u)safe=false;
                host.active=false;
            }
            if(!safe){
                status_update(status);
                return false;
            }
            native::launch(target,info,args,prepared);
        }
    }
    return false;
}
#endif

}
