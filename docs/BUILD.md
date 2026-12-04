# 编译、烧录与部署

目标硬件：**ESP32-S3-N16R8**（16 MB flash，8 MB octal PSRAM）。
本文的命令均在 ESP-IDF 环境中执行（Windows PowerShell / CMD，或 Linux/macOS 的 bash）。

## 1. 环境要求

| 项 | 要求 |
|----|------|
| ESP-IDF | v5.0 及以上（推荐 v5.1 / v5.2） |
| Python | 3.8+（ESP-IDF 自带虚拟环境） |
| 串口驱动 | CH343 / CP210x（按开发板而定） |
| Node.js | **可选**，只有修改前端资源后重新打包时才需要 |
| 磁盘 | 约 2 GB（工具链 + 构建产物） |

安装好 ESP-IDF 后，每个新终端先导出环境：

```bash
# Windows
%IDF_PATH%\export.bat

# Linux / macOS
. $IDF_PATH/export.sh
```

## 2. 目录约定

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
docs/                       本目录
```

## 3. 首次构建

```bash
cd esp32-PartyBox

idf.py set-target esp32s3      # 只做一次；会生成 sdkconfig
idf.py build
```

`idf.py set-target` 会把 `sdkconfig.defaults` 合并进 `sdkconfig`。
**如果你之前用别的 target 构建过，先删除 `sdkconfig` 和 `build/` 再执行 set-target。**

构建成功会输出：

```
Project build complete. To flash, run:
 idf.py flash
```

### 3.1 sdkconfig.defaults 里的关键项

| 配置 | 值 | 原因 |
|------|-----|------|
| `CONFIG_ESPTOOLPY_FLASHSIZE_16MB` | 16 MB | N16R8 的 flash 容量 |
| `CONFIG_SPIRAM` / `MODE_OCT` / `80M` | 开 | N16R8 是 **octal** PSRAM |
| `CONFIG_SPIRAM_USE_MALLOC` | 开 | 让 16 KiB JSON 暂存进入 PSRAM |
| `CONFIG_PARTITION_TABLE_CUSTOM` | 开 | 使用 `partitions.csv` |
| `CONFIG_HTTPD_WS_SUPPORT` | 开 | 不开则 `/ws` 处理器被编译掉 |
| `CONFIG_LWIP_MAX_SOCKETS` | 16 | httpd 需要 13 个 socket |
| `CONFIG_ESP_MAIN_TASK_STACK_SIZE` | 8192 | 启动阶段解析配置与初始化 |

### 3.2 分区表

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

## 4. 烧录

```bash
# Windows
idf.py -p COM3 flash monitor

# Linux
idf.py -p /dev/ttyUSB0 flash monitor
```

`monitor` 的退出键是 `Ctrl+]`。

如果需要完整擦除（例如换过分区表）：

```bash
idf.py -p COM3 erase-flash
idf.py -p COM3 flash monitor
```

首次烧录后，串口日志应出现：

```
I (xxx) partybox: ESP32 chip rev 0.2, 2 core(s)
I (xxx) partybox: flash 16384 KB, free heap xxx KB, PSRAM 8192 KB
I (xxx) partybox: firmware v1.0.0 on partition factory
I (xxx) pb_storage: spiffs mounted: 0/1048576 bytes used
I (xxx) pb_wifi: station connected, IP 192.168.1.42
I (xxx) pb_http: http server on port 80, 6 web assets
I (xxx) partybox: PartyBox ready: 2 rooms max, robots on
```

看到 `PartyBox ready` 即启动完成。

## 5. Wi-Fi 配置

设备工作在 **Station** 模式，连接家庭 2.4 GHz 路由器。
（ESP32-S3 不支持 5 GHz，务必确认路由器开启了 2.4 GHz 频段。）

### 方式 A：配网热点（首次使用推荐）

设备没有保存 Wi-Fi 时，或连续 8 次连接失败且 `ap_fallback` 开启时，会启动热点：

| 项 | 值 |
|----|-----|
| SSID | `PartyBox-Setup` |
| 密码 | `partybox` |
| 设备地址 | `http://192.168.4.1/` |

步骤：

1. 手机连接 `PartyBox-Setup`；
2. 打开 `http://192.168.4.1/admin`；
3. 在「Wi-Fi 连接」里点「扫描附近网络」或手动填写 SSID / 密码；
4. 保存 —— 设备立即断开并重连，`wifiApplied: true`；
5. 连接成功后热点自动关闭；
6. 在「设备状态」里查看新的 IP，用该 IP 访问游戏页面。

### 方式 B：直接调用 API

```bash
curl -X POST http://192.168.4.1/api/config \
     -H "Content-Type: application/json" \
     -d '{"wifi":{"ssid":"HomeWiFi","password":"secret123"}}'
```

返回 `{"ok":true,"saved":true,"wifiApplied":true}`。若已设置管理令牌，加 `-H "X-Admin-Token: <token>"`。

### 方式 C：串口命令（无需网页）

不提供专用串口命令；串口仅用于查看日志。
如果设备连不上任何网络，用方式 A 恢复。

### 5.1 主机名

默认主机名为 `partybox`，设备会通过 DHCP 通告该名字。
支持 mDNS 的网络里可以直接用 `http://partybox.local/` 访问；
其他环境请使用路由器分配的 IP。

## 6. OTA 在线更新

### 6.1 网页上传

1. 打开 `http://<设备IP>/admin`；
2. 「固件更新（OTA）」选择 `build/partybox.bin`；
3. 点「上传并更新」，进度条走完设备自动重启；
4. 刷新页面，确认「设备状态」里的版本号已更新。

### 6.2 命令行上传

```bash
curl -X POST http://<设备IP>/api/ota \
     -H "Content-Type: application/octet-stream" \
     -H "X-Admin-Token: <token>" \
     --data-binary @build/partybox.bin
```

注意：

- 上传的是 `build/partybox.bin`（应用镜像），**不是** `partybox.bin` 之外的合并镜像；
- 镜像大小必须 ≤ 6 MB；
- 写入失败或校验失败会调用 `esp_ota_abort()`，当前固件继续运行，不会变砖；
- 成功后设备重启进入另一分区，`/api/status` 的 `device.partition` 会变成 `ota_0` / `ota_1`。

### 6.3 回滚

ESP-IDF 的 OTA 回滚默认未启用（`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` 未设置）。
若新固件启动失败，可串口重新 `idf.py flash` 恢复；
或在管理后台点「恢复出厂」（只清配置与战绩，不切分区）。

## 7. 修改前端后重新打包

前端源码在 `main/web/`，构建时并不直接读取它们 —— 固件使用的是
`main/web_assets.c` 中已提交的 gzip 数据。修改 `main/web/*` 后必须重新生成：

```bash
node tools/build_web_assets.js     # 需要 Node.js 16+
idf.py build
```

`build_web_assets.js` 会：

1. 读取 6 个资源文件；
2. 对 ≥ 512 字节的文件做 gzip（只在确实变小时才用）；
3. 生成 `main/web_assets.c` / `main/web_assets.h`（C 字节数组 + 资源表）。

提交时把生成的 `web_assets.c` 一起提交，别人没有 Node 也能直接构建。

## 8. 主机单元测试（不需要硬件）

核心库不依赖 ESP-IDF，可在 PC 上验证：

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
1606 passed, 0 failed
```

脚本把中间产物写到 `$TMPDIR/pb_host_test`，不污染仓库。
测试覆盖牌模型、牌型、五款游戏完整对局、JSON、配置、战绩、大厅、机器人确认、
断线重连与结算。任何一处规则改动都应先跑这套测试。

## 9. 常用构建问题速查

| 现象 | 处理 |
|------|------|
| `CONFIG_HTTPD_WS_SUPPORT` 未开导致 `/ws` 404 | 确认 `sdkconfig.defaults` 生效，必要时 `idf.py menuconfig` 手动开 |
| `httpd_start` 失败、`LWIP_MAX_SOCKETS` 报错 | 确认 `CONFIG_LWIP_MAX_SOCKETS=16` |
| 找不到 `web_assets.h` | 确认 `main/web_assets.c/.h` 已提交，或先跑 `node tools/build_web_assets.js` |
| PSRAM 初始化失败 | 板子不是 octal PSRAM 时把 `CONFIG_SPIRAM_MODE_OCT` 改为 `CONFIG_SPIRAM_MODE_QUAD` |
| 烧录后反复重启 | 多为供电不足或 PSRAM 模式不匹配，先 `erase-flash` 再烧 |
| 镜像超过 2 MB | 检查是否误把大量资源放进了 `web/`；gzip 后仍超限则缩小前端 |

更多故障现象见 `docs/TROUBLESHOOTING.md`。

## 10. 验收清单

上线前逐项确认：

- [ ] 设备启动日志出现 `PartyBox ready`
- [ ] `http://<IP>/` 能打开游戏页面（无 CDN 请求）
- [ ] `http://<IP>/admin` 能打开管理后台
- [ ] 4–8 台设备能同时进入大厅
- [ ] 能创建 2 个房间并分别开局
- [ ] 斗地主、跑得快各打完一整局并看到 `result`
- [ ] 断网/刷新后能用令牌回到原座位
- [ ] 战绩与排行榜有数据
- [ ] OTA 上传后版本号变化、设备正常重启
