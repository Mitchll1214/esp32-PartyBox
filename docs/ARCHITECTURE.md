# 架构说明

## 1. 分层

```
┌──────────────────────────────────────────────────────────────┐
│ 浏览器（手机/平板/电脑）                                      │
│   index.html + app.js   ← 大厅 / 房间 / 牌桌 / 结算            │
│   admin.html + admin.js ← 管理后台                            │
└───────────────▲───────────────────────────▲──────────────────┘
                │ WebSocket /ws             │ HTTP /api/*
┌───────────────┴───────────────────────────┴──────────────────┐
│ main/  —— ESP-IDF 设备层（只搬字节，不含规则）                 │
│   pb_wifi.c    Wi-Fi Station + 配网 AP 回退                   │
│   pb_http.c    静态资源、管理 API、路由表                      │
│   pb_ws.c      WebSocket 帧收发、hello 握手、消息分发           │
│   pb_storage.c NVS 配置、SPIFFS 战绩、OTA 状态                 │
│   pb_ota.c     POST /api/ota 固件写入                          │
│   main.c       启动顺序 + 200 ms 定时任务                      │
└───────────────▲───────────────────────────▲──────────────────┘
                │ pb_lobby_*()              │ pb_lobby_sink_t
┌───────────────┴───────────────────────────┴──────────────────┐
│ components/partybox_core —— 纯 C，无 ESP-IDF 依赖              │
│   cards / combo / doudizhu / paodekuai                        │
│   tiles       108 张牌的组合表示（掼蛋 / 麻将共用）            │
│   zhajinhua / guandan / mahjong  三款牌类引擎                 │
│   game        pb_game_t 适配器（start / action / view / hint） │
│   bot         机器人策略                                      │
│   lobby       房间、座位、准备、确认、超时、结算、重连          │
│   records     环形战绩缓冲 + 排行榜                            │
│   config      配置校验与 JSON 序列化                           │
│   json/jsonp  JSON 写入器与就地解析器                          │
│   utf8        定长昵称字段的 UTF-8 安全截断                    │
└──────────────────────────────────────────────────────────────┘
```

核心库完全不引用 `esp_*` 头文件，因此同一份源码既能在 ESP-IDF 里编译，
也能在 PC 上用任意 C11 编译器跑单元测试（`tools/host_test.sh`）。

## 2. 数据流

### 2.1 客户端操作

```
WebSocket 文本帧
  → pb_ws.c 解析 JSON（pb_jsonp，就地解析，复用静态池）
  → handle_message() 按 "t" 分派
  → pb_lobby_xxx()（持递归互斥锁）
  → 规则引擎 pb_game_action()
  → pb_lobby_sync() 生成 JSON
  → sink.send / sink.broadcast
  → httpd_ws_send_frame_async()
```

`pb_lobby_t.sink` 是唯一的出口抽象：

| 回调 | 设备层实现 | 测试层实现 |
|------|------------|------------|
| `send` | 按 conn 找到 fd 发帧 | 把 JSON 追加到数组 |
| `broadcast` | 发给所有在线客户端 | 同上 |
| `recorded` | `pb_storage_append_record()` | 计数 |

这样大厅与规则完全不知道 socket 的存在，测试可以断言服务器发出的**每一条**消息。

### 2.2 定时驱动

`tick_task` 每 200 ms 调用 `pb_ws_tick()` → `pb_lobby_tick(now_ms)`：

- 释放过期的重连保留座位；
- 机器人回合延迟 900 ms 后行动；
- 真人回合超时（`turn_seconds + 4 s`）后代打并计 strike；
- 机器人确认窗口 12 s 超时取消；
- 每 500 ms 轮询 Wi-Fi 状态，每 5 s 校正墙钟。

## 3. 关键数据结构

以下尺寸为本仓库在 64 位 host 上实测（`sizeof`，含对齐填充）；
ESP32-S3 为 32 位目标，指针与 `size_t` 更小，实际占用只会更少。

| 结构 | 尺寸 | 说明 |
|------|------|------|
| `pb_config_t` | 288 B | 全部持久化配置，NVS 单个 blob |
| `pb_conn_t` | 72 B | 一个逻辑连接（令牌、昵称、房间/座位） |
| `pb_room_seat_t` | 56 B | 座位：占用/机器人/准备/在线/分数/超时 |
| `pb_room_t` | 1 416 B | 房间：状态机字段 + 座位数组 + 游戏状态 |
| `pb_game_t` | 1 040 B | 游戏适配器：联合体容纳六款游戏的状态 |
| `pb_record_t` | 272 B | 一条战绩（最多 8 名玩家） |
| `pb_records_t` | 26 120 B | 96 条环形缓冲 |
| `pb_lobby_t` | 30 520 B | 2 房间 + 16 连接 + 战绩环形缓冲 |

运行时总额外分配：

| 缓冲 | 大小 | 位置 |
|------|------|------|
| `s_scratch`（大厅 JSON 暂存） | 16 KiB | PSRAM 优先 |
| `s_scratch` / `s_frame`（WS 收发） | 2 × 16 KiB | 内部 RAM（静态） |
| `s_buf`（HTTP 请求体） | 8 KiB | 内部 RAM（静态） |
| HTTP 响应拼装 | 6 KiB 栈 | httpd 任务栈 8 KiB |

## 4. 房间状态机

```
            create_room
                │
                ▼
        ┌──────────────┐  join/ready/rename
        │   WAITING    │◄────────────────┐
        └──────┬───────┘                 │
   start（满员）│  start（缺人，需确认）    │ 拒绝 / 超时
                │        │                │
                │        ▼                │
                │  ┌──────────────────┐   │
                │  │ CONFIRM_ROBOTS   │───┘
                │  └──────┬───────────┘
                │         │ 全体同意
                ▼         ▼
        ┌──────────────────────┐
        │       PLAYING        │  机器人/离线/超时代打
        └──────────┬───────────┘
                   │ 有人出完牌
                   ▼
        ┌──────────────────────┐
        │       SETTLED        │  战绩落盘、推送 result
        └──────────┬───────────┘
                   │ 房主 start（再来一局）
                   └──────────► PLAYING
```

旁路：

- `WAITING` 且最后一名真人离开 → 房间回收（`EMPTY`），向离开者发 `roomClosed`；
- `PLAYING` / `SETTLED` 中真人离线 → 座位保留 120 s（`expire_ms`），
  期间机器人代打；超时后机器人接管或清空座位；
- 进行中真人主动离开 → 立即由机器人接管座位，分数留在座位；
- 桌面上没有任何真人（且不在 `PLAYING`）持续 180 s（`PB_EMPTY_ROOM_TTL_MS`）
  → 房间回收（`EMPTY`）。机器人代打完的结算房、建好后没人回来的房都在此列，
  否则两个房间槽位会被弃置的桌子占满；有真人回来则计时清零。

## 5. 一局牌的状态机

### 5.1 斗地主

引擎（`pb_doudizhu_t`）：

```
DEALING ──发牌──► BIDDING ──最高叫分/三人叫完──► PLAYING ──有人出完──► OVER
                     │                                              ▲
                     └── 全部不叫 → 重新发牌（新 seed）               │
BIDDING 阶段每个座位可以明牌（`show`，不消耗回合，每次整桌 ×2）      └──┘
房间层用 auto_bid=false 走叫分；auto_bid=true 时 DEALING 直接进入 PLAYING（地主按手牌强度选）
```

### 5.2 跑得快

```
DEALING ──发牌，黑桃 3 持有者领出──► PLAYING ──有人出完──► OVER
```

### 5.3 炸金花

```
DEALING ──发牌 + 收底注──► BETTING ──只剩一人 / 达到 max_rounds──► OVER
                            │
                            ├── look    看牌（不消耗行动）
                            ├── call    跟注（看牌者按 blind_multiplier 倍）
                            ├── raise   加注（value 为底注倍数）
                            ├── compare 比牌（value 为目标座位）
                            └── fold    弃牌
```

### 5.4 掼蛋

```
DEALING ──两副牌 108 张，每人 27 张──► PLAYING ──一队两人都出完──► OVER
                                         │
                                         ├── 接风：出完者的队友领出
                                         └── 按名次升级：双下 3 / 1+3 2 / 1+4 1
```

### 5.5 四川麻将

```
DINGQUE ──四人各选一门缺──► PLAYING ──只剩一家未胡 或 牌墙摸完──► OVER
                             │
                             ├── discard 打牌（缺门牌优先）
                             ├── peng / gang / hu 由逐座响应窗口询问
                             └── 血战到底：胡牌者停手但在桌，仍付自摸分
```

## 6. 并发与锁

- 所有大厅状态由**一把递归互斥锁**保护（`pb_ws_lock()`），
  WebSocket 回调、HTTP 管理接口、200 ms 定时任务都先取锁。
- 锁超时 2 s，避免 httpd 任务被卡死。
- 发送使用 `httpd_ws_send_frame_async()`，非阻塞；`s_frame` 在发送前拷贝，
  防止「生成下一条消息」覆盖正在发送的缓冲。
- JSON 写入器是「追加式 + overflow 标志」，不做动态分配，也不回滚。

## 7. JSON 设计

| 组件 | 方向 | 特点 |
|------|------|------|
| `pb_json_t` | 写 | 固定缓冲，`overflow` 标志，链式 `pb_json_key/value` |
| `pb_jsonp_*` | 读 | 就地解析到静态值池，零 malloc |

客户端消息在 2 KiB 内；服务端房间快照约 2–4 KiB，仍在 16 KiB 暂存内。

## 8. 持久化

| 数据 | 位置 | 格式 |
|------|------|------|
| 配置 | NVS 命名空间 `pbcfg`，key `cfg` | 单个 JSON blob（含密钥） |
| OTA 状态 | NVS 命名空间 `pbcfg`，key `ota` | 字符串 |
| 战绩 | SPIFFS `/spiffs/records.ndjson` | 每行一条记录 JSON |

战绩文件为追加写，超过 96 KiB 时压缩：读取全部行，保留最新的一半左右写临时文件，
再 `rename` 覆盖。开机时读回最多 96 条到环形缓冲。

## 9. 前端结构

```
main/web/
  index.html   六个屏幕：login / lobby / room / table / result / history
  app.js       单文件状态机（S），WebSocket 重连 + 消息分派 + 渲染
  app.css      移动优先的深色主题
  admin.html   管理后台（状态/Wi-Fi/牌桌/游戏/OTA/危险操作）
  admin.js     fetch 封装 + X-Admin-Token
  admin.css
```

前端**不做任何规则判断**：合法性、轮次、得分全部来自服务器的 `game` / `result`。
它只做三件事：渲染 JSON、收集点击、把意图发回服务器。

构建时 `tools/build_web_assets.js` 把这些文件 gzip 后生成 `main/web_assets.c`
（已提交，因此没有 Node 也能 `idf.py build`）。

## 10. 为什么这样分层

| 决策 | 理由 |
|------|------|
| 核心库零 ESP-IDF 依赖 | 2 292 项断言可在 PC 上秒级回归，不需要硬件 |
| 统一游戏适配器（`pb_game_t`） | 新增游戏只实现 start/action/view/hint，房间与协议不动 |
| 一套牌型识别器 + 规则结构体 | 斗地主与跑得快共享识别与比较代码，差异集中可测 |
| 掼蛋与麻将共用 `pb_tiles_t` | 108 张牌的组合、顺子、炸弹判定只写一遍 |
| 座位与连接分离 | 断线不丢座、机器人可接管、令牌重连天然成立 |
| 服务端推送完整快照 | 客户端无状态，刷新/重连即可恢复，不会出现「回放丢失」 |
| JSON 不用 cJSON | 零分配、固定缓冲，避免堆碎片；解析器可就地复用 |
