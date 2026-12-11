# WebSocket 协议

游戏交互的唯一通道：`ws://<设备IP>/ws`（无 TLS，局域网内使用）。

服务器每 200 ms 驱动一次定时器（回合超时、机器人、确认窗口），
状态变化会**主动推送**给相关客户端，客户端不需要轮询。

## 1. 帧与编码

- 只使用**文本帧**，载荷是单个紧凑 JSON 对象（无注释、无尾随逗号）。
- 接收上限 **2048 字节**；超长帧被丢弃。
- 服务端每条消息上限 16 KiB（内部暂存缓冲），实际最大的是房间快照（约 2–4 KiB）。
- 所有消息都有 `"t"` 字段表示类型。
- 未知 `t` 返回 `{"t":"error","message":"未知指令"}`。
- 非 JSON 或非对象返回 `{"t":"error","message":"消息不是合法 JSON"}` / `"消息必须是对象"`。

除 `hello` 与 `pong` 外，任何消息都要求客户端已完成握手；否则返回
`{"t":"error","message":"请先发送 hello"}`。

## 2. 牌 ID

见 `docs/RULES.md`。简而言之：`3..2` 为 rank 0..12，`id = rank*4 + suit`；
小王 `52`，大王 `53`。客户端发送牌时用**整数数组**，例如 `[0, 1, 52]`。

两副牌的游戏（掼蛋）与麻将同样用整数数组，重复的 ID 表示两张不同的牌：

| 游戏 | 牌 ID 空间 |
|------|-----------|
| 斗地主 / 跑得快 / 炸金花 | `0..51` 普通牌，`52`/`53` 大小王（炸金花不用王） |
| 掼蛋 | 同上，两副牌，每个 ID 最多出现 2 次 |
| 四川麻将 | `0..8` 万（一万..九万），`9..17` 条，`18..26` 筒，每张最多 4 次 |

## 3. 客户端 → 服务端

| `t` | 字段 | 说明 |
|-----|------|------|
| `hello` | `name`(string, 可选) `token`(string, 可选) | 注册连接；带令牌时恢复原座位 |
| `rooms` | — | 请求大厅房间列表 |
| `rename` | `name` | 修改昵称（最多 23 字节） |
| `create` | `game`(slug) `seats`(int) `stake`(int) | 创建房间并成为房主 |
| `join_room` | `room`(int) | 加入等待中的房间 |
| `leave_room` | — | 离开房间 |
| `ready` | `ready`(bool，默认 true) | 准备 / 取消准备 |
| `start` | — | 房主开局；已结算时为「再来一局」 |
| `vote_robots` | `accept`(bool) | 对机器人补位请求投票 |
| `action` | `action` `cards`(int[]) `value`(int) | 见下表，动词按游戏而定 |
| `hint` | — | 请求提示（最多 24 种合法牌型） |
| `ping` | — | 心跳，服务端回 `pong` |

`action` 的动词：

| 游戏 | `action` | 附带的 `cards` / `value` |
|------|----------|--------------------------|
| 斗地主 | `play` / `pass` / `show` | `cards` 为牌 ID 数组；`show` 是欢乐斗地主的明牌，不带参数 |
| 跑得快 | `play` / `pass` | `cards` 为牌 ID 数组 |
| 炸金花 | `look` / `call` / `raise` / `fold` / `compare` | `raise` 的 `value` 为底注倍数，`compare` 的 `value` 为目标座位 |
| 掼蛋 | `play` / `pass` | `cards` 为牌 ID 数组（允许重复 ID） |
| 四川麻将 | `dingque` / `discard` / `peng` / `gang` / `hu` / `pass` | `dingque` 的 `value` 为 0..2（万/条/筒），`discard` 的 `cards` 恰好一张；`pending.type == "qianggang"` 的窗口里只接受 `hu` / `pass` |
| 牛牛 | `bet` | `value` 为下注档数 1..`maxBet`；庄家不下注，收牌由服务器统一公开 |

### 3.1 hello

```json
{ "t": "hello", "name": "小明", "token": "" }
```

- `name` 为空时生成 `玩家N`；超过 23 字节被截断。
- `token` 是上次 `hello` 响应里返回的令牌。携带有效令牌会恢复连接身份；
  若原座位仍在重连保护期内（牌局中 / 已结算），会立即恢复座位并收回托管。
- 等待中的房间在断开时就释放座位，因此刷新页面会回到大厅，需要重新加入。
- 同一 WebSocket 重复发送 `hello` 会先释放旧连接，再按新参数注册。

### 3.2 create

```json
{ "t": "create", "game": "doudizhu", "seats": 3, "stake": 50 }
```

- `game` 取 `doudizhu` / `paodekuai` / `zhajinhua` / `guandan` / `mahjong` / `niuniu`，
  且必须在大厅 `games[].enabled` 与 `implemented` 都为 `true` 时才可创建。
- `seats` 超出该游戏范围时回退到默认人数。
- `stake`（底分）省略或为 0 时使用该游戏自己的最低档 `game_stake[game][0]`。
  底分是**按游戏独立**的：同一数字在不同规则里单位不同（斗地主计「叫分×倍数」、
  跑得快计「剩余张数」、炸金花是底注、掼蛋按升级级数、麻将按番数、牛牛按牌型倍数），
  通用默认值会算错分。大厅 `hello.games[].stakes` 返回该游戏的四档可选值。
  底分是**选项**而不是自由数字：传入一个不在该游戏四档内的值时会向下取最近的档位
  （低于最低档取最低档），手写客户端塞进来的 `65535` 不会原样进入结算。
- 创建者自动坐 0 号位、成为房主、并处于「已准备」状态。
- 每人同一时间只能在一个房间里；房间数受 `max_rooms`（1–2）限制。

失败（游戏被关闭 / 房间数已达上限 / 已在别的房间）：

```json
{ "t": "error", "message": "房间数量已达上限或游戏不可用" }
```

### 3.3 action

```json
{ "t": "action", "action": "play", "cards": [0, 1, 2] }
{ "t": "action", "action": "pass" }
{ "t": "action", "action": "bet", "value": 2 }
```

- 服务器校验：轮到你、牌在手里、牌型合法、能压过上一手。
- 拒绝时返回 `error`，`message` 是原因（如 `illegal combo`、`not your turn`、
  `must play when leading`）。
- 房间流程走 1–3 分叫分：`bid` 是正常动作，明牌是 `show`（不带参数）。
- 牛牛只有 `bet` 一个主动作，`value` 取 1..`maxBet`（视图里给出上限）。
  庄家不下注；最后一家下注完成后服务器统一亮牌并结算，没有单独的「开牌」指令。

### 3.4 start 与机器人确认

两种情况：

1. 座位已满 → 直接开局；
2. 人数不足且允许机器人：
   - `robot_confirm_required = false` → 直接补机器人开局；
   - 为 `true`（默认）→ 房间进入 `confirm_robots`，向所有真人推送 `toast`，
     并广播新的 `room` 状态（`confirmLeftMs` 为剩余毫秒）。

确认规则：

- 每一位真人 `vote_robots {accept:true}`；当同意数达到真人数 → 开局；
- **任意一人拒绝 → 立即取消**，房间回到 `waiting`；
- 12 秒内未集齐同意 → 超时取消。

### 3.5 hint

```json
{ "t": "hint" }
```

服务端按当前桌面与手牌计算合法出牌，按「代价最小」排序返回。
提示只覆盖出牌类游戏（斗地主 / 跑得快 / 掼蛋）；炸金花与四川麻将的动作以按钮
呈现，`hint` 返回空的 `plays` 数组。

## 4. 服务端 → 客户端

| `t` | 何时发送 | 说明 |
|-----|----------|------|
| `hello` | 收到 `hello` 后 | 令牌、昵称、连接号、游戏目录、当前座位 |
| `lobby` | 请求 `rooms`、房间变化广播 | 房间列表快照 |
| `room` | 房间内任何状态变化 | 房间公开信息 + 座位列表 + 你的视角 |
| `game` | 开局后每次状态变化 | **你的私有视图**（只有你自己的手牌） |
| `result` | 一手牌结算时（每手一次） | 名次、单局得分、累计总分 |
| `hint` | 收到 `hint` 后 | 合法出牌列表 |
| `toast` | 机器人请求、取消等 | 一句话提示，客户端用浮层显示 |
| `notice` | 系统广播（重启、OTA 完成） | 全员可见 |
| `roomClosed` | 房间被关闭 | 附带原因，客户端应回大厅 |
| `error` | 操作被拒绝 | `message` 为原因 |
| `pong` | 收到 `ping` | 心跳回应 |

### 4.1 hello

```json
{
  "t": "hello",
  "token": "pb1a2b3c4d0001",
  "name": "小明",
  "conn": 0,
  "time": 1234567,
  "games": [
    { "id": "doudizhu", "name": "斗地主", "enabled": true,
      "implemented": true, "minSeats": 3, "maxSeats": 3 }
  ],
  "you": { "room": null, "seat": null }
}
```

- `conn` 是服务端连接槽（0–15），仅用于调试。
- `time` 是设备毫秒时钟，可用于校正倒计时。
- 客户端应保存 `token`（localStorage）以便刷新页面后回座。
- 若令牌恢复了房间座位，服务端会紧接着推送 `room` 与 `game`。

### 4.2 lobby

```json
{
  "t": "lobby",
  "rooms": [
    { "id": 0, "state": "waiting", "game": "doudizhu", "gameName": "斗地主",
      "seats": 3, "humans": 1, "robots": 0, "stake": 50, "handsPlayed": 0 }
  ]
}
```

### 4.3 room

```json
{
  "t": "room",
  "room": {
    "id": 0, "state": "waiting", "game": "doudizhu", "gameName": "斗地主",
    "seats": 3, "stake": 50, "host": 0,
    "humans": 1, "robots": 0, "handsPlayed": 0, "confirmLeftMs": 0,
    "turnSeat": null, "turnLeftMs": 0, "turnTotalMs": 0
  },
  "players": [
    { "seat": 0, "name": "小明", "occupied": true, "robot": false,
      "ready": true, "connected": true, "score": 0, "cards": -1 },
    { "seat": 1, "name": "", "occupied": false, "robot": false,
      "ready": false, "connected": false, "score": 0, "cards": -1 }
  ],
  "you": { "seat": 0, "host": true, "canStart": true, "autoplay": false }
}
```

- `players[*].cards`：未开局为 `-1`；开局后为该座位剩余张数（公开信息）。
- `you.canStart`：当前状态允许按「开始」（`waiting` / `settled`）。
- `you.autoplay`：你已连续 3 次超时，当前由机器人托管你的座位。
- `room.confirmLeftMs` 仅在 `confirm_robots` 状态大于 0。
- `room.turnSeat`：当前要行动的座位（`playing` 时才有值，否则为 `null`）。
- `room.turnLeftMs` / `room.turnTotalMs`：该座位的剩余与总回合时长（毫秒）。
  总额即 `turn_seconds + 4 秒` 的宽限，与超时托管用的是同一个数；座位由机器人
  托管（机器人、离线、连续超时）时两者都是 `0`，客户端不显示倒计时。
  服务端只在状态变化时推帧，客户端在这两个值上按本地时钟自行倒数。

### 4.4 game（私有视图）

```json
{
  "t": "game",
  "view": {
    "game": "doudizhu",
    "seats": 3,
    "stake": 50,
    "round": 2,
    "phase": "playing",
    "landlord": 1,
    "bidHigh": 1,
    "bids": [1, 2, 0],
    "bidLeader": 1,
    "maxBid": 3,
    "bombs": 0,
    "multiplier": 2,
    "cardsLeft": [17, 20, 17],
    "hand": [0, 4, 12, 52],
    "bottom": [],
    "lastPlayer": 0,
    "table": { "type": "pair", "rank": 7, "cards": [28, 29] },
    "yourTurn": false,
    "currentSeat": 1,
    "over": false
  }
}
```

字段说明（斗地主 / 跑得快 / 掼蛋共用一段，炸金花与麻将是各自的视图）：

| 字段 | 斗地主 | 跑得快 | 掼蛋 |
|------|--------|--------|------|
| `phase` | `bidding` / `playing` / `over` | `playing` / `over` | `playing` / `over` |
| `landlord` | 座位号或 `null` | — | — |
| `bidHigh` / `bombs` / `multiplier` | ✅ | — | — |
| `bids` / `bidLeader` / `maxBid` | 每个座位的叫分（`-1` = 还没叫，`0` = 不叫）、当前最高叫分者、叫分上限（默认 3） | — | — |
| `showDoubles` / `showCount` / `shown` / `canShow` | 欢乐斗地主明牌：本桌是否允许明牌、全桌明牌次数、每座位是否已明牌、你此刻能否明牌 | — | — |
| `shownHands` | 已明牌座位的当前手牌（其余为 `null`），未明牌座位仍只有 `cardsLeft` | — | — |
| `level` / `levelRank` / `promoted` / `matchOver` | — | — | 级数 0..12、级牌 rank、本局升级数、是否过 A |
| `finishOrder` | — | — | 已出完的座位，按名次排列 |
| `cardsLeft` | 每座位剩余张数 | 同左 | 同左 |
| `hand` | **只有你自己的牌** | 同左 | 同左（允许重复 ID） |
| `bottom` | 底牌；`bidding` 阶段为空数组（防止叫牌前看到底牌），`playing` 后归地主所有也为空 | — | — |
| `lastPlayer` | 最后出牌者，`null` 表示自由领出 | 同左 | 同左 |
| `table` | 桌面牌型，自由领出时为 `null` | 同左 | `cards` 为牌 ID 数组，`type` 用掼蛋牌型名 |
| `yourTurn` / `currentSeat` / `over` | ✅ | ✅ | ✅ |

`table.type` 取值为 `single` / `pair` / `triple` / `triple_single` / `triple_pair` /
`straight` / `pair_straight` / `airplane` / `airplane_single` / `airplane_pair` /
`four_two_single` / `four_two_pair` / `bomb` / `rocket`；掼蛋另外使用
`triple_pair`（三带二）、`steel_plate`（钢板）、`straight_flush`（同花顺）、
`joker_bomb`（四王炸）。

**炸金花视图**（`game: "zhajinhua"`）：

| 字段 | 说明 |
|------|------|
| `phase` | `betting` / `over` |
| `pot` / `blind` / `ante` / `maxRaise` | 底池、当前注额、初始底注、加注上限（底注倍数） |
| `cardsLeft` | 每座位剩余张数（未看牌时也是 3） |
| `folded` / `looked` / `bets` | 每座位是否弃牌 / 已看牌 / 累计投入 |
| `lookedAtHand` | 你自己是否已看牌 |
| `callCost` | 你当前跟注需要付的分 |
| `hand` / `handType` | **只有看过牌**才有，`handType` 为 `散牌` 等中文牌型名 |
| `lastCompare` | 最近一次比牌 `{winner, loser}`，没有则为 `null` |

**四川麻将视图**（`game: "mahjong"`）：

| 字段 | 说明 |
|------|------|
| `phase` | `dingque` / `playing` / `over` |
| `dealer` / `wall` | 庄家座位、牌墙剩余张数 |
| `dingque` | 每座位定缺的花色（0 万 / 1 条 / 2 筒），未定为 `null` |
| `cardsLeft` / `meldCount` | 每座位手牌张数、副露组数 |
| `melds` | 每座位的副露 `[{type:"peng"/"gang", tile, from}]` |
| `hu` | 每座位是否已胡（血战到底后仍留在桌上） |
| `winners` | 已胡记录 `[{seat, type, fan, tile, zimo}]` |
| `discards` | 牌河 `[{tile, from}]` |
| `hand` | **只有你自己的牌**（牌 ID，最多 4 张重复） |
| `pending` | 当前响应窗口 `{type:"hu"/"peng"/"gang"/"qianggang", tile, from, seat}`，无则为 `null` |
| `joyRules` | 本桌是否启用欢乐麻将规则（抢杠胡 / 查花猪 / 查大叫） |
| `flowerPig` / `ready` | 每座位是否花猪 / 流局时是否听牌；只在 `phase == "over"` 时有意义 |

`pending.seat` 是**当前轮到响应的座位**（服务端逐个询问），只有该座位能提交
`hu` / `peng` / `gang` / `pass`；其他客户端只显示「等待」。

**安全保证**：`hand` 只包含接收者自己的牌；其他玩家的剩余张数通过 `cardsLeft` 公开。
炸金花的手牌与牌型在你付费看牌前不会下发；底牌在叫分阶段对所有人可见，分牌后清空。

### 4.5 result

```json
{
  "t": "result",
  "winner": 1,
  "players": [
    { "seat": 0, "name": "小明", "delta": -4, "total": -4, "place": 3 },
    { "seat": 1, "name": "玩家2", "delta": 8, "total": 8, "place": 1 },
    { "seat": 2, "name": "阿强", "delta": -4, "total": -4, "place": 2 }
  ]
}
```

- `delta` 是本手得分，`total` 是房间内累计。
- `place` 按本手 `delta` 从高到低排名（同分按座位顺序稳定排序）。
- 手牌结束后状态是 `settled`；房主再发 `start` 开下一局，座位与累计分保留。

### 4.6 hint

```json
{
  "t": "hint",
  "plays": [
    { "type": "pair", "cards": [28, 29] },
    { "type": "bomb", "cards": [32, 33, 34, 35] }
  ]
}
```

### 4.7 其他

```json
{ "t": "toast", "message": "人数不足，房主请求加入 1 个机器人，请确认" }
{ "t": "notice", "message": "设备将在几秒后重启，请稍候重新连接" }
{ "t": "roomClosed", "message": "房间已关闭：所有玩家已离开" }
{ "t": "error", "message": "还有玩家未准备" }
{ "t": "pong" }
```

## 5. 典型时序

### 5.1 创建并打一手牌（3 人斗地主）

```
客户端A                        服务器
  | -- hello {name:"小明"} -------> |
  | <-- hello {token, games[]} ----- |
  | -- create {game:"doudizhu"} ---> |
  | <-- room {state:"waiting"} ----- |
  | -- ready {ready:true} ---------> |
  | <-- room（广播给房间）----------- |

客户端B / C 分别 hello、join_room、ready

客户端A:
  | -- start ----------------------> |
  | <-- room {state:"playing"} ------|  （房间广播）
  | <-- game {yourTurn:true...} -----|  （各自私有视图）

轮到 A:
  | -- action {action:"play", cards:[...]} --> |
  | <-- game（A 手牌更新，B/C 看到张数变化）---- |

... 直到有人出完 ...

  | <-- result {players:[...]} ------ |  （每手一次）
  | <-- room {state:"settled"} ------ |
```

### 5.2 人数不足 + 机器人确认

```
房主: -- start -----------------------------> |
      | <-- toast "人数不足，房主请求..." ----- |
      | <-- room {state:"confirm_robots",
      |          confirmLeftMs:12000} --------- |

每个真人: -- vote_robots {accept:true} ------> |
          （集齐后）
      | <-- room {state:"playing"} ------------ |
      | <-- game {...} ------------------------ |
```

任意一人 `accept:false` → 房间回到 `waiting`，全员收到 `toast`。

### 5.3 断线重连

```
刷新前：localStorage 保存 token
刷新后：
  | -- hello {token:"pb..."} ------> |
  | <-- hello {you:{room:0,seat:1}} -|
  | <-- room {...} ----------------- |
  | <-- game {...} ----------------- |  （立即恢复私有视图）
```

- 进行中的牌局：座位保留 **120 秒**，期间由机器人代打；重连后立即收回。
- 等待中的房间：断开即释放座位；房间没有真人时自动关闭。
- 已结算的房间：座位与累计分保留 120 秒。
- 桌上的真人全部掉线超过 120 秒后，座位由机器人接管把本手打完；此后房间
  没有真人在线满 180 秒即回收，向仍在线的客户端发 `roomClosed`。

## 6. 超时与托管

| 场景 | 行为 |
|------|------|
| 真人回合超时 | `turn_seconds + 4 秒` 后由机器人代出一手，计 1 次 strike |
| 连续 3 次 strike | 该座位进入自动托管，`you.autoplay` 变 `true` |
| 玩家出牌 | strike 清零，托管解除 |
| 离线座位 | 立即由机器人代打（不等超时） |
| 机器人回合 | 延迟 900 ms 行动，便于玩家看清 |
| 机器人确认窗口 | 12 秒 |

## 7. 已知限制

- 单帧 2 KiB：当前所有动作都远小于该值，但不支持一次提交超长文本。
- 最大 16 个逻辑连接；`httpd` 侧 13 个 socket（8 名玩家 + 管理页 + 控制）。
- 昵称按 UTF-8 字节截断到 23 字节，且裁剪时不切断多字节字符（前端把输入限制为 12 字符）。
- 昵称中的控制字符（C0 与 DEL）会被丢弃：它们不显示，而 JSON 会把每个字节转义成
  6 字节，若原样存储会让一条战绩超出行缓冲、整条落不了盘。
- 斗地主走 1–3 分叫分（`bid`），叫分阶段可用 `show` 明牌；不做「抢地主」与「加倍卡」。
- 掼蛋不做「逢人配」，也不做进贡 / 还贡；四家固定 0 号位开局。
- 四川麻将不做吃，番型为简化版；响应窗口按座位逐个询问。
- 炸金花不做闷牌，达到 `max_rounds` 强制摊牌。
