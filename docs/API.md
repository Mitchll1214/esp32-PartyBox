# HTTP API

所有接口由 ESP32 上的 `esp_http_server` 提供，默认端口 **80**，无 HTTPS。
响应统一为 `application/json; charset=utf-8`，并带 `Cache-Control: no-store`。
请求体上限 8 KiB（配置接口），OTA 除外。

## 1. 鉴权

管理类接口支持可选的 **`X-Admin-Token`** 请求头：

- 设备配置中的 `admin_token` 为空 → 局域网内**任何人都可以调用**（默认，开箱即用）；
- 设置了令牌 → 缺少或错误的请求头返回 `401`。

```http
GET /api/config
X-Admin-Token: my-secret
```

需要鉴权的端点：`/api/config`（GET/POST）、`/api/wifi/scan`、
`/api/clients`、`/api/clients/kick`、`/api/clients/release`、
`/api/restart`、`/api/factory-reset`、`/api/ota`、`/api/records/clear`。

公开端点（游戏本身要用）：`/api/status`、`/api/rooms`、`/api/records`、
`/api/records/names`、`/api/leaderboard` 以及静态页面。

## 2. 端点一览

| 方法 | 路径 | 鉴权 | 用途 |
|------|------|------|------|
| GET | `/api/status` | — | 设备、Wi-Fi、大厅与游戏状态 |
| GET | `/api/config` | 需要 | 读取配置（密钥被掩码） |
| POST | `/api/config` | 需要 | 保存配置（部分字段） |
| GET | `/api/rooms` | — | 当前房间列表 |
| GET | `/api/records?limit=N` | — | 最近战绩，`N` 1–96，默认 20 |
| GET | `/api/records/names` | — | 仍有战绩的玩家名（后台选择器用，最多 24 个） |
| POST | `/api/records/clear` | 需要 | 清空指定玩家或全部战绩 |
| GET | `/api/leaderboard` | — | 排行榜（最近 50 条，前 10 名） |
| GET | `/api/wifi/scan` | 需要 | 扫描 2.4 GHz 网络 |
| GET | `/api/clients` | 需要 | 在线设备表（连接、热点关联、入座状态） |
| POST | `/api/clients/kick` | 需要 | 踢掉一台设备（可附带拉黑窗口） |
| POST | `/api/clients/release` | 需要 | 立即执行一次空闲回收 |
| POST | `/api/restart` | 需要 | 重启设备 |
| POST | `/api/factory-reset` | 需要 | 清除配置与战绩并重启 |
| POST | `/api/ota` | 需要 | 上传固件 |
| GET | `/` | — | 游戏页面 |
| GET | `/admin` | — | 管理后台页面 |

静态资源：`/index.html`、`/app.css`、`/app.js`、`/admin.html`、`/admin.css`、`/admin.js`。
未匹配的 GET 路径会回退到 `index.html`（单页应用语义）。

## 3. GET /api/status

```json
{
  "ok": true,
  "device": {
    "version": "v1.0.0",
    "partition": "factory",
    "ota": "ok",
    "uptimeMs": 123456,
    "freeHeap": 91234,
    "clients": 2
  },
  "wifi": {
    "state": "connected",
    "ip": "192.168.1.42",
    "apIp": "192.168.4.1",
    "rssi": -55
  },
  "lobby": {
    "rooms": [
      { "id": 0, "state": "playing", "game": "doudizhu",
        "humans": 2, "robots": 1, "handsPlayed": 3 }
    ],
    "clients": 2,
    "records": 17,
    "roomsUsed": 1
  },
  "roomList": [ { "id": 0, "state": "playing", "game": "doudizhu",
                  "gameName": "斗地主", "seats": 3, "stake": 50,
                  "humans": 2, "robots": 1, "handsPlayed": 3, "host": 0 } ],
  "games": [
    { "id": "doudizhu", "name": "斗地主", "enabled": true,
      "implemented": true, "minSeats": 3, "maxSeats": 3 },
    { "id": "paodekuai", "name": "跑得快", "enabled": true,
      "implemented": true, "minSeats": 3, "maxSeats": 4 },
    { "id": "zhajinhua", "name": "炸金花", "enabled": true,
      "implemented": true, "minSeats": 2, "maxSeats": 6 },
    { "id": "guandan", "name": "掼蛋", "enabled": true,
      "implemented": true, "minSeats": 4, "maxSeats": 4 },
    { "id": "mahjong", "name": "四川麻将", "enabled": true,
      "implemented": true, "minSeats": 4, "maxSeats": 4 }
  ]
}
```

- `wifi.state`：`init` / `connecting` / `connected` / `ap_fallback`。
- `partition`：`factory` / `ota_0` / `ota_1`。
- `device.ota`：最近一次 OTA 结果（`ok`、`aborted`、`invalid image` 等），开机时为 NVS 中的值。
- `uptimeMs` 是自本分区启动以来的毫秒数（`esp_timer`）。
- `lobby.rooms` 与 `roomList` 内容相近：前者用于管理统计，后者用于大厅列表。

## 4. GET /api/config

密钥字段不返回，只返回 `*_set` 布尔值：

```json
{
  "ok": true,
  "config": {
    "version": 1,
    "wifi": {
      "ssid": "HomeWiFi",
      "password_set": true,
      "hostname": "partybox",
      "ap_fallback": true,
      "ap_ssid": "PartyBox-Setup"
    },
    "table": {
      "stakes": [10, 50, 100, 500],
      "robots_enabled": true,
      "robot_confirm_required": true,
      "robot_fill_delay_s": 15,
      "max_rooms": 2,
      "turn_seconds": 30,
      "strict_rules": false,
      "admin_token_set": false
    },
    "games": {
      "doudizhu": true,
      "paodekuai": true,
      "zhajinhua": true,
      "guandan": true,
      "mahjong": true
    }
  }
}
```

## 5. POST /api/config

请求体是一个 JSON 对象，**只覆盖出现的字段**，其余保持不变。
嵌套缺省时整块跳过。可写字段：

```json
{
  "version": 1,
  "wifi": {
    "ssid": "HomeWiFi",
    "password": "secret123",
    "hostname": "partybox",
    "ap_fallback": true,
    "ap_ssid": "PartyBox-Setup",
    "ap_password": "partybox"
  },
  "table": {
    "stakes": [10, 50, 100, 500],
    "robots_enabled": true,
    "robot_confirm_required": true,
    "robot_fill_delay_s": 15,
    "max_rooms": 2,
    "turn_seconds": 30,
    "strict_rules": false,
    "admin_token": ""
  },
  "games": {
    "doudizhu": true,
    "paodekuai": true,
    "zhajinhua": true,
    "guandan": true,
    "mahjong": true
  }
}
```

响应：

```json
{ "ok": true, "saved": true, "wifiApplied": true }
```

- 值越界会被**钳制**到合法范围（例如 `turn_seconds` 10–120、`max_rooms` 1–2），
  保存后返回 200；不会因为单个字段越界而整份拒绝。
- `wifiApplied = true` 表示 SSID 或密码变化，设备已断开并开始重连（无需重启）。
- Wi-Fi 密码长度在 1–7 之间会被清空（视为无效），留空字符串表示「不修改」的条件由前端保证：
  管理后台在密码框为空时不发送 `password` 字段。**直接调用 API 时，发送空字符串会清空已保存的密码。**
- `admin_token` 同理：不发送表示保持不变。

## 6. GET /api/rooms

```json
{
  "rooms": [
    { "id": 0, "state": "waiting", "game": "paodekuai", "gameName": "跑得快",
      "seats": 4, "stake": 100, "humans": 2, "robots": 0,
      "handsPlayed": 0, "host": 0 }
  ]
}
```

`state`：`waiting` / `confirm_robots` / `playing` / `settled`。
（`empty` 只存在于内部枚举，不会出现在列表里。）`host` 为座位号，无人时为 `null`。

## 7. GET /api/records?limit=N

`limit` 缺省 20；小于 1 或大于 96 时按 20 处理。返回**最新在前**：

```json
{
  "records": [
    {
      "seq": 42,
      "at": 1735689600,
      "game": "doudizhu",
      "rounds": 1,
      "winner": 1,
      "players": [
        { "name": "小明", "score": 6, "robot": false, "place": 1 },
        { "name": "玩家2", "score": -3, "robot": true, "place": 2 },
        { "name": "阿强", "score": -3, "robot": false, "place": 3 }
      ]
    }
  ]
}
```

- `at` 是 Unix 秒；设备未同步到系统时间（小于 2020-01-01）时使用单调时钟折算，
  前端会显示成相对/异常时间，这是已知限制。
- `rounds` 是该记录所属房间已打的手数（结算时快照）。
- 记录只保留最近 96 条（内存环形缓冲 + SPIFFS 文件压缩）。
- 响应逐条写出，不经过固定大小的整体缓冲，所以 `limit` 取满 96 时也一定返回完整、
  合法的 JSON；只有单条记录本身放不进 2 KB 暂存时才会提前收尾（仍合法，条目更少）。
- 昵称中的控制字符在写入时就被丢弃，因此任何昵称的战绩都能落盘。

### 7.1 GET /api/records/names

返回**仍有战绩**的真人玩家名，供后台「战绩管理」的下拉框使用，
最多 24 个（按最近出现顺序）：

```json
{ "ok": true, "names": ["小明", "阿强", "老王"] }
```

机器人不计入列表。名字直接取自战绩记录，所以运营者没法手输入一个
不存在的名字去「清空」而悄悄什么都没清掉。

### 7.2 POST /api/records/clear

把一个玩家或全部战绩还原成默认值。**需要管理员令牌**。

```json
{ "name": "小明" }   // 清掉该玩家参与的所有记录
{ "name": "" }       // 清空全部战绩
```

```json
{
  "ok": true,
  "name": "小明",
  "cleared": 3,
  "persisted": true,
  "message": "已清除「小明」的 3 条战绩"
}
```

- `cleared` 是被改动的**记录条数**（不是玩家条数）；`0` 表示没有该玩家的记录，
  此时 `message` 为「没有找到该玩家的战绩」，不算错误。
- 一个 3 人局里只删掉其中一名玩家后，记录仍然保留给另外两人（他们各自的分不变），
  只有当记录里一个真人都剩不下时才整条丢弃。
- 排行榜按昵称聚合，所以该玩家会从排行榜消失，**其他玩家的累计分不受影响**；
  房间内的实时座位分数不会被改动（那是进行中的牌局状态，不是历史战绩）。
- `persisted` 表示 SPIFFS 文件是否重写成功；`false` 时内存里已生效，
  但设备重启后旧文件可能被重新读回。

## 8. GET /api/leaderboard

固定聚合最近 50 条战绩，按总分降序、同分按胜场降序、再同分按昵称，取**总分最高的前 10**：

```json
[
  { "name": "小明", "score": 120, "matches": 8, "wins": 5 },
  { "name": "阿强", "score": 40, "matches": 6, "wins": 2 }
]
```

排行榜按**昵称字符串**聚合，改名会拆成两个条目。名额按总分而不是「最近出现」分配：
只在较早战绩里出现过的高分玩家同样能上榜。

## 9. GET /api/wifi/scan

同步扫描（最多约 5 秒），最多返回 24 个网络：

```json
{
  "ok": true,
  "networks": [
    { "ssid": "HomeWiFi", "rssi": -48, "secure": true },
    { "ssid": "Guest", "rssi": -70, "secure": false }
  ]
}
```

扫描期间仍保持连接，但会有短暂延迟。

## 10. 在线设备

### GET /api/clients

把四个来源合成一张表：`esp_http_server` 的 socket 列表、lwIP 的 `getpeername()`、
Wi-Fi 驱动的关联站点列表、以及大厅的入座状态。管理后台的「在线设备」卡片用它渲染。

```json
{
  "ok": true,
  "apActive": true,
  "idleMinutes": 5,
  "live": 3,
  "seated": 1,
  "apOnly": 1,
  "blocked": 0,
  "slots": 16,
  "sockets": 13,
  "clients": [
    { "id": "mac:aa:bb:cc:00:11:22", "mac": "aa:bb:cc:00:11:22", "ip": "192.168.4.2",
      "name": "阿强", "state": "seated", "ws": true, "seated": true, "ap": true,
      "rssi": -52, "assocSec": 1840, "idleSec": 3, "deauthable": true },
    { "id": "mac:de:ad:be:ef:00:01", "mac": "de:ad:be:ef:00:01", "ip": "192.168.4.7",
      "name": "", "state": "wifi", "ws": false, "seated": false, "ap": true,
      "rssi": -74, "assocSec": 745, "idleSec": 445, "deauthable": true }
  ]
}
```

- `state`：`seated`（已入座，永久豁免空闲回收）/ `playing`（有 WebSocket，未入座）/
  `browsing`（只有 HTTP 连接）/ `wifi`（只连着本机热点，没有任何连接——就是要清理的对象）。
- `id`：踢人时原样回传，形如 `mac:..`、`ip:..`，或者设备既无 MAC 也无 IP 时的 `fd:N`。
- `apActive`：本机热点是否开启。设备只做 station 时它是 `false`，此时任何设备都无法被踢出 Wi-Fi。
- `live` / `seated` / `apOnly`：占用中的槽位、已入座的、仅关联未入座的设备数。
- `slots`：设备表容量（`PB_CLIENT_MAX`，16）；`sockets`：`httpd` 的 `max_open_sockets`（13）。
- `idleSec`：距该设备最后一次有任何访问（HTTP 响应或 WebSocket 帧）的秒数。

### POST /api/clients/kick

```json
{ "id": "mac:de:ad:be:ef:00:01", "blockSeconds": 120 }
```

`blockSeconds` 可省略，默认 120，上限 3600，`0` 表示不拉黑（仅用于测试：手机记得这个网络，
几秒内就会自己回连，看起来像什么都没发生）。

- 设备关联在本机热点上时，先 `esp_wifi_deauth_sta()` 断开、再写入拉黑窗口，
  最后关闭它的 TCP 连接；拉黑窗口内它无法回连。
- 设备连的是路由器时，只能关闭它的 TCP 连接，手机会自行重连。
- 调用方自己的 socket 永远不会被关闭，后台页面不会因为踢人把自己踢掉。

响应 `200`：`{"ok":true,"message":"已断线，并在拉黑窗口内拒绝重连"}`；
设备不存在或已离线返回 `404`。

### POST /api/clients/release

立即执行一次空闲回收（等价于把「立即清理空闲连接」按钮按一下），但**只关连接，
不对热点站点做 deauth**：

```json
{ "ok": true, "closed": 2 }
```

### 自动回收策略

`idle_kick_minutes` 控制后台自动回收：**未入座**的连接，若连续这段时间内既没有 HTTP
请求也没有 WebSocket 帧，就关闭其 socket；仅关联了热点、从未建立连接（或连接已关闭）
的设备则被 deauth。已入座（`in_room`）的连接永久豁免，不管空闲多久——锁屏的玩家
不能被回收，否则牌局会散。设为 `0` 关闭自动回收，只保留手动踢人。

## 11. POST /api/restart

```json
{ "ok": true, "message": "重启中" }
```

响应发出后约 800 ms 重启；同时向所有 WebSocket 客户端广播 `notice`。

## 12. POST /api/factory-reset

清除 NVS 中的配置与 OTA 状态、删除 SPIFFS 中的战绩文件，然后重启：

```json
{ "ok": true, "message": "已清除配置，即将重启" }
```

清除后设备以默认配置启动：无 Wi-Fi 凭据 → 开启配网热点 `PartyBox-Setup`。

## 13. POST /api/ota

请求体是**原始固件二进制**（`build/partybox.bin` 的内容），不是 multipart。

```http
POST /api/ota
Content-Type: application/octet-stream
X-Admin-Token: my-secret
Content-Length: <文件字节数>

<二进制内容>
```

处理流程：

1. 选择当前未运行的分区（`ota_0` / `ota_1`）；
2. 校验 `Content-Length` 不超过分区大小（6 MB）；
3. 边收边写，任意一步失败即 `esp_ota_abort()`，**运行中的固件不受影响**；
4. `esp_ota_end()` 校验镜像，失败返回 400 且不切换分区；
5. 成功后切换启动分区，返回 200，1.5 秒后重启。

响应：

```json
{ "ok": true, "message": "固件已写入，设备即将重启" }
```

| 状态码 | 场景 |
|--------|------|
| 400 | 固件为空、传输中断、镜像校验失败 |
| 401 | 管理令牌错误 |
| 413 | 固件大于分区容量 |
| 500 | 没有可用 OTA 分区 / 写入失败 / 切换启动分区失败 |

## 14. 错误格式

非 2xx 的 JSON 响应统一为：

```json
{ "ok": false, "error": "需要管理令牌" }
```

`error` 为可直接展示给用户的中文提示。管理后台优先读 `error`，其次 `message`。

## 15. 与 WebSocket 的分工

HTTP API 只负责「设备管理」和「只读数据」（战绩、排行榜、房间快照）。
**游戏交互全部走 WebSocket**（见 `docs/PROTOCOL.md`）：
创建房间、准备、开局、出牌等都不提供 HTTP 版本，避免两套状态入口。
