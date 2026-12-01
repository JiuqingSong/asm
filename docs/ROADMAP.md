# AsmPerfect 86 开发计划

最后更新：2026-11-28（网页版只保留"汇编器补全"一项，其余计划不再做；开发重心在原生版 native/）。下次继续时，先读"现状"和"工作约定"，再看"下一步"。

## 现状

线上地址：https://jiuqingsong.github.io/asm/ ，代码：https://github.com/JiuqingSong/asm

已经完成：

| 部分 | 内容 | 验证方式 |
|---|---|---|
| CPU | 8086/8088 全部指令，含未公开指令；286 档是 80286（含保护模式）；386 档是 80386（32 位指令、32 位保护模式、分页、V86）；486 档是 486SX（486 的新指令、AC/ID 位、CPUID、CR0.WP） | SingleStepTests/8088 全部 3,007,000 个用例通过；SingleStepTests/80386 实模式 1,758,699 个用例中 53 个边角情况以外全部通过（`npm run test:cpu386`）；保护模式和分页见 tests/protected.test.ts、tests/cpu386.test.ts |
| 可选 x87 | 386+80387 / 486DX，默认关闭；SoftFloat 3e 内嵌 WASM、80 位栈、异常、环境与寄存器保存/恢复、调试回退及状态面板；汇编器不扩展 x87 语法 | tests/x87.test.ts、tests/cpu386.test.ts；Win95 到桌面；Windows 98 SE 完整安装并运行（用户验证）；本机安全策略阻止原生差分程序执行，该项未通过验证 |
| Win98 安装 | PIT 通道 2 的门控倒计时、输出和 8254 状态/计数读回，修复安装向导 CPU 测速时除以零；486 的 `LOCK CMPXCHG`/`LOCK XADD` 不再误报无效指令（安装最后 REGSVR32 注册 OLEDB32.DLL 时用到） | tests/at-devices.test.ts、tests/cpu486.test.ts；Windows 98 SE 完整安装并运行（用户验证）。该硬件修复会改变原先读取 61h 位 5/通道 2 的程序行为，因此修复后的启动校验和不能直接当作仅添加 FPU 的校验和比较 |
| 汇编器 | MASM 子集：简化段/完整段、宏、REPT/IRP/IRPC、条件汇编、多遍扫描、条件跳转自动扩展 | 9 个程序与 MASM 6.11（ML.EXE）逐字节一致 |
| 虚拟 PC | 中断向量表 + BIOS 陷阱、8259、8253、键盘（IRQ1/端口 60h）、8250 串口、PC 喇叭、BIOS/DOS 常用功能、虚拟磁盘 | 34 个端到端测试 |
| 调试 | 单步进入/跳过、后退（单机）、断点、按每秒 1~100 步动画执行、悬停显示值 | 测试 + 浏览器检查脚本 |
| 双机 | 两台机器的 COM1 用虚拟交叉线连接，按虚拟时间同步；三种接线、真实 8250 / 虚拟串口 | 2003 年的 send.asm/receive.asm 原样传输成功 |
| 速度 | 原机速度（默认，虚拟时间与真实时间同步）、全速、动画。0.55~0.59 做了一轮提速：从磁盘启动（不记录历史）比之前快约 4 倍，Win95 启动在 Node 里约 1300 万~1700 万条/秒 | 浏览器实测：5 秒的程序用 5.1 秒；`node tools/bench-boot.ts`（见"验证"） |
| 发布 | GitHub Pages（推送到 main 后由 GitHub Actions 自动测试、编译、发布） | Actions 的运行结果 |
| 调试器 | 反汇编视图（真机测试集 96,900 条指令长度全对；往返对照）、跳出、运行到光标处、修改寄存器和标志位 | 测试 + 浏览器检查脚本 `tools/ui-debug.mjs` |
| 图形模式 | VGA 13h（256 色、调色板端口）、CGA 04h/05h/06h、BIOS 写点/读点、图形模式下的文字（内置 8×8 点阵） | 示例"VGA 256 色""画线"；`tools/ui-gfx.mjs` |
| EGA/VGA 平面模式 | 0Dh、0Eh、10h、12h：4 个平面在 `Video.planar` 里，CPU 读写 A000 段经 `cpu.mmio` 交给图形控制器；属性控制器调色板 → DAC；反向执行能撤销平面写入；鼠标范围随模式变化。用户的 Turbo Pascal + EGAVGA.BGI 程序（中文界面、鼠标）能正常运行 | 测试 + `tools/ui-bgi.mjs`、`tools/run-exe.ts <EXE> "" <条数> <截图.png>` |
| 鼠标 | INT 33h 驱动：常用功能、事件回调（经 BIOS 桩代码远调用用户程序）、文本/图形光标；按键变化排队，至少保持 30 毫秒虚拟时间 | 测试 + `tools/ui-mouse.mjs` |
| 运行 DOS 程序 | 虚拟磁盘上的 EXE/COM 直接运行；DOS 内存控制块链（48h/49h/4Ah）、环境变量块；中文显示（GBK + 制表符识别） | 1996 年的 QuickBASIC 程序 SCRMK.EXE（PKLITE 压缩）能运行并显示中文菜单 |
| 汇编器 80186/80286 | `.186` / `.286` / `.286P`（0.61） | tests/asm286.test.ts；tests/ml/i286.asm 与 MASM 6.11 逐字节一致 |
| 生成 EXE/COM、编辑器 | 代码窗口"生成 EXE/COM"（MZ 带重定位表 / COM）；新建、替换前只在有未保存修改时确认（0.63） | tests/executable.test.ts；`tools/ui-export-check.mjs` |
| 鼠标捕获 | 右 Ctrl 释放；可选"全屏捕获"用 Keyboard Lock 把 Esc 交给客体；关机后自动释放（0.63、0.65） | `tools/ui-capture-check.mjs` |
| 完整快照 | `.asmsnap`（src/machine/snapshot.ts，格式 v2，仍能读 v1）：模式、配置、CPU/内存/显存、全部设备、介质、源码和断点；双机含串口在途数据；非安全 HTTP 用 @noble/hashes 算 SHA-256（0.65~0.67） | tests/snapshot.test.ts；`tools/ui-snapshot-check.mjs` |
| SB16 声卡 | 可选非 PnP SB16（src/machine/sound.ts）：DSP 4.05、8/16 位 PCM、16 位 DMA、AudioWorklet 输出（src/ui/pcm.ts）；没有 FM/OPL、MIDI（0.66） | tests/sound.test.ts、tests/pcm.test.ts；`tools/ui-sound-check.mjs`；Win95/98 原版驱动播放 WAV（Win98 里音质还很差，未查） |
| 启动入口与设备配置 | 网页初始不创建虚拟 PC；直接调试按需安装硬件/BIOS/浅层 DOS/内置鼠标驱动；双机直接进入串口环境；完整模拟保留 BIOS、由磁盘系统提供 DOS 和鼠标驱动，隐藏源码；工具栏重启选设备，Ctrl+Alt+Del 沿用当前设备；A:、C:、光驱各行"从这里启动"，D: 默认不启用（0.63、0.68） | `tests/config.test.ts`、`tests/cdboot.test.ts`；`tools/ui-startup-check.mjs`；真实 MS-DOS 6.22 硬盘启动并运行 VER |

## 下一步

2026-11-28 用户决定：网页版只继续做下面这一项，开发重心转到原生版（native/，见 native/README.md）。

### 1. 汇编器补全

- STRUC/ENDS 结构体（含字段偏移、`.` 运算符）、INCLUDE（从虚拟磁盘或编辑器的其他标签页读取）、`@@:` 匿名标号与 `@B`/`@F`、`PROC USES`、MASM 6 的 `.IF/.WHILE/.REPEAT`。
- ~~80186 指令~~：已完成（0.61）：`.186` / `.286` / `.286P` 打开 80186、80286 的指令，和 MASM 6.11 逐字节一致（tests/ml/i286.asm）。还缺 386 的 32 位指令。
- 最有效的办法：拿 Jason 手上更多的老程序来试（例如汉诺塔），遇到不认识的语法就用 ML.EXE 对照着补。

### 网页版已决定不做

以下原计划项不再做（2026-11-28 用户决定），这里只留简要记录，需要时可从 git 历史里找回原来的做法要点：

- PC 喇叭补全：程序直接翻转端口 61h 的位 1 发声（逐位驱动、简单 PCM）。
- 调试器增强：修改内存、条件断点、数据断点、调用栈。
- 图形模式剩余部分：更多示例、CRTC 起始地址（翻页/硬件卷屏）、8×14/8×16 ROM 字库。
- 8255 虚拟实验面板。
- 两台真实电脑用 WebRTC 互连。
- 运行更多 DOS 程序的后续排查：8088 档下 Windows 3.0 跑飞、WPS/SPDOS、Win95 蓝屏文字乱码、DOS 4Bh 等按需补的功能。
- 更大的内存和硬盘（128MB 内存、2GB 硬盘、分块存储）。
- 声卡第二期（Win98 音质、OPL/FM）。
- Windows 2000 / XP（奔腾档等）：改在原生版里做。
- 其他：分享链接、多文件、双机模式下后退、DOS 下中文显示、手机/平板布局。

## 工作约定

### 代码结构

网页版在 `web/` 下（下面的路径和命令都相对 `web/`）；原生版在 `native/`；两版共用的 SoftFloat 在 `shared/softfloat/`，真机测试集放在 `shared/test-data/`（不在仓库里）。

```
src/cpu/cpu.ts          CPU（改动后必须跑 npm run test:cpu）
src/cpu/x87.ts          可选 x87；x87-math.ts 超越函数；softfloat.ts + softfloat-wasm.ts 内嵌 SoftFloat 3e（../shared/softfloat，npm run build:softfloat 重新生成）
src/asm/                汇编器：lexer、assembler（伪指令、宏、多遍扫描、段布局）、encoder（指令编码）
src/machine/            devices（8259/8253/键盘）、uart（8250、串口线）、bios（BIOS/DOS 陷阱）、machine（装载、执行、调试、历史记录、虚拟时钟）、dual（双机调度）、config（启动配置）、snapshot（完整快照）、sound（SB16）、ide/atapi/fdc（磁盘控制器）
src/ui/                 main（会话、运行控制）、startup（启动入口和设备选择）、drives（虚拟磁盘页）、editor（Monaco）、panels、screen、speaker、pcm（声卡输出）、examples、help
../.github/workflows/   GitHub Pages 的发布流程
tools/                  测试和检查脚本（见下）
```

### 验证

在 `web/` 下运行。每次改动后至少跑前两项；改了哪部分就加跑对应的检查：

| 命令 | 什么时候跑 |
|---|---|
| `npx tsc --noEmit -p .` | 每次 |
| `npm test` | 每次（246 个测试） |
| `npm run test:cpu` | 改了 `src/cpu/`（需要 `../shared/test-data/8088/`，约 730MB，不在仓库里） |
| `node tools/ml-compare.ts tests/ml/*.asm ../../send.asm ../../receive.asm` | 改了汇编器（需要 ML.EXE：默认 `../../bin/ML.EXE`，或用 `ML_EXE` 指定） |
| `node tools/ui-check.mjs <截图目录>` | 改了界面（需要 `npm run dev -- --port 5317`，用本机 Chrome） |
| `node tools/ui-dual.mjs <截图目录> ../../send.asm ../../receive.asm` | 改了双机或串口 |
| `node tools/ui-realtime.mjs [网址]` | 改了运行速度或定时器 |
| `node tools/ui-debug.mjs <截图目录> [EXE]` | 改了调试功能（跳出、运行到光标处、反汇编、改寄存器） |
| `node tools/ui-gfx.mjs <截图目录>` | 改了图形模式 |
| `node tools/ui-mouse.mjs <截图目录>` | 改了鼠标 |
| `node tools/ui-layout.mjs <截图目录>` | 改了窗口布局（分隔条、最大化，src/ui/layout.ts） |
| `node tools/ui-disasm.mjs <截图目录> <EXE> [地址]` | 改了反汇编页（输入地址、翻页、滚轮、回到 CS:IP） |
| `node tools/bench-boot.ts <C: 映像> [百万条指令] [CPU]` | 改了 CPU 或机器的执行循环、设备、中断：打印速度和机器状态的校验和。改动前先把 src 复制一份，用 `SRC=那份目录` 跑一遍对比，**校验和必须完全相同**（CMOS 时间已固定，同一份代码每次结果一样）。`MOUSE=1` 加上鼠标移动和点击，`HIST=1` 打开历史记录。速度看"CPU 时间"，前后交替多跑几次 |
| `node tools/boot.ts <A: 映像> [C: 映像 或 new:64] [百万条指令] [按键…]` | 改了 INT 13h、开机流程：命令行里从磁盘启动并按键（`{ENTER}` `{F3}` `{SWAP}` 换盘 `{SHOT}` 显示屏幕），`SAVE_C` 保存硬盘映像 |
| `node tools/ui-fs.mjs <截图目录> <装好 DOS 的硬盘映像> <文件…>` | 改了映像里的文件（src/machine/fat.ts）：浏览、建目录、上传，再启动 DOS 用 DIR 查看 |
| `node tools/ui-boot.mjs <截图目录> <A: 映像> [按键…]` | 改了磁盘映像面板：在浏览器里放入软盘、新建硬盘、启动、按键（用户的 DOS 6.22 映像在 D:\DOS，不提交）；`HD=` 上传 C:，`ISO=` 把光盘映像放进 D: |
| `node tools/mkiso.ts <目录> <输出.iso> [卷标]` | 生成测试用的 ISO9660 光盘映像；配合 `ISO=映像 BOOT=C node tools/boot.ts - <C: 映像> …` 检查光盘变成的 D:（src/machine/iso.ts） |
| `node tools/trace-fpu.ts <TP 程序.EXE> [参数] [F2 或 3E:EC]` | 借用 Turbo Pascal 程序里的 8087 仿真器，统计一条浮点指令或 Sin/Cos 等函数执行的 8086 指令和循环 |
| `node tools/disasm-check.ts` | 改了反汇编器（需要 ../shared/test-data/8088/） |
| `node tools/run-exe.ts <EXE> [命令行] [条数] [截图.png]` | 看一个 DOS 程序用到了哪些中断、端口和没实现的功能；同目录的文件放进虚拟磁盘，图形模式可存截图 |
| `node tools/ui-bgi.mjs <截图目录> <EXE> [x,y ...]` | 改了平面模式：在浏览器里运行 BGI 图形程序并单击（用户的 D:OLDgraphdmoGRAPHDMO.EXE，不提交） |
| `URL=http://localhost:5173/ node tools/ui-startup-check.mjs` | 改了启动入口、设备配置、冷/热启动 |
| `URL=… node tools/ui-export-check.mjs` | 改了编辑器新建/替换、生成 EXE/COM |
| `URL=… node tools/ui-capture-check.mjs` | 改了鼠标/键盘捕获 |
| `URL=… node tools/ui-snapshot-check.mjs` | 改了快照，或给设备加了新状态（`PRODUCTION_URL` 可验证生产版恢复） |
| `URL=… node tools/ui-sound-check.mjs` | 改了 SB16 或 PCM 输出 |

新功能要加测试；新的汇编语法要在 `tests/ml/` 加一个 ML 对照程序。

### 发布

提交并推送到 main，GitHub Actions 会运行测试、编译并更新 GitHub Pages 上的网页。

### 需要记住的坑

- `vite.config.ts` 的构建目标必须是 `es2022`：默认目标会把类字段改写成 `defineProperty`，CPU 模拟慢 40% 左右，386 的原机速度会跟不上。
- CPU 核心（src/cpu/cpu.ts）是 8088/286/386/486 共用的。改了以后三个都要跑：`npm run test:cpu`（8088，约 1 分钟）、`npm run test:cpu386`（386 实模式，约 20 秒）、`npx vitest run`（286/386 保护模式）。8088/286 的快速路径（pushN/popN、readLin 不查 16MB 边界）是为了速度特意分开的。
- **速度相关（0.55~0.59 的提速靠这些，改代码时别破坏）**：
  - 找瓶颈：`node --cpu-prof tools/bench-boot.ts …` 看函数和行的自身时间；再和 `--max-inlined-bytecode-size-cumulative=8000` 的结果逐函数对比，差别大的地方就是 V8 内联预算（每个函数约 920 字节码）不够、没被内联的调用。浏览器里改不了这个参数，只能改代码
  - 每条指令都走的路径（`Machine.runLoop → exec1 → cpu.step`、`advanceInstr`）要保持小；不常用的分支放进单独的函数
  - 虚拟时间 `clock` 是小数：作为参数传给没被内联的函数时 V8 每次都在堆上分配，所以热路径上的函数不带小数参数（`advanceInstr()` 从字段里读）
  - 取指令窗口（`fLo/fHi/fDelta`）：每条指令开始时核对 CS 基址、界限、CPL、CR0、A20；作废 TLB 时一起作废（`fetchKey = -1` 的地方）
  - 段的快速界限（`rdMax/wrMax`）：改了 `cLimit`、`cAccess`、`cNull` 之后必须调用 `segFast(i)`
  - 中断请求线 `cpu.irqCheck`：8259、鼠标的状态变了要通过 `onChange` 通知；新加的中断来源如果不经过 8259 的 `raise/lower`，也要把 `irqCheck` 置成 true
  - 串口和鼠标按事件推进（`Machine.serialNext`）：程序读写串口寄存器会置 `UART.touched`；新外设接到串口上时（不是串口鼠标）会自动退回每条指令推进
  - 历史记录约占 20% 的时间，所以从磁盘启动时默认不记录（工具栏"记录"）
- 机器的 `run()` 要按虚拟时间（`untilClock`）限制，不能只按指令条数：等磁盘、HLT 时一条"指令"可能走过很长的虚拟时间，双机会失去同步。
- 2003 年的 send.asm/receive.asm 在仓库外（`d:\asmperfect\`），不提交；依赖它们的测试找不到文件时自动跳过。它们只有在"286/386 + 虚拟串口 + DOS 文件操作消耗时间"下才能成功，原因见 README 和提交记录。
- 快照（src/machine/snapshot.ts）：设备加了新的内部状态，要同时加进快照；格式变了要升版本号，并保留读取旧版本（现在是 v2，能读 v1，tests/fixtures/snapshot-v1.asmsnap）。
- 改 PIT 2 号通道之后，从磁盘启动的校验和会变（读 61h 位 5 的程序行为不同），不能拿来和改之前的直接比。
- 界面里的调试对象 `window.__app` 只在开发版里有，正式版没有。
- Windows 9x 的 32 位驱动会验证 BIOS 是否真的经过硬件端口：ESDI_506 检查 INT 13h 读硬盘是否访问 IDE 端口，HSFLOP 截获 INT 13h 写软盘时 DOR（3F2h）的电机位来找软驱。高层模拟的 BIOS 功能如果有对应的真实硬件访问，要在 ROM 里用客体指令做（diskrom.ts），不能只在 JavaScript 里完成。HSFLOP 找不到软驱时会经空指针改坏 INT 1Ah 向量，且把结果缓存在注册表（cdrvs/cIOSFlop），修好以后旧安装仍会出错。
