#include "pc.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

// AT 主板支持：8042 键盘/A20/复位、CMOS 参数以及 RTC 周期中断。
namespace asm86 {
void Pc::resetAt() {
    pic[0].reset(8, !at()); pic[1].reset(0x70, false);
    ide.reset();
    cdrom.reset();
    dma.reset(at());
    if (at()) { dma.output(0xd6, 0xc0); dma.output(0xd4, 0); }
    fdc.reset();
    sound.reset();
    controller.clear(); keyboardReplies.clear(); nextKeyboardReply = std::numeric_limits<double>::infinity();
    kbdCommand = 0x45; kbdOutput = 1; kbdWrite = fastA20 = cmosIndex = 0;
    keyboardLatch = 0; keyboardRead = false;
    pendingReset = false; cpu.a20 = false;
    cmos.fill(0); cmos[0x0a] = 0x26; cmos[0x0b] = 2; cmos[0x0d] = 128;
    auto a = floppyDisk();
    // FDC 仅连接驱动器 0；光盘启动的 BIOS B: 映射不能冒充第二个 FDC 驱动器。
    cmos[0x10] = a ? uint8_t(a->floppyType << 4) : 0;
    cmos[0x12] = hard ? 0xf0 : 0; cmos[0x14] = uint8_t(0x20 | (a ? 1 : 0) | (cpu.hasFpu() ? 2 : 0));
    cmos[0x15] = 0x80; cmos[0x16] = 2;
    auto extended = at() ? std::min<size_t>((cpu.mem.size() - 0x100000) >> 10, 0xffff) : 0;
    cmos[0x17] = cmos[0x30] = uint8_t(extended); cmos[0x18] = cmos[0x31] = uint8_t(extended >> 8);
    auto high = cpu.mem.size() > 0x1000000 ? (cpu.mem.size() - 0x1000000) >> 16 : 0;
    cmos[0x34] = uint8_t(high); cmos[0x35] = uint8_t(high >> 8);
    rtcEpoch = std::time(nullptr); nextRtc = std::numeric_limits<double>::infinity();
}

void Pc::keyboardIrq() {
    if ((!at() || ((kbdCommand & 0x11) == 1)) && (!controller.empty() || !keys.empty())) pic[0].raise(1);
}

void Pc::queueKeyboardReply(uint8_t value) {
    keyboardReplies.push_back(value);
    if (!std::isfinite(nextKeyboardReply)) nextKeyboardReply = clock + KeyboardReplyTicks;
}

void Pc::deliverKeyboardReply() {
    // 8042 只有一个输出字节；缓冲区被占用时稍后重试，每个应答字节之间同样间隔约 1 毫秒。
    if (!keyboardReplies.empty() && controller.empty() && keys.empty()) {
        controller.push_back(keyboardReplies.front()); keyboardReplies.pop_front(); keyboardIrq();
    }
    nextKeyboardReply = keyboardReplies.empty() ? std::numeric_limits<double>::infinity() : clock + KeyboardReplyTicks;
}

void Pc::keyboardCommand(uint8_t value) {
    // 写 64h 控制端口：20/60 读写命令字；D0/D1 读写输出端口；AD/AE 禁用/启用键盘。
    // AA 自检、AB 接口测试、A7/A8 辅助接口开关、DD/DF 快速 A20；Fx 脉冲可触发复位。
    switch (value) {
    case 0x20: controller.push_back(kbdCommand); break;
    case 0x60: case 0xd1: kbdWrite = value; break;
    case 0xaa: kbdCommand |= 4; controller.push_back(0x55); break;
    case 0xab: controller.push_back(0); break;
    case 0xad: kbdCommand |= 16; break;
    case 0xae: kbdCommand &= ~16; break;
    case 0xa7: kbdCommand |= 32; break;
    case 0xa8: kbdCommand &= ~32; break;
    case 0xa9: controller.push_back(1); break;
    case 0xd0: controller.push_back(kbdOutput); break;
    case 0xc0: controller.push_back(0x40); break;
    case 0xdd: cpu.a20 = false; kbdOutput &= ~2; fastA20 &= ~2; break;
    case 0xdf: cpu.a20 = true; kbdOutput |= 2; fastA20 |= 2; break;
    default:
        if (value >= 0xf0) { if (!(value & 1)) pendingReset = true; }
        else throw std::runtime_error("Unsupported 8042 controller command " + std::to_string(value));
    }
    keyboardIrq();
}

void Pc::keyboardData(uint8_t value) {
    // 写 60h 可能是上一条控制器命令的参数，也可能是发给键盘的设备命令，不能混淆。
    // ED LED、F0 扫描集、F3 重复速率、F2 标识、FF 复位；FA ACK、FE RESEND。
    if (kbdWrite == 0xd1) {
        kbdOutput = value; cpu.a20 = value & 2; fastA20 = uint8_t((fastA20 & ~2) | (value & 2));
        if (!(value & 1)) pendingReset = true;
        kbdWrite = 0;
    } else if (kbdWrite == 0x60) { kbdCommand = value; kbdWrite = 0; }
    else if (kbdWrite) { kbdWrite = 0; queueKeyboardReply(0xfa); }
    else {
        switch (value) {
        case 0xed: case 0xf0: case 0xf3: kbdWrite = value; queueKeyboardReply(0xfa); break;
        case 0xf2: queueKeyboardReply(0xfa); queueKeyboardReply(0xab); queueKeyboardReply(0x83); break;
        case 0xff: queueKeyboardReply(0xfa); queueKeyboardReply(0xaa); break;
        case 0xf4: case 0xf5: case 0xf6: queueKeyboardReply(0xfa); break;
        case 0xee: queueKeyboardReply(0xee); break;
        default: queueKeyboardReply(0xfe); break;
        }
    }
    keyboardIrq();
}

void Pc::resetCpu() {
    // CMOS 0Fh 的热复位码支持保护模式返回实模式；暖启动指针在 BDA 40:67。
    pendingReset = false; auto code = cmos[15]; cmos[15] = 0;
    if (code != 5 && code != 9 && code != 10) { rebootRequested = true; return; }
    auto regs = cpu.r; auto selectors = cpu.s;
    cpu.reset(); cpu.r = regs;
    for (auto seg : {ES, SS, DS}) cpu.loadSegment(seg, selectors[seg]);
    if (code == 5) pic[0].command(0x20);
    auto off = cpu.rw(0x40, 0x67), seg = cpu.rw(0x40, 0x69);
    if (code == 9) {
        cpu.loadSegment(SS, seg); cpu.r[SP] = off;
        cpu.loadSegment(DS, cpu.pop()); cpu.loadSegment(ES, cpu.pop());
        for (int i = 7; i >= 0; --i) { auto value = cpu.pop(); if (i != SP) cpu.r[i] = value; }
        cpu.ip = cpu.pop(); cpu.loadSegment(CS, cpu.pop()); cpu.setFlags(cpu.pop());
    } else { cpu.ip = off; cpu.loadSegment(CS, seg); }
}

double Pc::rtcPeriod() const {
    // RTC 基准 32768 Hz；寄存器 A 选分频，寄存器 B 的 PIE 开启 IRQ8。
    unsigned rate = cmos[10] & 15;
    if (!at() || !(cmos[11] & 0x40) || !rate) return std::numeric_limits<double>::infinity();
    if (rate < 3) rate += 7;
    return 1193182.0 / (32768u >> (rate - 1));
}

void Pc::rtcSchedule() { nextRtc = clock + rtcPeriod(); }

void Pc::rtcAdvance() {
    cmos[12] |= 0xc0; pic[1].raise(0);
    auto period = rtcPeriod();
    nextRtc += period * (1 + std::floor((clock - nextRtc) / period));
}

uint8_t Pc::cmosRead() {
    // 时间随客体 clock 推进；寄存器 B 控制 BCD/二进制与 12/24 小时制，读 C 清中断状态。
    auto current = rtcEpoch + std::time_t(clock / 1193182.0); std::tm t{}; localtime_s(&t, &current);
    auto encode = [&](int v) { return uint8_t(cmos[11] & 4 ? v : ((v / 10) << 4) | (v % 10)); };
    switch (cmosIndex) {
    case 0: return encode(t.tm_sec);
    case 2: return encode(t.tm_min);
    case 4: return cmos[11] & 2 ? encode(t.tm_hour) : uint8_t(encode(t.tm_hour % 12 ? t.tm_hour % 12 : 12) | (t.tm_hour >= 12 ? 128 : 0));
    case 6: return encode(t.tm_wday + 1);
    case 7: return encode(t.tm_mday);
    case 8: return encode(t.tm_mon + 1);
    case 9: return encode((t.tm_year + 1900) % 100);
    case 0x32: case 0x37: return encode((t.tm_year + 1900) / 100);
    case 12: { auto value = cmos[12]; cmos[12] = 0; return value; }
    default: return cmos[cmosIndex];
    }
}

void Pc::cmosWrite(uint8_t value) {
    cmos[cmosIndex] = value;
    if (cmosIndex == 10 || cmosIndex == 11) rtcSchedule();
}
}
