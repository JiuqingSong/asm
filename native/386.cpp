#include "cpu.h"
#include <cstdio>
#include <string>
#include <cstring>
#include <limits>
#include <stdexcept>

// 386/486 扩展：32 位寄存器、两级分页、VM86、宽栈及 0F 操作码。
namespace asm86 {
uint32_t Cpu::r32(int i) const { return r[i] | (uint32_t(upperR[i]) << 16); }

void Cpu::r32(int i, uint32_t value) { r[i] = uint16_t(value); upperR[i] = uint16_t(value >> 16); }

uint32_t Cpu::eflags() const { return flags | upperFlags; }

void Cpu::setEflags(uint32_t value) {
    setFlags(uint16_t(value));
    upperFlags = value & (model >= CpuModel::I486 ? 0x270000u : supports386() ? 0x30000u : 0);
}

uint32_t Cpu::fetch32() { return fetchWide(4); }

void Cpu::writeDword(uint32_t address, uint32_t value) { writeWord(address, uint16_t(value)); writeWord(address + 2, uint16_t(value >> 16)); }
template<bool Operand>
uint32_t Cpu::translatePage(uint32_t address, bool write, std::conditional_t<Operand, bool*, bool> access) {
    // 线性地址拆成 10 位页目录索引、10 位页表索引、12 位页内偏移；仅支持 4 KiB 页。
    if (!supports386() || !(msw & 0x80000000u)) {
        if constexpr (Operand) *access = true;
        // 分页关闭：缓存恒等映射，供 hostAddress 直接访问宿主内存。
        if (supports386()) {
            if (tlbStale()) flushTlb();
            if (tlbEntry(address).key != tlbKey(address)) fillTlb(address, address & 0xfffff000u, 0x46);
        }
        return address;
    }

    // 标量/操作数两种模板避免热路径不必要的输出参数；操作数版本还报告能否复用连续映射。
    bool supervisor = false;
    if constexpr (!Operand) supervisor = access;
    const bool user = !supervisor && (cpl == 3 || virtual8086());

    // TLB 命中且本次访问的权限、D 位都已满足时直接返回；其余情况走完整页表遍历，
    // 由遍历产生精确的 #PF 并更新 A/D 位。外部直接改写 CR3/CR0、A20、MMIO 窗口或内存钩子时整体失效。
    if (tlbStale()) flushTlb();
    const auto& entry = tlbEntry(address);
    if (entry.key == tlbKey(address)) {
        const unsigned bits = entry.bits;
        bool allowed = !user || ((bits & 4) && (!write || (bits & 2)));
        if (write && allowed) allowed = (bits & 0x40) &&
            (user || model < CpuModel::I486 || !(msw & 0x10000) || (bits & 2));
        if (allowed) {
            if constexpr (Operand) *access = true;
            return entry.frame | (address & 4095);
        }
    }

    auto missing = [&](bool present) {
        cr2 = address; fault(14, (present ? 1 : 0) | (write ? 2 : 0) | (user ? 4 : 0));
    };
    auto directory = (cr3 & 0xfffff000u) + (address >> 22) * 4;

    // PDE/PTE 的 P、R/W、U/S 联合决定访问权限；成功访问还要更新 A/D 位。
    bool ordinary = false;
    if constexpr (Operand) ordinary = !onWrite && (!mmioWrite || mmioRead) && physicalRam(directory, 4);
    auto pde = readDword(directory);
    if (!(pde & 1)) missing(false);
    auto table = (pde & 0xfffff000u) + ((address >> 12) & 1023) * 4;
    if constexpr (Operand) ordinary = ordinary && physicalRam(table, 4);
    auto pte = readDword(table);
    if (!(pte & 1)) missing(false);
    if (user && (!(pde & pte & 4) || (write && !(pde & pte & 2)))) missing(true);
    if (write && !user && model >= CpuModel::I486 && (msw & 0x10000) && !(pde & pte & 2)) missing(true);
    if constexpr (Operand) *access = ordinary;
    if (!(pde & 0x20)) writeDword(directory, pde | 0x20);
    auto updated = pte | 0x20 | (write ? 0x40 : 0);
    if (updated != pte) writeDword(table, updated);
    // 只有完整通过权限检查的遍历才填入 TLB；产生 #PF 的访问不会留下条目。
    // 页表位于 MMIO 时每次访问都重新遍历：MMIO 读取可能中途改写页表，必须立即生效。
    const auto frame = pte & 0xfffff000u;
    if (physicalRam(directory, 4) && physicalRam(table, 4)) fillTlb(address, frame, uint8_t((pde & pte & 6) | (updated & 0x40)));
    return frame | (address & 4095);
}

void Cpu::fillTlb(uint32_t linear, uint32_t frame, uint8_t bits) {
    // 写观察器或只写 MMIO 可能在一次访问中途改写页表；目标页含 MMIO 时须逐字节走总线。两者都不缓存。
    if (onWrite || (mmioWrite && !mmioRead)) return;
    auto* host = physicalRam(frame, 4096);
    if (!host) return;
    tlbEntry(linear) = {tlbKey(linear), const_cast<uint8_t*>(host), frame, bits};
}

void Cpu::flushTlb() {
    // 递增代号即可让所有条目失效；代号回绕时才真正清零。
    if (++tlbGeneration == 0) { for (auto& entry : tlb) entry.key = 0; tlbGeneration = 1; }
    tlbCr3 = cr3; tlbMsw = msw & 0x80010000u; tlbMmioStart = mmioStart; tlbMmioEnd = mmioEnd;
    tlbA20 = a20; tlbHooks = memoryHooks(); tlbMemory = mem.data();
}

uint32_t Cpu::translate(uint32_t address, bool write, bool supervisor) {
    return translatePage<false>(address, write, supervisor);
}

bool Cpu::translateOperand(uint32_t address, unsigned size, bool write, std::array<uint32_t, 4>& physical) {
    bool stable = false;
    bool singlePage = (address & 4095) <= 4096 - size;
    physical[0] = singlePage ? translatePage<true>(address, write, &stable) : translate(address, write, false);

    // 只在本次操作数内复用页表遍历；MMIO 页表或写入观察器可能使下一字节的映射改变。
    for (unsigned i = 1; i < size; ++i)
        physical[i] = stable ? physical[0] + i : translate(address + i, write, false);
    return stable;
}

uint32_t Cpu::fetchWide(unsigned size) {
    if (ip - startIp + size <= fetchCount && ip - startIp < fetchCount) {
        uint32_t value = 0; std::memcpy(&value, fetchHost + (ip - startIp), size); ip += size; return value;
    }
    // 单页、段界限内、普通 RAM 才批量取指；否则逐字节访问以保留异常及 MMIO 顺序。
    auto linear = segmentBase(CS) + ip;
    const auto& code = segments[CS];
    if (supports386() && ip - startIp <= 15 - size && uint64_t(ip) + size - 1 <= code.limit
        && (code.access & 12) != 4 && (linear & 4095) <= 4096 - size) {
        checkSegment(CS, ip, size, false, true);
        if (auto* host = hostAddress(linear, false, userAccess())) {
            uint32_t value = 0; std::memcpy(&value, host, size); ip += size; return value;
        }
        bool stable = false;
        auto physical = translatePage<true>(linear, false, &stable);
        if (stable) {
            if (auto bytes = physicalRam(physical, size)) {
                uint32_t value = 0;
                for (unsigned i = 0; i < size; ++i) value |= uint32_t(bytes[i]) << (i * 8);
                ip += size; return value;
            }
        }
        auto value = uint32_t(readPhysical(physical)); ++ip;
        for (unsigned i = 1; i < size; ++i) value |= uint32_t(fetch8()) << (i * 8);
        return value;
    }
    uint32_t value = 0;
    for (unsigned i = 0; i < size; ++i) value |= uint32_t(fetch8()) << (i * 8);
    return value;
}

uint8_t Cpu::readLinear(uint32_t address, bool supervisor) {
    if (auto* host = hostAddress(address, false, !supervisor && userAccess())) return *host;
    return readPhysical(translate(address, false, supervisor));
}

void Cpu::writeLinear(uint32_t address, uint8_t value, bool supervisor) {
    if (auto* host = hostAddress(address, true, !supervisor && userAccess())) { *host = value; return; }
    writePhysical(translate(address, true, supervisor), value);
}

void Cpu::checkAlignment(uint32_t address, unsigned size) const {
    if (model >= CpuModel::I486 && protectedMode() && cpl == 3 && (msw & 0x40000)
        && (upperFlags & 0x40000) && (address & (size - 1))) fault(17, 0);
}

uint8_t Cpu::rbF(uint16_t seg, uint16_t off) { return readLinear((uint32_t(seg) << 4) + off); }

uint16_t Cpu::rwF(uint16_t seg, uint16_t off) { return rbF(seg, off) | (uint16_t(rbF(seg, uint16_t(off + 1))) << 8); }

void Cpu::wbF(uint16_t seg, uint16_t off, uint8_t value) { writeLinear((uint32_t(seg) << 4) + off, value); }

void Cpu::wwF(uint16_t seg, uint16_t off, uint16_t value) {
    auto base = uint32_t(seg) << 4;
    auto low = translate(base + off, true, false), high = translate(base + uint16_t(off + 1), true, false);
    writePhysical(low, uint8_t(value)); writePhysical(high, uint8_t(value >> 8));
}

uint32_t Cpu::offsetPlus(uint32_t offset, unsigned delta) const {
    return supports386() ? offset + delta : uint16_t(offset + delta);
}

uint32_t Cpu::readSegment(int segment, uint32_t offset, unsigned size) {
    if (size == 1) return rbS(segment, offset);
    if (size == 2) return rwS(segment, offset);
    if (size != 4) throw std::runtime_error("Invalid CPU memory operand size");
    checkSegment(segment, offset, size, false);
    auto base = segmentBase(segment); uint32_t value = 0;
    if (((base + offset) & 4095) <= 4092)
        if (auto* host = hostAddress(base + offset, false, userAccess())) {
            checkAlignment(base + offset, size); std::memcpy(&value, host, 4); return value;
        }
    std::array<uint32_t, 4> physical{};
    bool contiguous = translateOperand(base + offset, size, false, physical);
    checkAlignment(base + offset, size);
    if (contiguous) return readDword(physical[0]);
    for (unsigned i = 0; i < size; ++i) value |= uint32_t(readPhysical(physical[i])) << (i * 8);
    return value;
}

void Cpu::writeSegment(int segment, uint32_t offset, uint32_t value, unsigned size) {
    // 先翻译整个操作数，再写入：跨页第二页出错时不能已经改掉第一页。
    if (size == 1) { wbS(segment, offset, uint8_t(value)); return; }
    if (size == 2) { wwS(segment, offset, uint16_t(value)); return; }
    if (size != 4) throw std::runtime_error("Invalid CPU memory operand size");
    checkSegment(segment, offset, size, true);
    const auto linear = segmentBase(segment) + offset;
    if ((linear & 4095) <= 4092)
        if (auto* host = hostAddress(linear, true, userAccess())) { checkAlignment(linear, size); std::memcpy(host, &value, 4); return; }
    std::array<uint32_t, 4> physical{};
    translateOperand(segmentBase(segment) + offset, size, true, physical);
    checkAlignment(segmentBase(segment) + offset, size);
    for (unsigned i = 0; i < size; ++i) writePhysical(physical[i], uint8_t(value >> (i * 8)));
}

uint32_t Cpu::stackPointer() const {
    // 栈地址宽度由 SS.B 决定，与指令的操作数宽度独立。
    return supports386() && (segments[SS].attributes & 0x40) ? r32(SP) : r[SP];
}

void Cpu::stackPointer(uint32_t value) {
    if (supports386() && (segments[SS].attributes & 0x40)) r32(SP, value);
    else r[SP] = uint16_t(value);
}

void Cpu::pushValue(uint32_t value, unsigned size) {
    auto sp = stackPointer() - size;
    if (!supports386() || !(segments[SS].attributes & 0x40)) sp = uint16_t(sp);
    writeSegment(SS, sp, value, size); stackPointer(sp);
}

uint32_t Cpu::popValue(unsigned size) {
    auto sp = stackPointer(), value = readSegment(SS, sp, size);
    stackPointer(sp + size); return value;
}

uint32_t Cpu::readSystem(uint32_t address, unsigned size) {
    uint32_t value = 0;
    for (unsigned i = 0; i < size; ++i) value |= uint32_t(readLinear(address + i, true)) << (i * 8);
    return value;
}

void Cpu::writeSystem(uint32_t address, uint32_t value, unsigned size) {
    std::array<uint32_t, 4> physical{};
    for (unsigned i = 0; i < size; ++i) physical[i] = translate(address + i, true, true);
    for (unsigned i = 0; i < size; ++i) writePhysical(physical[i], uint8_t(value >> (i * 8)));
}

void Cpu::checkIo(uint16_t port, unsigned size) {
    // CPL/IOPL 不允许直接 I/O 时，查 386 TSS 的逐端口权限位图，任意被禁止字节都触发 #GP。
    if (!protectedMode()) return;
    if (!virtual8086() && cpl <= unsigned((flags >> 12) & 3)) return;
    if (!supports386() || !(tr.access & 8) || tr.limit < 103) fault(13, 0);
    auto base = readSystem(tr.base + 102, 2), offset = base + (unsigned(port) >> 3);
    if (offset + 1 > tr.limit) fault(13, 0);
    auto bits = readSystem(tr.base + offset, 2);
    if (bits & (((1u << size) - 1) << (port & 7))) fault(13, 0);
}

void Cpu::validateStackPush(unsigned count, unsigned size) {
    if (!supports386()) return;
    auto sp = stackPointer();
    for (unsigned n = 0; n < count; ++n) {
        sp -= size; if (!(segments[SS].attributes & 0x40)) sp = uint16_t(sp);
        checkSegment(SS, sp, size, true);
        for (unsigned i = 0; i < size; ++i) translate(segmentBase(SS) + sp + i, true, false);
    }
}

void Cpu::farReturn386(uint16_t adjustment, bool interruptReturn) {
    // RETF/IRET 根据目标特权级恢复栈；32 位 IRET 还可从 ring 0 返回 VM86 九字段栈帧。
    bool vm = virtual8086();
    if (vm && interruptReturn) requireIo();
    if (!vm && protectedMode() && interruptReturn && (flags & 0x4000)) {
        if (tr.limit < 1) fault(10, tr.selector & 0xfffc);
        taskSwitch(uint16_t(readSystem(tr.base, 2)), false, true); return;
    }
    unsigned size = operand32 ? 4 : 2, consumed = size * (interruptReturn ? 3 : 2);
    auto sp = stackPointer();
    checkSegment(SS, sp, consumed, false);
    auto at = [&](unsigned delta) {
        auto off = sp + delta; if (!(segments[SS].attributes & 0x40)) off = uint16_t(off);
        return readSegment(SS, off, size);
    };
    auto offset = at(0); auto selector = uint16_t(at(size));
    auto value = interruptReturn ? at(size * 2) : eflags();
    if (!protectedMode() || vm) {
        if (offset > 0xffff) fault(13, 0);
        stackPointer(sp + consumed + adjustment); loadSegment(CS, selector); ip = offset;
        if (interruptReturn) {
            if (vm) popFlags(uint16_t(value), cpl); else setFlags(uint16_t(value));
            if (size == 4) upperFlags = (upperFlags & 0x20000) | (value & (model >= CpuModel::I486 ? 0x250000u : 0x10000u));
        }
        return;
    }
    if (interruptReturn && size == 4 && !cpl && (value & 0x20000)) {
        checkSegment(SS, sp, 36, false);
        auto newSp = at(12);
        std::array<uint16_t, 6> selectors{};
        selectors[CS] = selector; selectors[SS] = uint16_t(at(16));
        selectors[ES] = uint16_t(at(20)); selectors[DS] = uint16_t(at(24));
        selectors[FS] = uint16_t(at(28)); selectors[GS] = uint16_t(at(32));
        setEflags(value); cpl = 3;
        for (unsigned i = 0; i < selectors.size(); ++i) loadVirtualSegment(int(i), selectors[i]);
        // 返回 VM86 时硬件忽略 EIP 高 16 位，但保留完整 ESP。
        r32(SP, newSp); ip = uint16_t(offset); return;
    }
    unsigned oldLevel = cpl, level = selector & 3;
    if (level < cpl) fault(13, selector & 0xfffc);
    auto d = codeDescriptor(selector); unsigned dpl = (d.access >> 5) & 3;
    if (d.access & 4 ? dpl > level : dpl != level) fault(13, selector & 0xfffc);
    if (!(d.access & 0x80)) fault(11, selector & 0xfffc);
    if (offset > d.limit) fault(13, 0);
    if (level > cpl) {
        checkSegment(SS, sp, consumed + adjustment + size * 2, false);
        auto newSp = at(consumed + adjustment); auto newSs = uint16_t(at(consumed + adjustment + size));
        if (!(newSs & 0xfffc)) fault(13, 0);
        auto stack = descriptor(newSs);
        if ((newSs & 3) != level || unsigned((stack.access >> 5) & 3) != level || (stack.access & 0x1a) != 0x12)
            fault(13, newSs & 0xfffc);
        if (!(stack.access & 0x80)) fault(12, newSs & 0xfffc);
        loadCode(selector, d, level); cache(SS, newSs, stack); r32(SP, newSp);
        stackPointer(stackPointer() + adjustment); nullifyData();
    } else { loadCode(selector, d, level); stackPointer(sp + consumed + adjustment); }
    ip = offset;
    if (interruptReturn) {
        popFlags(uint16_t(value), oldLevel);
        auto mask = model >= CpuModel::I486 ? 0x250000u : 0x10000u;
        if (size == 4) upperFlags = (upperFlags & ~mask) | (value & mask);
    }
}

void Cpu::taskSwitch386(uint16_t selector, bool nested, bool returning) {
    // 任务切换兼容 286/386 TSS 布局；Busy 位、backlink、NT 和 CR3 随任务一起维护。
    uint8_t vector = returning ? 10 : 13;
    if (!(selector & 0xfffc) || (selector & 4)) fault(vector, selector & 0xfffc);
    auto d = descriptor(selector, vector); unsigned type = d.access & 31;
    bool wide = type & 8, oldWide = tr.access & 8;
    if (type != unsigned(returning ? 3 : 1) && type != unsigned(returning ? 11 : 9)) fault(vector, selector & 0xfffc);
    if (!(d.access & 0x80)) fault(11, selector & 0xfffc);
    if (d.limit < (wide ? 103u : 43u)) fault(10, selector & 0xfffc);
    if (tr.limit < (oldWide ? 103u : 43u)) fault(10, tr.selector & 0xfffc);
    auto nextIp = readSystem(d.base + (wide ? 32 : 14), wide ? 4 : 2);
    auto nextFlags = readSystem(d.base + (wide ? 36 : 16), wide ? 4 : 2);
    auto nextCr3 = wide && (msw & 0x80000000u) ? readSystem(d.base + 28, 4) : cr3;
    std::array<uint32_t, 8> registers{};
    std::array<uint16_t, 6> selectors{};
    for (unsigned i = 0; i < 8; ++i) registers[i] = readSystem(d.base + (wide ? 40 + i * 4 : 18 + i * 2), wide ? 4 : 2);
    for (unsigned i = 0; i < (wide ? 6u : 4u); ++i) selectors[i] = uint16_t(readSystem(d.base + (wide ? 72 + i * 4 : 34 + i * 2), 2));
    auto nextLdt = uint16_t(readSystem(d.base + (wide ? 96 : 42), 2));
    if (wide && (readSystem(d.base + 100, 2) & 1))
        throw std::runtime_error("386 task-switch debug traps are not implemented yet");
    auto validate = [&](uint32_t address, unsigned size) {
        for (unsigned i = 0; i < size; ++i) translate(address + i, true, true);
    };
    auto old = !nested ? descriptor(tr.selector) : Descriptor{};
    validate(tr.base + (oldWide ? 32 : 14), oldWide ? 40 : 20);
    for (unsigned i = 0; i < (oldWide ? 6u : 4u); ++i) validate(tr.base + (oldWide ? 72 + i * 4 : 34 + i * 2), 2);
    if (!nested) validate(old.address + 5, 1);
    if (!returning) validate(d.address + 5, 1);
    if (nested) validate(d.base, 2);
    auto savedFlags = returning ? eflags() & ~0x4000u : eflags();
    writeSystem(tr.base + (oldWide ? 32 : 14), ip, oldWide ? 4 : 2);
    writeSystem(tr.base + (oldWide ? 36 : 16), savedFlags, oldWide ? 4 : 2);
    for (unsigned i = 0; i < 8; ++i)
        writeSystem(tr.base + (oldWide ? 40 + i * 4 : 18 + i * 2), oldWide ? r32(i) : r[i], oldWide ? 4 : 2);
    for (unsigned i = 0; i < (oldWide ? 6u : 4u); ++i) writeSystem(tr.base + (oldWide ? 72 + i * 4 : 34 + i * 2), s[i], 2);
    if (!nested) writeSystem(old.address + 5, old.access & ~2, 1);
    if (!returning) writeSystem(d.address + 5, d.access | 2, 1);
    if (nested) writeSystem(d.base, tr.selector, 2);
    tr = {selector, d.base, d.limit, uint8_t(d.access | 2)}; msw |= 8;
    ip = nextIp; setEflags(nextFlags | (nested ? 0x4000 : 0));
    for (unsigned i = 0; i < 8; ++i) r32(i, registers[i]);
    s = selectors; cr3 = nextCr3 & 0xfffff000u; flushTlb();
    taskCommitted = true; startIp = ip; cpl = virtual8086() ? 3 : selectors[CS] & 3;
    debugRegisters[7] &= ~0x155u;
    try { loadLdt(nextLdt, 10); }
    catch (const CpuFault& f) { if (f.vector == 11) fault(10, f.code); throw; }
    if (virtual8086()) {
        for (unsigned i = 0; i < selectors.size(); ++i) loadVirtualSegment(int(i), selectors[i]);
        if (ip > 0xffff) fault(13, 0);
        return;
    }
    try {
        auto cd = codeDescriptor(selectors[CS]);
        if (cd.access & 4 ? unsigned((cd.access >> 5) & 3) > cpl : unsigned((cd.access >> 5) & 3) != cpl) fault(10, selectors[CS] & 0xfffc);
        if (!(cd.access & 0x80)) fault(11, selectors[CS] & 0xfffc);
        loadCode(selectors[CS], cd, cpl); loadSegment(SS, selectors[SS]);
        for (auto seg : {ES, DS, FS, GS}) loadSegment(seg, selectors[seg]);
    } catch (const CpuFault& f) { if (f.vector == 13) fault(10, f.code); throw; }
    if (ip > segments[CS].limit) fault(13, 0);
}

uint32_t Cpu::alu32(int op, uint32_t a, uint32_t b) {
    auto carry = ((op == 2 || op == 3) && (flags & CF)) ? 1u : 0u;
    uint32_t result;
    if (op == 0 || op == 2) {
        auto wide = uint64_t(a) + b + carry; result = uint32_t(wide);
        flag(CF, wide > 0xffffffffu); flag(AF, (a ^ b ^ result) & 16);
        flag(OF, (~(a ^ b) & (a ^ result) & 0x80000000u) != 0);
    } else if (op == 3 || op == 5 || op == 7) {
        result = a - b - carry; flag(CF, uint64_t(a) < uint64_t(b) + carry);
        flag(AF, (a ^ b ^ result) & 16); flag(OF, ((a ^ b) & (a ^ result) & 0x80000000u) != 0);
    } else {
        result = op == 1 ? a | b : op == 4 ? a & b : a ^ b;
        flags &= ~(CF | OF | AF);
    }
    szp(uint16_t(result), 2); flag(ZF, !result); flag(SF, (result & 0x80000000u) != 0);
    return result;
}

uint32_t Cpu::shift32(int op, uint32_t value, unsigned count) {
    count &= 31; if (!count) return value;
    if (op == 6) op = 4;
    auto original = value; bool carry = flags & CF;
    for (unsigned i = 0; i < count; ++i) {
        auto high = value >> 31, low = value & 1;
        switch (op) {
        case 0: value = (value << 1) | high; carry = high; break;
        case 1: value = (value >> 1) | (low << 31); carry = low; break;
        case 2: value = (value << 1) | unsigned(carry); carry = high; break;
        case 3: value = (value >> 1) | (uint32_t(carry) << 31); carry = low; break;
        case 4: value <<= 1; carry = high; break;
        case 5: value >>= 1; carry = low; break;
        case 7: value = (value >> 1) | (value & 0x80000000u); carry = low; break;
        }
    }
    flag(CF, carry);
    if (count == 1) flag(OF, op == 5 ? (original >> 31) != 0 : op == 7 ? false
        : op == 1 || op == 3 ? ((value ^ (value << 1)) >> 31) != 0 : bool(value >> 31) != carry);
    if (op >= 4) { szp(uint16_t(value), 2); flag(ZF, !value); flag(SF, (value >> 31) != 0); }
    return value;
}

void Cpu::muldiv32(int op) {
    auto source = getRM(4);
    if (op == 4 || op == 5) {
        uint64_t product = op == 4 ? uint64_t(r32(AX)) * source : uint64_t(int64_t(int32_t(r32(AX))) * int32_t(source));
        r32(AX, uint32_t(product)); r32(DX, uint32_t(product >> 32));
        flag(CF | OF, op == 4 ? (product >> 32) != 0 : int64_t(product) != int64_t(int32_t(uint32_t(product)))); return;
    }
    if (!source) fault(0);
    uint64_t bits = (uint64_t(r32(DX)) << 32) | r32(AX);
    if (op == 6) {
        auto quotient = bits / source;
        if (quotient > 0xffffffffu) fault(0);
        r32(AX, uint32_t(quotient)); r32(DX, uint32_t(bits % source));
    } else {
        auto numerator = int64_t(bits), divisor = int64_t(int32_t(source));
        if (numerator == std::numeric_limits<int64_t>::min() && divisor == -1) fault(0);
        auto quotient = numerator / divisor;
        if (quotient < std::numeric_limits<int32_t>::min() || quotient > std::numeric_limits<int32_t>::max()) fault(0);
        r32(AX, uint32_t(quotient)); r32(DX, uint32_t(numerator % divisor));
    }
}

void Cpu::string386(uint8_t op) {
    // 66 控制元素宽度，67 控制 ECX/ESI/EDI 或 CX/SI/DI；REP 每个元素均可重启。
    // 6C/6D INS、6E/6F OUTS、A4/A5 MOVS、A6/A7 CMPS、AA/AB STOS、AC/AD LODS、AE/AF SCAS。
    unsigned size = op & 1 ? (operand32 ? 4 : 2) : 1;
    auto count = address32 ? r32(CX) : r[CX];
    if (rep && !count) return;
    auto si = address32 ? r32(SI) : r[SI], di = address32 ? r32(DI) : r[DI];
    int source = overrideSeg >= 0 ? overrideSeg : DS;
    auto compare = [&](uint32_t a, uint32_t b) { if (size == 4) alu32(7, a, b); else alu(7, uint16_t(a), uint16_t(b), int(size)); };
    auto delta = flags & DF ? -int(size) : int(size);
    bool moveSi = false, moveDi = false;
    switch (op & 0xfe) {
    case 0x6c: {
        checkIo(r[DX], size); checkSegment(ES, di, size, true);
        for (unsigned i = 0; i < size; ++i) translate(segmentBase(ES) + di + i, true, false);
        checkAlignment(segmentBase(ES) + di, size);
        auto value = inputPort(r[DX], size);
        writeSegment(ES, di, value, size); moveDi = true; break;
    }
    case 0x6e: {
        checkIo(r[DX], size); auto value = readSegment(source, si, size);
        outputPort(r[DX], value, size);
        moveSi = true; break;
    }
    case 0xa4: writeSegment(ES, di, readSegment(source, si, size), size); moveSi = moveDi = true; break;
    case 0xa6: compare(readSegment(source, si, size), readSegment(ES, di, size)); moveSi = moveDi = true; break;
    case 0xaa: writeSegment(ES, di, getReg(int(size), AX), size); moveDi = true; break;
    case 0xac: setReg(int(size), AX, readSegment(source, si, size)); moveSi = true; break;
    case 0xae: compare(getReg(int(size), AX), readSegment(ES, di, size)); moveDi = true; break;
    }
    if (moveSi) { if (address32) r32(SI, si + delta); else r[SI] = uint16_t(si + delta); }
    if (moveDi) { if (address32) r32(DI, di + delta); else r[DI] = uint16_t(di + delta); }
    if (rep) {
        --count;
        if (address32) r32(CX, count); else r[CX] = uint16_t(count);
        bool more = address32 ? count != 0 : uint16_t(count) != 0;
        if ((op & 0xfe) == 0xa6 || (op & 0xfe) == 0xae) more = more && (bool(flags & ZF) == (rep == 0xf3));
        if (more) { ip = startIp; repContinue = true; }
    }
}

void Cpu::system386() {
    // 以下 op 是 0F 后的第二字节；不能按独立单字节操作码解释。
    auto op = fetch8(); int size = operand32 ? 4 : 2;
    if (op == 8 || op == 9) {
        // 0F 08 INVD / 0F 09 WBINVD：本模拟器无数据缓存，仅验证 486 和 ring 0 权限。
        if (model < CpuModel::I486 || lockPrefix) fault(6);
        requireRing0(); return;
    }
    if (op == 0xa2) {
        // 0F A2 CPUID：报告本模拟器声明的能力，不能透传宿主特性。
        // 486DX：family 4、只有 FPU。奔腾（P54C，family 5 model 2）：FPU、TSC、MSR、CX8；
        // 不报告 VME/DE/PSE/MCE，客体就不会打开这些未实现的 CR4 功能。
        if (model < CpuModel::I486 || lockPrefix) fault(6);
        auto leaf = r32(AX);
        r32(AX, leaf == 0 ? 1 : leaf == 1 ? (pentium() ? 0x52c : 0x400) : 0);
        r32(BX, leaf == 0 ? 0x756e6547 : 0);
        r32(DX, leaf == 0 ? 0x49656e69 : leaf == 1 ? (pentium() ? 0x131 : 1) : 0);
        r32(CX, leaf == 0 ? 0x6c65746e : 0);
        return;
    }
    if (op == 0x31) {
        // 0F 31 RDTSC（奔腾）：CR4.TSD 置位时只有 ring 0 可读。
        if (!pentium() || lockPrefix) fault(6);
        if ((cr4 & 4) && protectedMode() && (cpl || virtual8086())) fault(13, 0);
        auto value = readTsc(); r32(AX, uint32_t(value)); r32(DX, uint32_t(value >> 32));
        return;
    }
    if (op == 0x30 || op == 0x32) {
        // 0F 30 WRMSR / 0F 32 RDMSR（奔腾）：只实现 P5 的机器检查、TSC 和性能计数 MSR，其余 #GP(0)。
        if (!pentium() || lockPrefix) fault(6);
        if (protectedMode() && (cpl || virtual8086())) fault(13, 0);
        auto index = r32(CX);
        if (index != 0 && index != 1 && (index < 0x10 || index > 0x13)) fault(13, 0);
        if (op == 0x32) {
            uint64_t value = index == 0x10 ? readTsc() : index >= 0x11 ? perfMsr[index - 0x11] : 0;
            r32(AX, uint32_t(value)); r32(DX, uint32_t(value >> 32));
        } else {
            auto value = (uint64_t(r32(DX)) << 32) | r32(AX);
            if (index == 0x10) {
                // 写 TSC：奔腾只写入低 32 位，高 32 位清零。
                value &= 0xffffffffu;
                // 用未经单调修正的原始值算偏移，否则单调 +1 会累积进偏移。
                tscOffset = value - (timeStampClock ? timeStampClock() : 0); tscLast = value;
            } else if (index >= 0x11) perfMsr[index - 0x11] = value;
        }
        return;
    }
    if (op == 0xc7) {
        // 0F C7 /1 CMPXCHG8B m64（奔腾）：EDX:EAX 与 m64 比较，相等写入 ECX:EBX，否则读回 EDX:EAX。
        // 先把原值写回两个双字，确认整个 8 字节可写，避免跨页时只写了一半后缺页重执行。
        if (!pentium()) fault(6);
        modrm(); if (mod == 3 || reg != 1) fault(6);
        auto high = offsetPlus(eaOff, 4);
        auto low = readSegment(eaSeg, eaOff, 4), upper = readSegment(eaSeg, high, 4);
        writeSegment(eaSeg, high, upper, 4); writeSegment(eaSeg, eaOff, low, 4);
        if (low == r32(AX) && upper == r32(DX)) {
            writeSegment(eaSeg, eaOff, r32(BX), 4); writeSegment(eaSeg, high, r32(CX), 4);
            flags |= ZF;
        } else {
            r32(AX, low); r32(DX, upper); flags &= ~ZF;
        }
        return;
    }
    if (op >= 0xc8 && op <= 0xcf) {
        // 0F C8..CF BSWAP r32：反转四字节顺序。
        if (model < CpuModel::I486 || lockPrefix) fault(6);
        auto value = r32(op & 7);
        r32(op & 7, (value << 24) | ((value & 0xff00) << 8) | ((value >> 8) & 0xff00) | (value >> 24));
        return;
    }
    if (op == 0xb0 || op == 0xb1 || op == 0xc0 || op == 0xc1) {
        // 0F B0/B1 CMPXCHG r/m,r；0F C0/C1 XADD r/m,r。内存形式允许 LOCK。
        if (model < CpuModel::I486) fault(6);
        modrm(); int width = op & 1 ? size : 1;
        if (lockPrefix && mod == 3) fault(6);
        auto destination = getRM(width), source = getReg(width, reg);
        if (op < 0xc0) {
            auto accumulator = getReg(width, AX);
            if (width == 4) alu32(7, accumulator, destination);
            else alu(7, uint16_t(accumulator), uint16_t(destination), width);
            setRM(width, flags & ZF ? source : destination);
            if (!(flags & ZF)) setReg(width, AX, destination);
        } else {
            auto sum = width == 4 ? alu32(0, destination, source) : alu(0, uint16_t(destination), uint16_t(source), width);
            setReg(width, reg, destination); setRM(width, sum);
        }
        return;
    }
    if (op == 0x21 || op == 0x23) {
        // 0F 21 MOV r32,DRn / 0F 23 MOV DRn,r32；GD 触发调试异常，未实现的断点显式报错。
        requireRing0(); modrm(); if (mod != 3 || reg == 4 || reg == 5) fault(6);
        if (debugRegisters[7] & 0x2000) { debugRegisters[6] |= 0x2000; fault(1); }
        if (op == 0x21) r32(rm, debugRegisters[reg]);
        else {
            auto value = r32(rm);
            // 只实现指令断点（R/W=00）；启用了数据或 I/O 断点时明确报错，不假装生效。
            bool dataBreakpoint = false;
            for (unsigned i = 0; i < 4; ++i)
                if (((value >> (i * 2)) & 3) && ((value >> (16 + i * 4)) & 3)) dataBreakpoint = true;
            if (reg == 7 && dataBreakpoint) {
                char detail[160];
                std::snprintf(detail, sizeof detail, " (DR7=%08x DR0=%08x DR1=%08x DR2=%08x DR3=%08x at %04x:%08x)", value,
                    debugRegisters[0], debugRegisters[1], debugRegisters[2], debugRegisters[3], unsigned(s[CS]), startIp);
                throw std::runtime_error(std::string("386 data and I/O hardware breakpoints are not implemented yet") + detail);
            }
            debugRegisters[reg] = reg == 6 ? (value & 0xe00f) | 0xffff0ff0
                : reg == 7 ? (value & 0xffff23ffu) | 0x400 : value;
        }
        return;
    }
    if (op == 0x20 || op == 0x22) {
        // 0F 20 MOV r32,CRn / 0F 22 MOV CRn,r32：CR0 模式、CR2 故障地址、CR3 页目录。
        // 奔腾另有 CR4。
        requireRing0(); modrm(); if (mod != 3 || (reg != 0 && reg != 2 && reg != 3 && !(reg == 4 && pentium()))) fault(6);
        if (op == 0x20) r32(rm, reg == 0 ? msw : reg == 2 ? cr2 : reg == 4 ? cr4 : cr3);
        else {
            auto value = r32(rm);
            if (reg == 4) {
                // 只接受 TSD(2)、DE(3)、MCE(6)；VME/PVI/PSE/PAE/PGE 等未实现，写入时 #GP(0)。
                if (value & ~0x4cu) fault(13, 0);
                cr4 = value;
            } else if (reg == 2) cr2 = value;
            else if (reg == 3) { cr3 = value & (model >= CpuModel::I486 ? 0xfffff018u : 0xfffff000u); flushTlb(); }
            else {
                setControl0(value);
            }
        }
        return;
    }
    if (op == 5) fault(6); // 286 LOADALL 的 0F 05 在此 386 核心不支持。
    if (op == 6) { requireRing0(); msw &= ~8u; return; } // 0F 06 CLTS：清除 CR0.TS。
    if (op == 1) {
        // 0F 01 /0 SGDT、/1 SIDT、/2 LGDT、/3 LIDT、/4 SMSW、/6 LMSW、/7 INVLPG（486）。
        modrm();
        if (reg == 7 && model >= CpuModel::I486 && mod != 3) {
            if (lockPrefix) fault(6);
            requireRing0(); flushTlb(); return;
        }
        if (reg == 4) { setRM(mod == 3 ? size : 2, msw & 0xffff); return; }
        if (reg == 6) { requireRing0(); auto value = getRM(2); setControl0((msw & ~15u) | (value & 15) | (msw & 1)); return; }
        if (mod == 3 || reg > 3) fault(6);
        auto& table = reg == 0 || reg == 2 ? gdtr : idtr;
        if (reg < 2) {
            writeSegment(eaSeg, eaOff, table.limit, 2);
            writeSegment(eaSeg, offsetPlus(eaOff, 2), operand32 ? table.base : table.base & 0xffffff, 4);
        } else {
            requireRing0(); auto limit = readSegment(eaSeg, eaOff, 2);
            auto base = readSegment(eaSeg, offsetPlus(eaOff, 2), 4);
            table = {operand32 ? base : base & 0xffffff, limit};
        }
        return;
    }
    if (op <= 3) {
        if (virtual8086() && op != 1) fault(6);
        --ip; execSystem(); return;
    }
    if (op >= 0x80 && op <= 0x8f) {
        // 0F 80..8F Jcc rel16/rel32：有符号相对跳转，取指宽度由操作数属性决定。
        auto displacement = fetch(size);
        if (cond(op & 15)) {
            auto target = operand32 ? ip + displacement : uint16_t(ip + displacement);
            checkSegment(CS, target, 1, false, true); ip = target;
        }
        return;
    }

    // 0F 90..9F SETcc r/m8；0F A0/A1 PUSH/POP FS，0F A8/A9 PUSH/POP GS。
    if (op >= 0x90 && op <= 0x9f) { modrm(); setRM(1, cond(op & 15)); return; }
    if (op == 0xa0 || op == 0xa8) { pushValue(s[op == 0xa0 ? FS : GS], unsigned(size)); return; }
    if (op == 0xa1 || op == 0xa9) { auto value = popValue(unsigned(size)); loadSegment(op == 0xa1 ? FS : GS, uint16_t(value)); return; }
    if (op == 0xb2 || op == 0xb4 || op == 0xb5) {
        // 0F B2 LSS / B4 LFS / B5 LGS：从内存远指针同时装载通用寄存器和段。
        if (lockPrefix) fault(6);
        modrm(); if (mod == 3) fault(6);
        auto value = readSegment(eaSeg, eaOff, size);
        auto selector = uint16_t(readSegment(eaSeg, offsetPlus(eaOff, size), 2));
        int segment = op == 0xb2 ? SS : op == 0xb4 ? FS : GS;
        loadSegment(segment, selector); setReg(size, reg, value);
        if (segment == SS) inhibit = true;
        return;
    }
    if (op == 0xb6 || op == 0xb7 || op == 0xbe || op == 0xbf) {
        // 0F B6/B7 MOVZX，BE/BF MOVSX：将字节/字零扩展或符号扩展到目标宽度。
        modrm(); auto value = getRM(op & 1 ? 2 : 1);
        if (op & 8) value = op & 1 ? uint32_t(int32_t(int16_t(value))) : uint32_t(int32_t(int8_t(value)));
        setReg(size, reg, value); return;
    }
    if (op == 0xaf) {
        // 0F AF IMUL r,r/m：双操作数有符号乘法，仅保留目标宽度结果并报告截断。
        modrm(); auto result = size == 4 ? int64_t(int32_t(getReg(size, reg))) * int32_t(getRM(size))
            : int64_t(int16_t(getReg(size, reg))) * int16_t(getRM(size));
        setReg(size, reg, uint32_t(result));
        flag(CF | OF, result != (size == 4 ? int64_t(int32_t(uint32_t(result))) : int64_t(int16_t(uint16_t(result))))); return;
    }
    if (op == 0xbc || op == 0xbd) {
        // 0F BC BSF / BD BSR：扫描最低/最高置位位置；源为零时置 ZF。
        modrm(); auto value = getRM(size); flag(ZF, !value); if (!value) return;
        unsigned bit = op == 0xbc ? 0 : unsigned(size * 8 - 1);
        while (!(value & (1u << bit))) { if (op == 0xbc) ++bit; else --bit; }
        setReg(size, reg, bit); return;
    }
    if (op == 0xa3 || op == 0xab || op == 0xb3 || op == 0xbb || op == 0xba) {
        // 0F A3 BT、AB BTS、B3 BTR、BB BTC；BA /4..7 为立即数位号版本。
        // 内存位串的寄存器位号可越过当前字，先调整有效地址，再更新 CF 和目标位。
        modrm(); bool immediate = op == 0xba;
        if (immediate && reg < 4) fault(6);
        auto index = immediate ? uint32_t(fetch8()) : getReg(size, reg);
        if (mod != 3 && !immediate) {
            auto signedIndex = size == 4 ? int32_t(index) : int32_t(int16_t(index));
            auto delta = (signedIndex >> (size == 4 ? 5 : 4)) * size;
            eaOff = address32 ? eaOff + uint32_t(delta) : uint16_t(eaOff + delta);
        }
        auto value = getRM(size), mask = 1u << (index & (size * 8 - 1));
        flag(CF, (value & mask) != 0);
        int kind = immediate ? reg - 4 : op == 0xa3 ? 0 : op == 0xab ? 1 : op == 0xb3 ? 2 : 3;
        if (kind) setRM(size, kind == 1 ? value | mask : kind == 2 ? value & ~mask : value ^ mask);
        return;
    }
    if (op == 0xa4 || op == 0xa5 || op == 0xac || op == 0xad) {
        // 0F A4/A5 SHLD，AC/AD SHRD：从第二寄存器补入位，次数来自 imm8/CL。
        modrm(); auto source = getReg(size, reg), value = getRM(size);
        unsigned count = (op & 1 ? reg8(1) : fetch8()) & 31;
        if (!count) return;
        if (size == 2) {
            auto combined = op & 8 ? (source << 16) | value : (value << 16) | source;
            auto result = op & 8 ? combined >> count : combined << count;
            flag(CF, op & 8 ? (combined >> (count - 1)) & 1 : (combined >> (32 - count)) & 1);
            auto word = uint16_t(op & 8 ? result : result >> 16); setRM(size, word); szp(word, 2);
            if (count == 1) flag(OF, ((value ^ word) & 0x8000) != 0);
        } else {
            auto result = op & 8 ? (value >> count) | (source << (32 - count)) : (value << count) | (source >> (32 - count));
            flag(CF, op & 8 ? (value >> (count - 1)) & 1 : (value >> (32 - count)) & 1);
            setRM(size, result); szp(uint16_t(result), 2); flag(SF, (result >> 31) != 0); flag(ZF, !result);
            if (count == 1) flag(OF, ((value ^ result) >> 31) != 0);
        }
        return;
    }
    fault(6);
}

bool Cpu::exec386(uint8_t op) {
    // 先承接需要宽度/保护检查的共同指令，剩余 16 位形式退回基础核心。
    // 用 switch 直接跳转（GNU case 范围），避免每条指令依次比较二十多个条件；各分支都以 return 结束。
    switch (op) {
    case 0x0f: { system386(); return true; }
    case 0xcd: {
        auto number = fetch8(); if (virtual8086()) requireIo();
        interrupt(number, -1, true); return true;
    }
    case 0x9c: case 0x9d: {
        // PUSHF[D]/POPF[D]：VM86 受 IOPL 限制，压栈时不暴露 VM/RF 位。
        if (virtual8086()) requireIo();
        unsigned size = operand32 ? 4 : 2;
        if (op == 0x9c) pushValue(eflags() & ~0x30000u, size);
        else {
            auto value = popValue(size); popFlags(uint16_t(value), cpl);
            if (size == 4 && model >= CpuModel::I486) upperFlags = (upperFlags & ~0x240000u) | (value & 0x240000);
        }
        return true;
    }
    case 0x70 ... 0x7f: case 0xeb: {
        auto displacement = int8_t(fetch8());
        if (op == 0xeb || cond(op & 15)) {
            auto target = operand32 ? ip + displacement : uint16_t(ip + displacement);
            checkSegment(CS, target, 1, false, true); ip = target;
        }
        return true;
    }
    case 0xa4 ... 0xa7: case 0xaa ... 0xaf: case 0x6c ... 0x6f: {
        string386(op); return true;
    }
    case 0x8c: case 0x8e: {
        modrm(); if (reg > GS || (op == 0x8e && reg == CS)) fault(6);
        if (op == 0x8c) setRM(mod == 3 && operand32 ? 4 : 2, s[reg]);
        else { loadSegment(reg, uint16_t(getRM(2))); if (reg == SS) inhibit = true; }
        return true;
    }
    case 0x8d: { modrm(); if (mod == 3) fault(6); setReg(operand32 ? 4 : 2, reg, eaOff); return true; }
    case 0x8f: {
        // POP [ESP+...] 的目标地址以出栈后的 ESP 计算，而非译码时的旧 ESP。
        modrm(); if (reg) fault(6);
        auto oldSp = r32(SP), value = popValue(operand32 ? 4 : 2);
        if (eaUsesSp) eaOff += r32(SP) - oldSp;
        setRM(operand32 ? 4 : 2, value); return true;
    }
    case 0xe8: case 0xe9: {
        auto displacement = fetch(operand32 ? 4 : 2);
        auto target = operand32 ? ip + displacement : uint16_t(ip + displacement);
        checkSegment(CS, target, 1, false, true);
        if (op == 0xe8) pushValue(ip, operand32 ? 4 : 2);
        ip = target; return true;
    }
    case 0xc8: {
        // ENTER imm16,imm8：建立栈帧并复制嵌套帧链；C9 LEAVE 则恢复 BP/EBP。
        auto allocation = fetch16(); unsigned level = fetch8() & 31, size = operand32 ? 4 : 2;
        pushValue(getReg(int(size), BP), size); auto frame = stackPointer(), bp = getReg(int(size), BP);
        if (level) {
            for (unsigned i = 1; i < level; ++i) { bp = operand32 ? bp - size : uint16_t(bp - size); pushValue(readSegment(SS, bp, size), size); }
            pushValue(frame, size);
        }
        auto sp = stackPointer() - allocation; if (!(segments[SS].attributes & 0x40)) sp = uint16_t(sp);
        checkSegment(SS, sp, 1, true); setReg(int(size), BP, frame); stackPointer(sp); return true;
    }
    case 0xc9: {
        stackPointer(segments[SS].attributes & 0x40 ? r32(BP) : r[BP]);
        setReg(operand32 ? 4 : 2, BP, popValue(operand32 ? 4 : 2)); return true;
    }
    case 0xe0 ... 0xe3: {
        auto displacement = int8_t(fetch8()); auto count = address32 ? r32(CX) : r[CX];
        if (op != 0xe3) { --count; if (address32) r32(CX, count); else { r[CX] = uint16_t(count); count = r[CX]; } }
        bool take = op == 0xe3 ? !count : count && (op == 0xe2 || (bool(flags & ZF) == (op == 0xe1)));
        if (take) {
            auto target = operand32 ? ip + displacement : uint16_t(ip + displacement);
            checkSegment(CS, target, 1, false, true); ip = target;
        }
        return true;
    }
    case 0xd7: { auto address = (address32 ? r32(BX) : r[BX]) + reg8(0); reg8(0, rbS(overrideSeg >= 0 ? overrideSeg : DS, address32 ? address : uint16_t(address))); return true; }
    case 0xa0 ... 0xa3: {
        auto address = address32 ? fetch32() : fetch16(); int size = op & 1 ? (operand32 ? 4 : 2) : 1, segment = overrideSeg >= 0 ? overrideSeg : DS;
        if (op & 2) writeSegment(segment, address, getReg(size, AX), unsigned(size));
        else setReg(size, AX, readSegment(segment, address, unsigned(size)));
        return true;
    }
    default: break;
    }
    if (!operand32) return false;

    // 以下只处理 32 位操作数版本：编码与基础核心相同，寄存器/栈元素宽度改为 4 字节。
    switch (op) {
    case 0x01: case 0x03: case 0x05: case 0x09: case 0x0b: case 0x0d: case 0x11: case 0x13: case 0x15: case 0x19: case 0x1b: case 0x1d: case 0x21: case 0x23: case 0x25: case 0x29: case 0x2b: case 0x2d: case 0x31: case 0x33: case 0x35: case 0x39: case 0x3b: case 0x3d: { // 00..3D 中的字/双字 ALU 形式。
        int kind = (op >> 3) & 7;
        if ((op & 7) >= 4) { auto value = alu32(kind, r32(AX), fetch32()); if (kind != 7) r32(AX, value); }
        else {
            modrm(); auto a = op & 2 ? getReg(4, reg) : getRM(4), b = op & 2 ? getRM(4) : getReg(4, reg);
            auto value = alu32(kind, a, b); if (kind != 7) { if (op & 2) setReg(4, reg, value); else setRM(4, value); }
        }
        return true;
    }
    case 0x06: case 0x0e: case 0x16: case 0x1e: case 0x26: case 0x2e: case 0x36: case 0x3e: { pushValue(s[(op >> 3) & 3], 4); return true; }
    case 0x07: case 0x17: case 0x1f: { auto value = popValue(4); loadSegment((op >> 3) & 3, uint16_t(value)); return true; }
    case 0x40 ... 0x4f: {
        auto carry = flags & CF; auto value = alu32(op & 8 ? 5 : 0, r32(op & 7), 1);
        r32(op & 7, value); flags = uint16_t((flags & ~CF) | carry); return true;
    }
    case 0x50 ... 0x57: { pushValue(r32(op & 7), 4); return true; }
    case 0x58 ... 0x5f: { auto value = popValue(4); r32(op & 7, value); return true; }
    case 0xb8 ... 0xbf: { r32(op & 7, fetch32()); return true; }
    case 0x91 ... 0x97: { auto value = r32(AX); r32(AX, r32(op & 7)); r32(op & 7, value); return true; }
    case 0x60: { auto sp = r32(SP); for (unsigned i = 0; i < 8; ++i) pushValue(i == SP ? sp : r32(i), 4); break; } // PUSHAD：保存原 ESP。
    case 0x61: for (int i = 7; i >= 0; --i) { auto value = popValue(4); if (i != SP) r32(i, value); } break; // POPAD：跳过 ESP 槽。
    case 0x62: { // BOUND r32,m32&32：检查有符号上下界，越界触发 #BR。
        modrm(); if (mod == 3) fault(6);
        auto low = int32_t(readSegment(eaSeg, eaOff, 4)), high = int32_t(readSegment(eaSeg, offsetPlus(eaOff, 4), 4));
        if (int32_t(r32(reg)) < low || int32_t(r32(reg)) > high) fault(5);
        break;
    }
    case 0x68: { auto value = fetch32(); pushValue(value, 4); break; } // PUSH imm32。
    case 0x6a: { auto value = uint32_t(int32_t(int8_t(fetch8()))); pushValue(value, 4); break; } // PUSH 符号扩展 imm8。
    case 0x69: case 0x6b: { // IMUL r32,r/m32,imm32/imm8。
        modrm(); auto a = int32_t(getRM(4)), b = op == 0x69 ? int32_t(fetch32()) : int32_t(int8_t(fetch8()));
        auto result = int64_t(a) * b; r32(reg, uint32_t(result)); flag(CF | OF, result != int64_t(int32_t(uint32_t(result)))); break;
    }
    case 0x81: case 0x83: { // Group 1：ALU r/m32,imm32/符号扩展 imm8。
        modrm(); auto a = getRM(4), b = op == 0x83 ? uint32_t(int32_t(int8_t(fetch8()))) : fetch32();
        auto value = alu32(reg, a, b); if (reg != 7) setRM(4, value); break;
    }
    case 0x85: modrm(); alu32(4, getRM(4), r32(reg)); break; // TEST r/m32,r32。
    case 0x87: { modrm(); auto a = getRM(4), b = r32(reg); setRM(4, b); r32(reg, a); break; } // XCHG r/m32,r32。
    case 0x89: modrm(); setRM(4, r32(reg)); break; // MOV r/m32,r32。
    case 0x8b: modrm(); r32(reg, getRM(4)); break; // MOV r32,r/m32。
    case 0x98: r32(AX, uint32_t(int32_t(int16_t(r[AX])))); break; // CWDE：AX 符号扩展到 EAX。
    case 0x99: r32(DX, r32(AX) & 0x80000000u ? 0xffffffffu : 0); break; // CDQ：EAX 符号扩展到 EDX:EAX。
    case 0x9a: case 0xea: { auto offset = fetch32(); auto selector = fetch16(); farJump(selector, offset, op == 0x9a); break; } // CALL/JMP ptr16:32。
    case 0xa9: alu32(4, r32(AX), fetch32()); break; // TEST EAX,imm32。
    case 0xc1: case 0xd1: case 0xd3: { // Group 2：移位/旋转 r/m32，次数来自 imm8/1/CL。
        modrm(); auto value = getRM(4); auto count = op == 0xc1 ? fetch8() : op == 0xd1 ? 1 : reg8(1);
        setRM(4, shift32(reg, value, unsigned(count))); break;
    }
    case 0xc2: { auto adjustment = fetch16(); auto target = popValue(4); checkSegment(CS, target, 1, false, true); ip = target; stackPointer(stackPointer() + adjustment); break; } // RET imm16，弹出 EIP。
    case 0xc3: { auto target = popValue(4); checkSegment(CS, target, 1, false, true); ip = target; break; }
    case 0xc4: case 0xc5: { // LES/LDS r32,m16:32。
        modrm(); if (mod == 3) fault(6);
        auto value = readSegment(eaSeg, eaOff, 4); auto selector = uint16_t(readSegment(eaSeg, offsetPlus(eaOff, 4), 2));
        loadSegment(op == 0xc4 ? ES : DS, selector); r32(reg, value); break;
    }
    case 0xc7: { modrm(); if (reg) fault(6); auto value = fetch32(); setRM(4, value); break; } // MOV r/m32,imm32。
    case 0xca: { auto adjustment = fetch16(); farReturn(adjustment, false); break; } // RETF imm16。
    case 0xcb: farReturn(0, false); break; // RETF。
    case 0xcf: farReturn(0, true); break; // IRETD。
    case 0xe5: case 0xed: { // IN EAX,imm8/DX；IDE 数据端口按完整双字传输。
        auto port = op == 0xe5 ? uint16_t(fetch8()) : r[DX]; checkIo(port, 4);
        r32(AX, inputPort(port, 4)); break;
    }
    case 0xe7: case 0xef: { // OUT imm8/DX,EAX。
        auto port = op == 0xe7 ? uint16_t(fetch8()) : r[DX]; checkIo(port, 4);
        outputPort(port, r32(AX), 4);
        break;
    }
    case 0xf7: // Group 3：TEST/NOT/NEG/MUL/IMUL/DIV/IDIV r/m32。
        modrm();
        if (reg < 2) { auto a = getRM(4), b = fetch32(); alu32(4, a, b); }
        else if (reg == 2) setRM(4, ~getRM(4));
        else if (reg == 3) setRM(4, alu32(5, 0, getRM(4)));
        else muldiv32(reg);
        break;
    case 0xff: // Group 5：INC/DEC、近/远 CALL/JMP、PUSH，按 32 位栈元素处理。
        modrm();
        if (reg < 2) { auto carry = flags & CF; auto value = alu32(reg ? 5 : 0, getRM(4), 1); setRM(4, value); flags = uint16_t((flags & ~CF) | carry); }
        else if (reg == 2) { auto offset = getRM(4); checkSegment(CS, offset, 1, false, true); pushValue(ip, 4); ip = offset; }
        else if (reg == 4) { auto offset = getRM(4); checkSegment(CS, offset, 1, false, true); ip = offset; }
        else if (reg == 6) pushValue(getRM(4), 4);
        else if (reg == 3 || reg == 5) {
            if (mod == 3) fault(6);
            auto offset = readSegment(eaSeg, eaOff, 4); auto selector = uint16_t(readSegment(eaSeg, offsetPlus(eaOff, 4), 2));
            farJump(selector, offset, reg == 3);
        } else fault(6);
        break;
    default: return false;
    }
    return true;
}

void Cpu::setControl0(uint32_t value) {
    // 禁止 PG=1、PE=0 以及 486 的非法缓存位组合；切模式保留必要的隐藏段缓存。
    if ((value & 0x80000001u) == 0x80000000u) fault(13, 0);
    if (model >= CpuModel::I486 && (value & 0x60000000u) == 0x20000000u) fault(13, 0);
    if (!(msw & 1) && (value & 1)) {
        for (unsigned i = 0; i < segments.size(); ++i)
            if (!(hiddenSegments & (1 << i))) segments[i].base = uint32_t(s[i]) << 4;
        hiddenSegments = 0; cpl = 0;
    } else if ((msw & 1) && !(value & 1)) { hiddenSegments = 63; cpl = 0; }
    msw = (value & (model >= CpuModel::I486 ? 0xe005002fu : 0x8000000fu)) | 0x10;
    flushTlb();
}
}
