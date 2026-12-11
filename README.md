# ESP32 PartyBox

<p align="center">
  <img src="./assets/readme/hero.svg" width="100%"
       alt="ESP32 PartyBox：基于 ESP32-S3 的局域网多人棋牌服务器；左侧是项目名与 2471 项主机测试等数据，右侧是斗地主牌桌示意（两名对手只见剩余张数，下方是自己的手牌）">
</p>

几个人连上同一个 Wi-Fi，用手机浏览器打开设备地址，就能开一桌斗地主、跑得快、
炸金花、掼蛋或四川麻将。
没有客户端、没有公网、没有云服务器——**一块 ESP32-S3 开发板就是主机**。

---

## 它能做什么

| 游戏 | 人数 | 状态 |
|------|------|------|
| 斗地主 | 3 | 完整实现：叫分、炸弹/王炸倍数、春天与反春天、欢乐明牌加倍 |
| 跑得快 | 3 / 4 | 完整实现：48 张牌、黑桃 3 先出 |
| 炸金花 | 2–6 | 完整实现：看牌翻倍、跟注/加注/弃牌、比牌摊牌 |
| 掼蛋 | 4 | 完整实现：两副牌、级牌、进贡制之外的升级与接风 |
| 四川麻将 | 4 | 完整实现：定缺、碰杠胡、血战到底、番型计分 |
| 牛牛 | 2–6 | 完整实现：五张凑十、五花/炸弹/五小牛倍数、庄闲结算 |

六款游戏共用同一套大厅、房间、座位、机器人、超时托管与结算逻辑，
逐项完成度见 [docs/STATUS.md](docs/STATUS.md)。

围绕牌局还带了一套完整的外围：大厅、房间与座位、准备与开局、机器人补位确认、
回合超时托管、断线重连、积分结算、排行榜、NVS 配置、SPIFFS 战绩持久化，
以及一个能改 Wi-Fi、传固件、清空战绩、恢复出厂的管理后台。

<p align="center">
  <img src="./assets/readme/flow.svg" width="100%"
       alt="一次出牌的完整链路：浏览器只发送操作意图，经 WebSocket 分派进入大厅与规则引擎，结果写入 NVS、SPIFFS 与 OTA 双分区；同一局的三个玩家各自只收到自己的手牌">
</p>

## 为什么这样设计

**ESP32 是唯一权威。** 洗牌、发牌、牌型合法性、胜负、积分全部在板子上算完，
浏览器只负责渲染服务器推来的 JSON，并把玩家的操作意图发回去。改前端改不出好牌，
也伪造不了别人的手牌。

**私有视图按座位裁剪。** 同一局里，服务端为每个玩家生成不同的 `game` 消息：
你自己的 `hand` 是真牌，对手位置只有 `cardsLeft` 张数。隔离做在服务端，不靠前端自觉。

**游戏核心是纯 C，不依赖 ESP-IDF。** `components/partybox_core` 一个 `esp_*` 头文件都不引用，
所以同一份源码既能在固件里跑，也能在 PC 上直接编译测试——不需要开发板就能验证规则。

**游戏通过适配器接入房间系统。** 大厅、座位、准备、开局、超时、结算完全不认识具体游戏，
只调用 `pb_game_t` 的 start / action / view / hint。斗地主和跑得快已经这样接进来，
后续加一款新游戏不需要碰房间与协议逻辑。

## 快速开始

需要 **ESP32-S3-N16R8**（16 MB flash + 8 MB octal PSRAM）和 ESP-IDF v5.x。

```bash
idf.py set-target esp32s3    # 只需一次
idf.py build
idf.py -p COM3 flash monitor # Linux/macOS 换成 /dev/ttyUSB0
```

首次上电没有 Wi-Fi 配置时，设备会开一个配网热点：

| 项 | 值 |
|----|-----|
| SSID | `PartyBox-Setup` |
| 密码 | `partybox` |
| 管理地址 | `http://192.168.4.1/admin` |

在管理后台填好家里的 Wi-Fi，设备重连后，同一网络下的手机或电脑打开
`http://<设备IP>/` 就能进大厅。设备 IP 可以在管理后台的设备状态里看到。

> 换过 board 或改过 `sdkconfig` 后如果启动异常，先 `idf.py -p COM3 erase-flash` 再烧。
> 完整步骤、分区表和 menuconfig 关键项见 [docs/BUILD.md](docs/BUILD.md)。

## 跑一次测试

不需要任何硬件，任意 C11 编译器即可：

```bash
sh tools/host_test.sh                 # 自动找 cc / gcc / clang / zig cc
CC="zig cc" sh tools/host_test.sh     # 或显式指定编译器
```

当前结果：

```
2471 passed, 0 failed
```

覆盖牌模型与编码、洗牌确定性、牌型识别与比较（含炸弹、飞机、连对边界）、
斗地主完整对局与明牌加倍、跑得快 3 人与 4 人、炸金花下注与牌型比较、
掼蛋升级与接风、四川麻将定缺 / 碰杠 / 胡牌与番型计分、欢乐麻将抢杠胡与
查花猪 / 查大叫、JSON 读写、配置序列化与校验、
战绩环形缓冲、大厅房间流程、机器人补位确认、断线重连、结算与排行榜。

## 目录结构

```
CMakeLists.txt              ESP-IDF 工程入口
partitions.csv              16 MB 分区表：factory 2 MB + 两个 OTA 各 6 MB + SPIFFS 1 MB
sdkconfig.defaults          ESP32-S3 / PSRAM / HTTP / WebSocket 默认配置
components/partybox_core/   纯 C 游戏核心，无 ESP-IDF 依赖
  include/pb/               公共头文件
  src/                      牌模型、牌型、六款游戏规则、机器人、大厅、战绩、JSON
main/                       ESP-IDF 设备层
  main.c                    启动顺序与 200 ms 定时任务
  pb_wifi.c/.h              Wi-Fi Station + AP 三档模式（关/回退/常开）、踢人与拉黑
  pb_clients.c/.h           在线设备表：HTTP/WS/AP 关联/入座四源合并，空闲回收与踢人
  pb_http.c/.h              静态资源与 JSON 管理 API
  pb_ws.c/.h                WebSocket 收发、握手与消息分发
  pb_storage.c/.h           NVS 配置、SPIFFS 战绩、OTA 状态
  pb_ota.c/.h               OTA 固件上传
  web/                      前端源码（大厅、牌桌、管理后台）
  web_assets.c              由 tools/build_web_assets.js 生成的 gzip 内嵌资源
tests/host/test_core.c      主机侧单元测试
tools/host_test.sh          一键编译并运行主机测试
tools/build_web_assets.js   把 main/web/* 打包成 web_assets.c
docs/                       协议、架构、部署、排障等文档
```

六个前端资源（大厅、牌桌、管理后台的 HTML/CSS/JS）以 gzip 形式编译进固件，
页面不引用任何外部 CDN——断网、没有公网也能正常打开。

## 已知限制

这些是设计上的取舍或当前版本的真实边界，不是待修的缺陷：

- **斗地主叫分与明牌**：房间走 1–3 分叫分（`ddz_auto_bid = false`），叫分阶段可明牌加倍；叫分上限固定 3 分，不做「抢地主 / 加倍卡」。
- **跑得快按剩余张数结算**：赢家得分为其他所有人「剩余张数 × 房间底分」之和，输家各自扣自己的张数。
- **只有 2 个房间、16 个逻辑连接**：目标场景是 4–8 名玩家加一个管理页面。`httpd` 占 13 个 socket，这是硬上限。`lru_purge` 已关闭，改由后台「在线设备」卡片按「是否入座」精准回收：已入座玩家永久豁免，未入座的空闲连接按 `idle_kick_minutes`（默认 5 分钟）释放。
- **踢出 Wi-Fi 需要设备自己当热点**：只连路由器时，设备是路由器下的一个客户端，看不到也踢不掉旁边的手机，只能关闭它们的 TCP 连接。
- **WebSocket 单帧 2 KiB**：客户端消息必须是单个紧凑 JSON 对象。出牌用整数牌 ID 数组，离上限很远。
- **战绩有容量上限**：内存环形缓冲 96 条，SPIFFS 文件超过 96 KiB 自动压缩保留最新记录。
- **`robot_fill_delay_s` 与 `strict_rules` 仅持久化**：管理后台能保存，但当前版本没有代码读取它们，不产生行为差异。
- **全部是虚拟积分**：不涉及充值、提现或任何形式的现金下注。

## 文档

| 文档 | 内容 |
|------|------|
| [docs/STATUS.md](docs/STATUS.md) | 功能状态矩阵：已实现 / 已测试 / 未实现 / 存在限制 |
| [docs/BUILD.md](docs/BUILD.md) | 编译、烧录、Wi-Fi 配置、OTA |
| [docs/USAGE.md](docs/USAGE.md) | 玩家流程与管理后台使用说明 |
| [docs/API.md](docs/API.md) | HTTP API 逐端点说明 |
| [docs/PROTOCOL.md](docs/PROTOCOL.md) | WebSocket 消息协议（客户端 ↔ 服务器） |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | 分层架构、数据结构、状态机 |
| [docs/RULES.md](docs/RULES.md) | 六款游戏的规则与计分 |
| [docs/TROUBLESHOOTING.md](docs/TROUBLESHOOTING.md) | 常见故障排查 |

## 许可

[MIT](LICENSE) © 2026 Mitchll
