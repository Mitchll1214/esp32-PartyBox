# 从一块新板子到能开局：编译、烧录与部署

这份教程面向**第一次接触 ESP32** 的人。你只需要：一块板子、一根能传数据的 USB 线、
一台电脑。全程大约 40 分钟，其中大部分时间在等 ESP-IDF 下载和第一次编译。

> 已经有 ESP-IDF 环境、只想知道命令的人，直接看 [第 5 节](#5-首次构建)
> 和 [第 6 节](#6-烧录)。

## 0. 你会做的事

| 步骤 | 内容 | 大致耗时 | 判断成功的标志 |
|------|------|----------|----------------|
| [1](#1-先确认你的板子) | 确认板子的 flash / PSRAM 规格 | 10 分钟 | 知道自己是 16 MB / 8 MB |
| [2](#2-在电脑上安装-esp-idf) | 安装 ESP-IDF v5.x | 20–40 分钟 | `idf.py --version` 有输出 |
| [3](#3-插上板子驱动与串口) | 装驱动、找到 COM 口 | 5 分钟 | 设备管理器里出现 COMx |
| [4](#4-获取代码) | 拿到本工程源码 | 2 分钟 | 目录里有 `CMakeLists.txt` |
| [5](#5-首次构建) | `idf.py set-target` + `build` | 5–15 分钟 | 出现 `Project build complete` |
| [6](#6-烧录) | 写入固件 | 1–3 分钟 | 进度到 100% |
| [7](#7-看日志判断是否启动成功) | 看串口日志 | 1 分钟 | 出现 `PartyBox ready` |
| [8](#8-首次配网) | 连热点、填 Wi-Fi | 5 分钟 | 日志出现 `station connected` |
| [9](#9-开局验证) | 用手机开局 | 5 分钟 | 大厅里能创建房间 |

如果哪一步卡住，先看 [第 11 节](#11-常见问题速查)，那里的症状都是按实际报错写的。

### 0.1 除了板子，你还需要什么

| 需要 | 说明 | 缺了会怎样 |
|------|------|-----------|
| 一根**能传数据**的 USB 线 | 很多板子附带的线只有电源两芯 | 电源灯会亮，但电脑完全看不到设备 |
| 板子 USB 口匹配的线头 | 新板子多为 Type-C，老板子是 Micro-USB | 插不上 |
| 一台 Windows 10/11 电脑 | macOS / Linux 也可以，见 [2.2](#22-macos--linux) | — |
| 一部手机 | 用来连配网热点、验证开局 | 电脑浏览器可以代替 |
| 一个 2.4 GHz 的 Wi-Fi | 家里路由器，**或**手机热点 | 没路由器也能玩，见 [8.6](#86-没有路由器用手机热点) |

不需要买：外接天线（板载 PCB 天线够用）、外部电源（USB 供电足够）、
杜邦线或任何外设（本项目不接任何传感器和屏幕）。

### 0.2 顺序别跳

1. **看清板子型号**（[第 1 节](#1-先确认你的板子)）—— 规格不对，后面全部白费；
2. **装 ESP-IDF**（[第 2 节](#2-在电脑上安装-esp-idf)）—— 只做一次，约半小时；
3. **编译 → 烧录 → 配网**（[第 5 节](#5-首次构建) 起）—— 之后每次改代码只重跑其中两条命令。

---

## 1. 先确认你的板子

**这一步不能跳过。** 本工程对硬件有硬性要求，买错型号的话后面所有步骤都会失败，
而且报错信息（反复重启、找不到 PSRAM）看起来和硬件无关。

### 1.1 三条硬性要求

| 项 | 要求 | 为什么 |
|----|------|--------|
| 芯片 | **ESP32-S3** | 代码用了 S3 的 USB / PSRAM / 双核特性 |
| Flash | **16 MB** | 分区表规划了 15 MB 多：factory 2 MB + 两个 OTA 各 6 MB + SPIFFS 1 MB |
| PSRAM | **8 MB octal** | `sdkconfig.defaults` 里开了 `CONFIG_SPIRAM_MODE_OCT` |

对应最常见的型号是 **ESP32-S3-WROOM-1 N16R8**（N=16 MB flash，R8=8 MB PSRAM）。
开发板商品页通常写成 "ESP32-S3 N16R8" 或 "ESP32-S3 DevKitC-1 N16R8"。

### 1.2 从外观上认

板子背面或屏蔽罩上通常有一行丝印，例如：

```
ESP32-S3-WROOM-1  N16R8
```

- `N16` → 16 MB flash
- `R8` → 8 MB PSRAM（这个型号的 PSRAM 是 octal，正好匹配）

如果只写 `ESP32-S3-WROOM-1` 没写 N/R，就是默认配置（通常 N4R2 或 N8），
**不满足要求**，看 [1.4](#14-板子不符合要求怎么办)。

### 1.3 用命令确认（最可靠）

装好 ESP-IDF 之后（第 2 节），插上板子执行：

```bash
# Windows（在 ESP-IDF 命令行里）
esptool.py --port COM3 flash_id

# macOS / Linux
esptool.py --port /dev/ttyUSB0 flash_id
```

把 `COM3` 换成你自己的口（见 [3.2](#32-找到-com-口)）。输出里看两行：

```
Chip is ESP32-S3 (QFN56) (revision v0.2)
Features: WiFi, BLE, Embedded PSRAM 8MB (AP_3v3)
...
Detected flash size: 16MB
```

- `Chip is ESP32-S3` → 芯片对
- `Embedded PSRAM 8MB` → PSRAM 对（没有这一行说明没有 PSRAM）
- `Detected flash size: 16MB` → flash 对

三行都对，直接跳到 [第 2 节](#2-在电脑上安装-esp-idf)。
其实第 2 节要先做才能跑这条命令，顺序上先装环境再回来确认也完全可以。

### 1.4 板子不符合要求怎么办

| 你的情况 | 能不能跑 | 怎么办 |
|----------|----------|--------|
| ESP32-S3，16 MB flash，8 MB **octal** PSRAM | ✅ 直接可用 | 不用改任何东西 |
| ESP32-S3，16 MB flash，8 MB **quad** PSRAM | ⚠️ 改一个配置 | 见下面「PSRAM 模式」 |
| ESP32-S3，16 MB flash，**无** PSRAM | ⚠️ 改两个配置 | 见下面「没有 PSRAM」 |
| ESP32-S3，8 MB flash | ❌ 默认分区表放不下 | 见下面「flash 只有 8 MB」 |
| ESP32（非 S3）、ESP32-C3、ESP32-S2 | ❌ | 换板子 |

**PSRAM 模式（quad）**：编辑 `sdkconfig.defaults`，把

```ini
CONFIG_SPIRAM_MODE_OCT=y
```

改成

```ini
CONFIG_SPIRAM_MODE_QUAD=y
```

**没有 PSRAM**：删掉或注释掉这两行

```ini
CONFIG_SPIRAM=y
CONFIG_SPIRAM_MODE_OCT=y
```

程序会自动把 16 KiB 的 JSON 暂存缓冲放到内部 RAM（日志里会打印
`json scratch: ... in internal RAM (no PSRAM)`），功能不受影响，只是余量小一些。

**flash 只有 8 MB**：本仓库的 `partitions.csv` 需要约 15 MB，装不下。
需要自己重排分区表，原则是：

1. 两个 OTA 槽必须**等大**（ESP-IDF 硬性要求）；
2. 每个 app 分区 ≥ 固件大小（当前固件约 1.4–1.8 MB）；
3. app 分区偏移要按 64 KB 对齐；
4. 最后留一块给 SPIFFS（≥ 256 KB 即可存战绩）。

8 MB 板子可以直接用下面这份 `partitions-8mb.csv`（已校验放得下，末尾余 448 KB）：

```csv
# ESP32-S3-N8 (8 MB flash) —— 可选替代分区表
# Name,     Type, SubType,  Offset,    Size,      Flags
nvs,        data, nvs,      0x9000,    0x4000,
otadata,    data, ota,      0xd000,    0x2000,
phy_init,   data, phy,      0xf000,    0x1000,
factory,    app,  factory,  0x10000,   0x200000,
ota_0,      app,  ota_0,    0x210000,  0x280000,
ota_1,      app,  ota_1,    0x490000,  0x280000,
spiffs,     data, spiffs,   0x710000,  0x80000,
```

用法：把上面内容存成 `partitions-8mb.csv`，然后改 `sdkconfig.defaults` 里的一行

```ini
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions-8mb.csv"
```

改完分区表**必须先** `idf.py erase-flash` 再烧录，否则旧 NVS 布局会和新偏移冲突。

> 这份表里 OTA 槽是 2.5 MB，对当前 1.8 MB 的固件够用；但以后前端继续变大时
> 会先撞到这个上限。如果要长期开发，直接用 16 MB 的板子更省心 —— N16R8 是最常见的
> 规格，和 N8 的价格差别很小。

---

## 2. 在电脑上安装 ESP-IDF

本项目需要 **ESP-IDF v5.1 及以上**（推荐 v5.2 LTS 或更新的 5.x）。
v4.x 编译不过，不要用。

### 2.1 Windows（推荐，最简单）

1. 打开 <https://dl.espressif.com/dl/esp-idf/>；
2. 下载 **ESP-IDF Tools Installer**（离线安装包，约 1 GB）；
3. 选 **v5.2** 或更新的 5.x 版本，一路下一步；
4. 安装完成后，开始菜单里会出现 **ESP-IDF 5.x CMD** / **PowerShell**。

> 之后**所有命令都要在这个「ESP-IDF 命令行」里执行**，不要用普通的 cmd。
> 它已经帮你设好了 `IDF_PATH`、工具链和 Python 环境。
> 如果误开了普通命令行，先执行 `%IDF_PATH%\export.bat`。

验证：

```bash
idf.py --version
```

应该输出类似 `ESP-IDF v5.2.1`。

### 2.2 macOS / Linux

```bash
mkdir -p ~/esp && cd ~/esp
git clone -b v5.2.1 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf
./install.sh esp32s3
. ./export.sh          # 每个新终端都要执行一次
```

验证 `idf.py --version`。

Linux 还需要把当前用户加入 `dialout` 组（否则打不开串口）：

```bash
sudo usermod -aG dialout $USER
# 重新登录后生效
```

### 2.3 只想确认环境能用

```bash
idf.py --version
python --version       # 3.8+
```

两个命令都有输出就可以继续。

### 2.4 Windows：从零到烧录的一条命令流

环境装好（[2.1](#21-windows推荐最简单)）、代码拿到（[第 4 节](#4-获取代码)）之后，
剩下的操作只有下面这几条。在 **ESP-IDF 5.x CMD** 里、从工程根目录逐段复制：

```bat
:: 0) 确认环境（只打印版本号，秒回）
idf.py --version

:: 1) 第一次：设定目标芯片（只做一次，生成 sdkconfig）
idf.py set-target esp32s3

:: 2) 编译（首次 5–15 分钟，之后增量只要几秒）
idf.py build

:: 3) 确认镜像体积（应小于 2 MB）
idf.py size

:: 4) 烧录并直接看日志（Ctrl+] 退出监视器）
idf.py -p COM3 flash monitor
```

把 `COM3` 换成 [3.2](#32-找到-com-口) 里看到的端口。
**改完代码后只需要重复第 2 步和第 4 步**，`set-target` 不再需要。

---

## 3. 插上板子：驱动与串口

### 3.1 装驱动

看板子 USB 口旁边那颗串口芯片的丝印：

| 丝印 | 驱动 | 备注 |
|------|------|------|
| `CH343` / `CH340` | WCH 官网 | 最常见的国产开发板 |
| `CP2102` / `CP210x` | Silicon Labs 官网 | 官方 DevKitC 常用 |
| `FT232` | FTDI 官网 | 较少见 |
| 没有串口芯片（直连 USB） | **不需要驱动** | ESP32-S3 原生 USB，Win10/11 自带 |

Windows 装完驱动后，**设备管理器 → 端口 (COM 和 LPT)** 里会出现
`USB-SERIAL CH340 (COM3)` 这样的条目。记住这个 COM 号。

### 3.2 找到 COM 口

插拔一次板子，观察设备管理器里哪一项出现又消失 —— 那一项就是它。

命令行方式（Windows）：

```bash
# 在 ESP-IDF 命令行里
python -m serial.tools.list_ports
```

Linux / macOS：

```bash
ls /dev/ttyUSB* /dev/ttyACM*
```

- `ttyUSB0` → 板子上有 CH340/CP210x 之类的串口芯片
- `ttyACM0` → ESP32-S3 原生 USB

### 3.3 一个 USB 口还是两个？

很多 ESP32-S3 开发板有**两个** Type-C 口，各家丝印不一样：

| 口 | 常见丝印 | 背后接的是什么 | 能烧录吗 |
|----|---------|---------------|---------|
| UART 口 | `UART` / `COM` / `USB-UART` | 板载 USB 转串口芯片（CH340 / CP210x） | ✅ **推荐用这个** |
| 原生 USB 口 | `USB` / `OTG` / `USB-OTG` | 芯片内置的 USB-Serial-JTAG | ✅ 也能烧，但不推荐 |

**为什么推荐 UART 口**：它在芯片没启动、甚至固件跑飞的时候照样能连上，
排查「板子到底坏没坏」时拿到的信息最多。原生 USB 口依赖芯片内部的 USB 外设
正常工作，固件把 USB 配置弄坏时它会一起失联。

**插了原生 USB 口会看到什么**：设备管理器里出现的是
`USB JTAG/serial debug unit`，而不是 `USB-SERIAL CH340 (COM3)`。
Win10/11 一般能直接用，`idf.py -p COMx flash` 多半也能跑通；
如果 esptool 报 `Failed to connect`，直接换另一个口就行，不用折腾驱动。

---

## 4. 获取代码

```bash
git clone <仓库地址> esp32-PartyBox
cd esp32-PartyBox
```

没有 git 的话，下载 ZIP 解压也可以，只要保证根目录下有 `CMakeLists.txt`、
`partitions.csv`、`sdkconfig.defaults`、`main/`、`components/`。

目录结构（后面会用到）：

```
CMakeLists.txt              工程入口（project(partybox)）
partitions.csv              自定义分区表
sdkconfig.defaults          ESP32-S3 / PSRAM / HTTP / WebSocket 默认值
components/partybox_core/   纯 C 游戏核心（无 ESP-IDF 依赖）
main/                       ESP-IDF 设备层 + 前端源码
  web_assets.c              已生成并提交的内嵌前端（gzip）
tests/host/test_core.c      主机单元测试
tools/host_test.sh          主机测试脚本
tools/build_web_assets.js   前端打包脚本
```

---

## 5. 首次构建

```bash
cd esp32-PartyBox

idf.py set-target esp32s3      # 只做一次
idf.py build
```

`set-target` 会把 `sdkconfig.defaults` 合并进 `sdkconfig`。

> **如果你之前用别的 target 构建过**（目录里已经有 `sdkconfig` 和 `build/`），
> 先删掉它们再执行 `set-target`，否则会沿用旧配置：
>
> ```bash
> rm -rf build sdkconfig sdkconfig.old     # Windows PowerShell: Remove-Item -Recurse -Force build,sdkconfig
> ```

构建成功会输出：

```
Project build complete. To flash, run:
 idf.py flash
```

看一下镜像有多大：

```bash
idf.py size
```

总大小应在 1.8 MB 以内（factory 分区 2 MB）。

### 5.1 sdkconfig.defaults 里的关键项

| 配置 | 值 | 原因 |
|------|-----|------|
| `CONFIG_ESPTOOLPY_FLASHSIZE_16MB` | 16 MB | N16R8 的 flash 容量 |
| `CONFIG_SPIRAM` / `MODE_OCT` / `80M` | 开 | N16R8 是 **octal** PSRAM |
| `CONFIG_SPIRAM_USE_MALLOC` | 开 | 让 16 KiB JSON 暂存进入 PSRAM |
| `CONFIG_PARTITION_TABLE_CUSTOM` | 开 | 使用 `partitions.csv` |
| `CONFIG_HTTPD_WS_SUPPORT` | 开 | 不开则 `/ws` 处理器被编译掉，牌桌无法通信 |
| `CONFIG_LWIP_MAX_SOCKETS` | 16 | httpd 需要 13 个 socket，默认 10 会让 `httpd_start` 失败 |
| `CONFIG_ESP_MAIN_TASK_STACK_SIZE` | 8192 | 启动阶段解析配置与初始化 |

### 5.2 分区表

`partitions.csv`：

| 分区 | 类型 | 偏移 | 大小 | 用途 |
|------|------|------|------|------|
| `nvs` | data/nvs | 0x009000 | 16 KB | 配置与 OTA 状态 |
| `otadata` | data/ota | 0x00D000 | 8 KB | 启动分区选择 |
| `phy_init` | data/phy | 0x00F000 | 4 KB | RF 校准 |
| `factory` | app/factory | 0x010000 | 2 MB | `idf.py flash` 写入的镜像 |
| `ota_0` | app/ota_0 | 0x210000 | 6 MB | OTA 槽 A |
| `ota_1` | app/ota_1 | 0x810000 | 6 MB | OTA 槽 B |
| `spiffs` | data/spiffs | 0xE10000 | 1 MB | 战绩文件 |

两个 OTA 槽必须等大（ESP-IDF 要求），因此都是 6 MB。
固件（含内嵌前端）约 1.4–1.8 MB，2 MB 的 factory 分区留有充足余量。

---

## 6. 烧录

板子保持插着，执行：

```bash
# Windows
idf.py -p COM3 flash

# macOS / Linux
idf.py -p /dev/ttyUSB0 flash
```

正常输出：

```
...
Writing at 0x00010000... (100 %)
Wrote 1835008 bytes (xxxx compressed) at 0x00010000 in x.x seconds...
Hash of data verified.

Leaving...
Hard resetting via RTS pin...
```

### 6.1 烧不进去：手动进下载模式

如果出现：

```
Failed to connect to ESP32-S3: No serial data received.
```

说明板子没进下载模式。手动操作：

1. 按住板子上的 **BOOT**（有的板子标 `IO0`）；
2. 按一下 **RST**（或 `EN`），松开；
3. 再松开 BOOT；
4. 立刻重新执行 `idf.py -p COM3 flash`。

大多数板子会自动进下载模式，只有个别型号需要手动。

### 6.2 什么时候需要 erase-flash

```bash
idf.py -p COM3 erase-flash
```

需要擦全片的场景：

- 换过 `partitions.csv`（分区偏移变了）；
- 之前烧过别的项目，NVS 里有不兼容的数据；
- 板子在启动和重启之间来回跳（boot loop）且换了固件也没好。

擦完要**重新烧录**，擦除不会自动写入固件：

```bash
idf.py -p COM3 erase-flash flash monitor
```

### 6.3 提高烧录速度（可选）

默认 460800，线好的话可以到 921600：

```bash
idf.py -p COM3 -b 921600 flash
```

如果报 `Timed out waiting for packet header`，退回默认速度。

### 6.4 烧完直接看日志（推荐）

```bash
idf.py -p COM3 flash monitor
```

等价于 `flash` 之后再 `monitor`，省一次命令。第一次上电都用这个，
烧完立刻就能看到 [第 7 节](#7-看日志判断是否启动成功) 的启动日志。

### 6.5 不用 idf.py：直接用 esptool 烧

适合两种场景：只有 `build/` 产物、或者要把固件发给别人（对方不必装 ESP-IDF）。

先把 bootloader、分区表、应用合并成一个镜像：

```bash
esptool.py --chip esp32s3 merge_bin -o partybox-full.bin \
  --flash_mode dio --flash_size 16MB --flash_freq 80m \
  0x0     build/bootloader/bootloader.bin \
  0x8000  build/partition_table/partition-table.bin \
  0x10000 build/partybox.bin
```

对方拿到 `partybox-full.bin` 后，一条命令烧到 `0x0`：

```bash
esptool.py --chip esp32s3 -p COM3 -b 460800 write_flash 0x0 partybox-full.bin
```

> ESP-IDF v5 里命令名可能是 `esptool`（不带 `.py`），两个都试一下。
> 合并镜像烧的是 `0x0`，覆盖 bootloader + 分区表 + 应用，**不能**用来做 OTA
> —— OTA 只接受纯应用镜像 `partybox.bin`（见 [10.2](#102-命令行上传)）。

---

## 7. 看日志判断是否启动成功

烧录完直接进监视器：

```bash
idf.py -p COM3 monitor
```

**退出监视器：`Ctrl+]`**（不是 Ctrl+C）。

### 7.1 正常启动日志

第一次上电、还没有 Wi-Fi 配置时，应该看到这样的顺序：

```
I (312) partybox: ESP32 chip rev 0.2, 2 core(s)
I (322) partybox: flash 16384 KB, free heap 371 KB, PSRAM 8192 KB
I (332) partybox: firmware <git 描述> on partition factory
I (342) pb_storage: spiffs mounted: 0/1048576 bytes used
I (352) partybox: json scratch: 16384 bytes in PSRAM
I (362) partybox: records restored: 0
W (372) pb_wifi: setup AP 'PartyBox-Setup' started (http://192.168.4.1/)
I (382) partybox: device hostname: partybox
I (392) pb_http: http server on port 80, 6 web assets
I (402) partybox: open http://0.0.0.0/ in a browser on the same LAN
I (412) partybox: PartyBox ready: 2 rooms max, robots on
```

（行号和堆大小每次不同，不用对数字。）

### 7.2 三个关键判断点

| 看这行 | 说明 |
|--------|------|
| `flash 16384 KB, ... PSRAM 8192 KB` | 硬件识别正确。PSRAM 是 `0 KB` 说明 PSRAM 没配好 |
| `json scratch: 16384 bytes in PSRAM` | 内存分配成功。出现 `in internal RAM (no PSRAM)` 也能跑，但说明 PSRAM 没用上 |
| `PartyBox ready: 2 rooms max, robots on` | **启动完成** |

看到最后一行，板子就已经在正常工作了。

### 7.3 不正常的样子

| 日志 | 含义 | 去哪看 |
|------|------|--------|
| 反复打印 `ESP-ROM:esp32s3-...`，到不了 `partybox` | 复位循环 | [11.1](#111-反复重启--看不到-partybox-日志) |
| `Failed to init external RAM` | PSRAM 模式不对 | [11.2](#112-failed-to-init-external-ram) |
| `app partition is too small` | 分区表或 flash 大小不对 | [11.3](#113-app-partition-is-too-small) |
| `httpd start failed` | socket 数不够 | [11.4](#114-httpd-start-failed) |
| `spiffs mount failed` | 分区表没匹配 | [11.5](#115-spiffs-mount-failed) |

---

## 8. 首次配网

板子没有保存 Wi-Fi 时**一定会**先开一个配网热点（上面日志里的
`setup AP 'PartyBox-Setup' started`）。

### 8.1 连热点

| 项 | 值 |
|----|-----|
| SSID | `PartyBox-Setup` |
| 密码 | `partybox` |
| 管理地址 | `http://192.168.4.1/admin` |

用手机或电脑连上这个热点（连上后可能提示"无互联网连接"，正常，选"保持连接"），
浏览器打开 `http://192.168.4.1/admin`。

### 8.2 填 Wi-Fi

1. 在「Wi-Fi 连接」里点 **「扫描附近网络」**（约 5 秒）；
2. 从列表里点你家的 **2.4 GHz** 网络（ESP32-S3 不支持 5 GHz）；
3. 输入密码（**至少 8 位**，否则会被当成无效密码清空）；
4. 点保存。

保存后设备立刻断开重连，页面会短暂无响应，属正常。

### 8.3 确认连上了

回到串口监视器，应该看到：

```
I (xxxxx) pb_wifi: station connected, IP 192.168.1.42
```

这个 `192.168.1.42` 就是设备在你家网络里的地址。热点会自动关闭。

也可以在 `/api/status` 里看：

```bash
curl http://192.168.4.1/api/status     # 配网热点还没关时
curl http://192.168.1.42/api/status    # 拿到 IP 之后
```

看 `"wifi": { "state": "connected", "ip": "192.168.1.42" }`。

### 8.4 找不到设备 IP 的几种办法

1. 管理后台「设备状态」页直接显示；
2. 路由器后台的设备列表里找 `partybox`；
3. 支持 mDNS 的网络里直接访问 `http://partybox.local/`；
4. 还是不行就重新插拔板子，看串口日志里的 `station connected, IP ...`。

> 建议在路由器里给这台设备绑定一个固定 IP（DHCP 静态分配），
> 否则重启路由器后 IP 变了，大家存的链接就失效了。

### 8.5 换网络 / 输错了密码

连不上会重试 8 次，然后重新打开 `PartyBox-Setup` 热点。连上热点重新填即可。

如果热点也没出现，说明「连接失败时开启配网热点」被关掉了 —— 这个开关在
管理后台的 Wi-Fi 设置里，默认是开的。

### 8.6 没有路由器：用手机热点

家里没有 2.4 GHz 路由器，或者在宿舍、公司网络下（这类网络常开「AP 隔离」，
设备之间根本互相看不见），把手机热点当成家里的 Wi-Fi 即可，这是最省事的验证环境。

1. 手机打开个人热点，**频段设成 2.4 GHz**：
   - iPhone：设置 → 个人热点 → 打开「最大兼容性」；
   - Android：各家叫法不同，一般在「热点设置 → AP 频段」里选 2.4 GHz；
2. 热点密码设成 **≥ 8 位**（少于 8 位会被当成无效密码清空）；
3. 手机连上 `PartyBox-Setup`，在 `http://192.168.4.1/admin` 里填这个热点名和密码，保存；
4. 设备连上后，热点网段通常是 `192.168.43.x`（Android）或 `172.20.10.x`（iPhone），
   准确地址看串口日志的 `station connected, IP ...`；
5. 用手机浏览器打开 `http://<那个IP>/` 就能开局。

> 手机连自己开的热点，多数机型能正常访问，但部分系统会拦截。打不开就换第二台
> 手机或电脑连同一个热点。热点一直开着就能一直玩；手机关热点后设备会自动重试，
> 8 次失败后重新打开 `PartyBox-Setup`。

---

## 9. 开局验证

现在设备已经在局域网里跑起来了。

### 9.1 一个人先验证（用机器人补位）

1. 手机连**同一个 Wi-Fi**（不是 `PartyBox-Setup`）；
2. 浏览器打开 `http://192.168.1.42/`（换成你的 IP）；
3. 输入昵称 → 进入大厅；
4. 「开新桌」选 **斗地主**、3 人、底分 50 → 创建房间；
5. 因为只有你一个真人，点「开始游戏」时会弹确认：**同意让机器人补位**；
6. 12 秒内点同意 → 开局。

能打完一整局、看到结算页，就说明整套链路（牌桌、WebSocket、规则引擎、结算）都通了。

### 9.2 多人验证

让其他人连同一个 Wi-Fi，打开同一个地址，输入昵称后加入你的房间。
**房间状态为「进行中」时不能中途加入**，要等这手结束。

### 9.3 一次验证清单

| 检查项 | 预期 |
|--------|------|
| `http://<IP>/` | 打开游戏页面，无任何外部 CDN 请求 |
| `http://<IP>/admin` | 打开管理后台，显示设备状态 |
| 创建房间 | 大厅列表出现新房间 |
| 机器人补位 | 弹确认框，同意后开始 |
| 打出第一手牌 | 桌面显示牌型 |
| 结算页 | 每人得分，总分和为 0 |
| 刷新页面 | 用本地令牌回到原座位 |
| 战绩页 | 有刚才那一局 |

### 9.4 建议立刻做的两件事

1. **设置管理令牌**：默认没有令牌，同一局域网内任何人都能改配置、传固件。
   在「管理令牌」里填一个字符串并保存，之后所有写操作都要带 `X-Admin-Token`。
2. **改配网热点密码**：默认 `partybox` 众所周知。

---

## 10. 后续更新固件（OTA）

烧过一次之后，就不用再插 USB 了。

### 10.1 网页上传（推荐）

1. 电脑上重新 `idf.py build`；
2. 浏览器打开 `http://<设备IP>/admin`；
3. 「固件更新（OTA）」选择 `build/partybox.bin`；
4. 点「上传并更新」，进度条走完设备自动重启（约 1.5 秒）；
5. 刷新页面，确认版本号已更新。

### 10.2 命令行上传

```bash
curl -X POST http://192.168.1.42/api/ota \
     -H "Content-Type: application/octet-stream" \
     -H "X-Admin-Token: <你的令牌>" \
     --data-binary @build/partybox.bin
```

注意：

- 上传 `build/partybox.bin`（应用镜像），**不要**传 `bootloader.bin`、
  `partition-table.bin` 或合并镜像；
- 镜像必须 ≤ 6 MB（OTA 槽大小）；
- 写入或校验失败会自动中止，当前固件继续运行，不会变砖；
- 成功后设备重启进另一个槽，`/api/status` 的 `device.partition` 变成 `ota_0` / `ota_1`。

### 10.3 回滚

本项目没有启用 `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`，所以新固件起不来时
**不会自动回滚**。恢复办法只有插 USB 重新 `idf.py flash`。

> 所以：**每次 OTA 前先确认新固件在本地能正常启动**，或者手边留着 USB 线。

### 10.4 用 GitHub Actions 自动构建并发布

不想在本机装 ESP-IDF，或者想把「同一份固件」发给别人，可以交给仓库里的
[`.github/workflows/release-firmware.yml`](../.github/workflows/release-firmware.yml)。
它**只手动触发**，不会在每次 push 时自动跑。

**怎么触发**

1. 打开仓库的 **Actions** 页 → 左侧选 **Release firmware**；
2. 右上角 **Run workflow**，分支选默认分支（`main`）；
3. 填版本号，例如 `1.2.0`（可以带 `v` 前缀，也可以写 `1.2.0-rc1`）；
4. 按需勾选 *Pre-release* / *Draft*；
5. 点绿色的 **Run workflow**。

大约 10–15 分钟（首次拉取 ESP-IDF 镜像较慢）。

**它会依次做什么**

| 阶段 | 内容 |
|------|------|
| 前置检查 | 跑 `tools/host_test.sh`；`node tools/build_web_assets.js --check` 确认 `main/web_assets.c` 与 `main/web/` 内容一致 |
| 构建 | `idf.py -DPROJECT_VER=v<版本> set-target esp32s3` + `build`，镜像超过 2 MB 直接失败 |
| 打包 | 生成 `partybox-<版本>.bin`、`partybox-<版本>-full.bin`、`SHA256SUMS.txt` |
| 发布 | 打 tag → 推送 → 创建 GitHub Release 并附上三个文件 |

**版本号规则**

- 只接受 `1.2.3` 或 `1.2.3-rc1` 这类形式；`+build` 元数据不支持；
- 自动加 `v` 前缀，tag 和 Release 名都是 `v1.2.3`；
- 长度上限 31 字节 —— 固件里记录版本号的字段（`esp_app_desc_t.version`）只有 32 字节，
  超了会被截断，日志里的版本号就和 Release 对不上；
- **固件内嵌版本与 tag 一致**，所以串口日志里的
  `firmware v1.2.3 on partition factory` 能直接和 Release 对应。

**几个需要注意的行为**

- **只能从默认分支触发**。在别的分支点 Run workflow 会直接失败，避免把未合并的代码发成正式版本。
- **tag 冲突会拒绝**。如果 `v1.2.3` 已存在且指向别的提交，任务失败并提示；指向当前提交则允许重跑。
- **重跑是安全的**。构建成功但发布失败时，原样再跑一次即可，已存在的 Release 会被覆盖资产而不是报错。
- 产物里 `partybox-<版本>.bin` 用于 **OTA**，`-full.bin` 用于 **USB 首次烧录 / 救砖**。
  两者的用途见 [6.5](#65-不用-idfpy直接用-esptool-烧) 和 [10.1](#101-网页上传推荐)。

**在本地复现同样的固件**

```bash
idf.py -DPROJECT_VER=v1.2.3 set-target esp32s3
idf.py -DPROJECT_VER=v1.2.3 build
```

不传 `-DPROJECT_VER` 时，版本号来自 `git describe`，所以在没有 tag 的仓库里
日志会显示 commit 号而不是 `v1.2.3`。

---

## 11. 常见问题速查

### 11.1 反复重启 / 看不到 partybox 日志

串口反复打印 `ESP-ROM:esp32s3-...`，始终没有 `partybox` 开头的行。

| 可能原因 | 判断依据 | 处理 |
|----------|----------|------|
| 供电不足 | 接了 USB 集线器、长线、劣质线 | 换 USB 口/线，或外部 5V 供电 |
| PSRAM 模式不匹配 | 出现 `Failed to init external RAM` | 见 [11.2](#112-failed-to-init-external-ram) |
| 分区表与 flash 不匹配 | `partition table` / `invalid magic` | `idf.py erase-flash` 后重新烧 |
| 烧错 target | 之前 set-target 成 esp32 | 删 `sdkconfig`、`build/`，重新 `idf.py set-target esp32s3` |
| 固件过大 | `app partition is too small` | 见 [11.3](#113-app-partition-is-too-small) |

### 11.2 Failed to init external RAM

板子的 PSRAM 不是 octal 模式。

- 确认型号丝印是 `R8`（8 MB）；
- 如果是 quad PSRAM：把 `sdkconfig.defaults` 里的
  `CONFIG_SPIRAM_MODE_OCT=y` 改成 `CONFIG_SPIRAM_MODE_QUAD=y`；
- 完全没有 PSRAM：删掉 `CONFIG_SPIRAM=y` 和 `CONFIG_SPIRAM_MODE_OCT=y`。

改完要删 `sdkconfig` 重新 `set-target`，否则旧值不会更新。

### 11.3 app partition is too small

镜像超过了 2 MB 的 factory 分区。按可能性排序：

1. 板子 flash 不是 16 MB → 见 [1.4](#14-板子不符合要求怎么办)；
2. `partitions.csv` 被改过或没被用上 → 检查 `sdkconfig` 里
   `CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions.csv"`；
3. 前端资源异常膨胀 → 看 `idf.py size-components` 里哪个组件最大。

### 11.4 httpd start failed

多半是 socket 数不够：

```
E (xxx) pb_http: httpd start failed: ESP_ERR_HTTPD_ALLOC_MEM
```

确认 `sdkconfig.defaults` 里的 `CONFIG_LWIP_MAX_SOCKETS=16` 生效
（`idf.py menuconfig` → Component config → LWIP → Max number of open sockets）。

### 11.5 spiffs mount failed

`E (xxx) pb_storage: spiffs mount failed` 表示 `spiffs` 分区不存在或大小不对。

- 换过分区表但没擦除 → `idf.py erase-flash` 再烧；
- 板子 flash 小于 16 MB → 见 [1.4](#14-板子不符合要求怎么办)。

即使 SPIFFS 挂载失败，设备也能启动和开局，只是战绩不会保存到 flash。

### 11.6 烧录时报端口占用

```
A fatal error occurred: Could not open port COM3: Access is denied.
```

- 串口监视器还开着 → 先 `Ctrl+]` 退出；
- 串口助手 / Arduino IDE / 另一个 VS Code 窗口占着 → 关掉；
- 驱动没装好 → 回 [3.1](#31-装驱动)。

### 11.7 连不上 Wi-Fi

| 可能原因 | 判断依据 | 处理 |
|----------|----------|------|
| 用了 5 GHz | 路由器 5G/2.4G 分离 | 连 2.4 GHz 的 SSID |
| 密码错误或少于 8 位 | 日志反复 `STA_DISCONNECTED` | 重新填 ≥ 8 位密码 |
| 路由器开了 MAC 过滤 | 只有这台连不上 | 关闭过滤或加白名单 |
| 信号太弱 | RSSI < -80 | 靠近路由器，或改用手机热点 |
| 隐藏 SSID | 扫描列表里看不到 | 手动输入 SSID（区分大小写） |

### 11.8 能连上但页面打不开

- 确认手机和设备在**同一网段**（都是 `192.168.1.x`）；
- 关闭路由器的「AP 隔离 / 客户端隔离」——公司、校园网通常开着，这种网络下只能用手机热点；
- `http://partybox.local/` 依赖 mDNS，部分 Android 浏览器不支持，改用 IP。

### 11.9 改了前端但页面没变

固件用的是 `main/web_assets.c` 里已提交的 gzip 数据，**不会**直接读 `main/web/`。
改完前端必须重新打包：

```bash
node tools/build_web_assets.js     # 需要 Node.js 16+
idf.py build
```

改完可以先用 `node tools/build_web_assets.js --check` 确认内嵌数据和源码同步，
它会指出哪个文件过期、差在第几个字节。

### 11.10 想回到出厂状态

```bash
# 方法 A：网页
#   管理后台 → 危险操作 → 恢复出厂（清配置、游戏开关、战绩，不动固件）

# 方法 B：整片擦除后重烧（最彻底）
idf.py -p COM3 erase-flash flash
```

### 11.11 设备管理器里根本没有 COM 口

按顺序排查，绝大多数问题在前两条：

1. **换一根 USB 线。** 这是最常见的原因 —— 板子附带的线常常只有电源两芯，
   插上后板子的电源灯会亮，但电脑完全感知不到设备。换一根确认能传文件的线。
2. **换一个 USB 口。** 台式机前置面板的口常供电不足或经过劣质 hub，插到主板后置口。
3. **看有没有黄色感叹号。** 设备管理器里 `USB-SERIAL CH340` 带感叹号 = 驱动没装好，
   回 [3.1](#31-装驱动) 装对应驱动。
4. **两个 Type-C 口就换另一个试。** 见 [3.3](#33-一个-usb-口还是两个)。
5. **验证板子是否活着**：拔掉板子，按住 **BOOT** 再插 USB，看设备管理器有没有新设备出现。
   - 出现了 → 板子没坏，是自动下载电路的问题，按 [6.1](#61-烧不进去手动进下载模式) 手动进下载模式；
   - 仍然什么都不出现 → 线或板子有问题，先换线，再考虑退换板子。

### 11.12 烧录到一半断开

```
A fatal error occurred: Serial data stream stopped: Possible serial noise or corruption.
```

| 原因 | 处理 |
|------|------|
| 线太长或质量差 | 换短一点的线，或降速：`idf.py -p COM3 -b 115200 flash` |
| USB hub 供电不足 | 直插主板后置口 |
| 烧录时碰到了板子或线 | 重新烧一次，烧录期间别动 |
| 另一个程序在抢串口 | 关掉串口助手和别的 `monitor` 窗口 |

降速几乎总能烧成功，只是慢一点；先烧成功，再回头排查线材。

---

## 12. 修改前端后重新打包

前端源码在 `main/web/`，构建时并不直接读取它们 —— 固件使用的是
`main/web_assets.c` 中已提交的 gzip 数据。

```bash
node tools/build_web_assets.js     # 需要 Node.js 16+
idf.py build
```

`build_web_assets.js` 会：

1. 读取 6 个资源文件（`index.html`、`app.css`、`app.js`、`admin.html`、`admin.css`、`admin.js`）；
2. 对 ≥ 512 字节的文件做 gzip（只在确实变小时才用）；
3. 生成 `main/web_assets.c` / `main/web_assets.h`（C 字节数组 + 资源表）。

提交时把生成的 `web_assets.c` 一起提交，别人没有 Node 也能直接构建。

加了 `--check` 就只校验、不写文件：它把已提交的字节数组解压后和 `main/web/`
逐字节比对，过期时报出是哪个文件、差在哪。**不要**用「重新生成 + `git diff`」
判断是否同步 —— 不同 Node / zlib 版本压出的 gzip 流本来就不同，那样会误报。
发布工作流用的也是 `--check`。

```bash
node tools/build_web_assets.js --check
# main/web_assets.c is up to date (6 assets checked)
```

---

## 13. 主机单元测试（不需要硬件）

游戏核心不依赖 ESP-IDF，可以在等开发板到货之前先在电脑上验证：

```bash
sh tools/host_test.sh                 # 自动找 cc / gcc / clang
CC="zig cc" sh tools/host_test.sh     # 指定编译器
CC=gcc sh tools/host_test.sh
```

当前预期输出：

```
== host test build (cc)
== running
...
2292 passed, 0 failed
```

脚本把中间产物写到 `$TMPDIR/pb_host_test`，不污染仓库。
测试覆盖牌模型、牌型、六款游戏完整对局、JSON、配置、战绩、大厅、机器人确认、
断线重连与结算。任何一处规则改动都应先跑这套测试。

---

## 14. 上线验收清单

逐项打勾：

- [ ] `idf.py size` 显示镜像 < 2 MB
- [ ] 串口日志出现 `PartyBox ready: 2 rooms max, robots on`
- [ ] 日志显示 `PSRAM 8192 KB` 且 `json scratch: ... in PSRAM`
- [ ] 首次上电出现 `setup AP 'PartyBox-Setup' started`
- [ ] 配网后出现 `station connected, IP ...`
- [ ] `http://<IP>/` 能打开游戏页面（无 CDN 请求）
- [ ] `http://<IP>/admin` 能打开管理后台
- [ ] 一个人 + 机器人能打完一整局
- [ ] 2–8 台设备能同时进入大厅
- [ ] 能创建 2 个房间并分别开局
- [ ] 六款游戏（斗地主、跑得快、炸金花、掼蛋、麻将、牛牛）各打完一整局并看到结算
- [ ] 刷新/断网后能用令牌回到原座位
- [ ] 战绩与排行榜有数据
- [ ] 设置了管理令牌
- [ ] OTA 上传后版本号变化、设备正常重启

更多故障现象见 [`docs/TROUBLESHOOTING.md`](TROUBLESHOOTING.md)。
