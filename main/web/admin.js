/* Management page logic. Everything goes through the device's HTTP API; the
 * admin token, when set, is sent as the X-Admin-Token header. */
(function () {
  'use strict';

  var $ = function (id) { return document.getElementById(id); };
  var tokenKey = 'pb_admin_token';
  var cfgCache = null;

  function token() { return localStorage.getItem(tokenKey) || ''; }

  function api(path, opts) {
    opts = opts || {};
    var headers = opts.headers || {};
    if (token()) { headers['X-Admin-Token'] = token(); }
    opts.headers = headers;
    return fetch(path, opts).then(function (res) {
      return res.text().then(function (text) {
        var data = null;
        try { data = text ? JSON.parse(text) : null; } catch (e) { data = null; }
        if (!res.ok) {
          var msg = (data && (data.error || data.message)) || ('HTTP ' + res.status);
          throw new Error(msg);
        }
        return data;
      });
    });
  }

  function toast(msg) {
    var t = $('toast');
    t.textContent = msg;
    t.hidden = false;
    clearTimeout(toast._t);
    toast._t = setTimeout(function () { t.hidden = true; }, 3000);
  }

  // ------------------------------------------------------------- status ----
  /* Everything below is read straight off /api/status. The device reports no
   * PSRAM figure, so no PSRAM tile exists: filling one with freeHeap would be
   * inventing data (design doc 9.2). */
  function fmtUptime(ms) {
    var s = Math.floor(ms / 1000);
    var d = Math.floor(s / 86400), h = Math.floor(s % 86400 / 3600), m = Math.floor(s % 3600 / 60);
    if (d) { return d + ' 天 ' + h + ' 小时'; }
    if (h) { return h + ' 小时 ' + m + ' 分'; }
    if (m) { return m + ' 分 ' + (s % 60) + ' 秒'; }
    return s + ' 秒';
  }

  function metricTile(label, value, sub, kind) {
    var el = document.createElement('div');
    el.className = 'metric' + (kind ? ' ' + kind : '');
    var l = document.createElement('span');
    l.className = 'm-label';
    l.textContent = label;
    var v = document.createElement('strong');
    v.className = 'm-value';
    v.textContent = value;
    el.appendChild(l);
    el.appendChild(v);
    if (sub) {
      var s = document.createElement('span');
      s.className = 'm-sub';
      s.textContent = sub;
      el.appendChild(s);
    }
    return el;
  }

  /* Rewrite a tile built by metricTile() in place. The label never changes, so
   * only the value, the sub line and the state class are touched. */
  function setTile(el, value, sub, kind) {
    el.className = 'metric' + (kind ? ' ' + kind : '');
    el.children[1].textContent = value;
    var have = el.children[2];
    if (sub) {
      if (have) {
        have.textContent = sub;
      } else {
        var s = document.createElement('span');
        s.className = 'm-sub';
        s.textContent = sub;
        el.appendChild(s);
      }
    } else if (have) {
      el.removeChild(have);
    }
  }

  function renderMetrics(st, roomCount, roomMax) {
    var box = $('metrics');
    if (!box) { return; }
    var wifi = st.wifi || {};
    var wifiSub = wifi.ip || (wifi.apIp ? '热点 ' + wifi.apIp : '');
    if (wifi.rssi) { wifiSub = (wifiSub ? wifiSub + ' · ' : '') + wifi.rssi + ' dBm'; }
    /* Fixed order, so the tile at index i is always the same metric: the poll
     * updates text in place instead of rebuilding the grid every 10 s. */
    var tiles = [
      ['固件版本', st.device.version || '-',
        st.device.partition ? '运行于 ' + st.device.partition : '', ''],
      ['运行时长', fmtUptime(st.device.uptimeMs || 0),
        st.device.ota && st.device.ota !== 'none' ? '上次 OTA ' + st.device.ota : '', ''],
      ['空闲内存', Math.round((st.device.freeHeap || 0) / 1024) + ' KB', '', ''],
      ['在线客户端', String(st.device.clients || 0), '个连接', 'accent'],
      ['房间', roomCount + ' / ' + roomMax,
        (st.lobby && st.lobby.records !== undefined) ? '战绩 ' + st.lobby.records + ' 条' : '', ''],
      ['Wi-Fi', wifi.state || '-', wifiSub,
        wifi.state === 'connected' ? 'ok' : (wifi.state ? 'warn' : '')]
    ];
    tiles.forEach(function (t, i) {
      var el = box.children[i];
      if (!el || el.getAttribute('data-label') !== t[0]) {
        var fresh = metricTile(t[0], t[1], t[2], t[3]);
        fresh.setAttribute('data-label', t[0]);
        if (el) { box.replaceChild(fresh, el); } else { box.appendChild(fresh); }
      } else {
        setTile(el, t[1], t[2], t[3]);
      }
    });
    while (box.children.length > tiles.length) { box.removeChild(box.lastChild); }
  }

  /* Row reuse shared by the room and device lists. A poll that rebuilt the
   * <li> elements would drop the row under the cursor and the focus of the
   * button being pressed, which on the 5 s device poll can eat a real click.
   * Rows are matched by data-key; only their text is rewritten. */
  function syncRows(ul, items, keyOf, build, update) {
    var byKey = {};
    for (var i = 0; i < ul.children.length; i++) {
      var k = ul.children[i].getAttribute('data-key');
      if (k !== null) { byKey[k] = ul.children[i]; }
    }
    var live = [];
    items.forEach(function (item, idx) {
      var key = String(keyOf(item));
      var li = byKey[key];
      if (!li) { li = build(); }
      li.setAttribute('data-key', key);
      update(li, item);
      if (ul.children[idx] !== li) { ul.insertBefore(li, ul.children[idx] || null); }
      live.push(li);
    });
    for (var j = ul.children.length - 1; j >= 0; j--) {
      var child = ul.children[j];
      if (live.indexOf(child) < 0) { ul.removeChild(child); }
    }
  }

  /* 房间概览 (design doc 9.5): read-only. The server has no endpoint for
   * closing a room or moving a seat, so no action button is offered. */
  function renderRooms(st) {
    var ul = $('roomOverview');
    if (!ul) { return; }
    var rooms = st.roomList || [];
    var badge = $('roomsBadgeAdmin');
    if (badge) {
      badge.textContent = rooms.length ? (rooms.length + ' 桌' + (st.lobby &&
        st.lobby.roomsUsed !== undefined ? '（占用 ' + st.lobby.roomsUsed + '）' : '')) : '当前没有房间';
    }
    if (!rooms.length) {
      /* Same markup as the initial placeholder; only runs on the transition
       * from "some rooms" to "none", so a rebuild here costs nothing. */
      ul.innerHTML = '<li class="empty">当前没有房间</li>';
      return;
    }
    var STATE = { waiting: '等待中', playing: '游戏中', settled: '结算中', confirm_robots: '确认机器人' };
    syncRows(ul, rooms, function (r) { return r.id; },
      function () {
        var li = document.createElement('li');
        var main = document.createElement('div');
        main.className = 'dev-main';
        var title = document.createElement('div');
        title.className = 'dev-name';
        var meta = document.createElement('div');
        meta.className = 'dev-meta';
        main.appendChild(title);
        main.appendChild(meta);
        var tag = document.createElement('span');
        tag.className = 'tag';
        li.appendChild(main);
        li.appendChild(tag);
        return li;
      },
      function (li, r) {
        li.className = 'room-row ' + (r.state || '');
        li.children[0].children[0].textContent = '#' + r.id + ' ' + (r.gameName || r.game || '');
        li.children[0].children[1].textContent =
          '真人 ' + (r.humans || 0) + ' · 机器人 ' + (r.robots || 0) +
          ' · 已打 ' + (r.handsPlayed || 0) + ' 局 · 底分 ' + (r.stake || 0);
        li.children[1].className = 'tag ' + (r.state || '');
        li.children[1].textContent = STATE[r.state] || r.state || '未知';
      });
  }

  function refreshStatus() {
    /* One request in flight at a time. The device serves HTTP from a single
     * task and a slow answer (OTA writing flash, a busy lobby) can easily
     * outlast the poll interval; without this guard the page would stack
     * requests, each one holding a connection slot the players need. */
    if (refreshStatus.busy) { return Promise.resolve(); }
    refreshStatus.busy = true;
    return api('/api/status').then(function (st) {
      var roomMax = cfgCache ? cfgCache.table.max_rooms : '?';
      renderMetrics(st, (st.roomList || []).length, roomMax);
      renderRooms(st);
      var t = $('dashTime');
      if (t) {
        var d = new Date();
        t.textContent = '更新于 ' + d.toTimeString().slice(0, 8);
      }

      syncKv($('statusKv'), [
        ['固件版本', st.device.version],
        ['运行分区', st.device.partition],
        ['上次 OTA', st.device.ota],
        ['运行时长', fmtUptime(st.device.uptimeMs || 0)],
        ['空闲内存', Math.round(st.device.freeHeap / 1024) + ' KB'],
        ['在线客户端', st.device.clients],
        ['Wi-Fi', st.wifi.state + '  ' + (st.wifi.ip || '')],
        ['热点地址', st.wifi.apIp],
        ['信号', st.wifi.rssi ? st.wifi.rssi + ' dBm' : '-'],
        ['房间', (st.roomList || []).length + ' / ' + roomMax]
      ]);
      $('footVersion').textContent = '固件 ' + st.device.version;
    }).catch(function (e) { toast('读取状态失败：' + e.message); })
      .then(function () { refreshStatus.busy = false; });
  }

  // ------------------------------------------------------------- config ----
  /* Game list shared by the 底分 table and the enable switches. Keep the order
   * in sync with pb_game_id_t. */
  var GAMES = [['doudizhu', '斗地主'], ['paodekuai', '跑得快'], ['zhajinhua', '炸金花'],
               ['guandan', '掼蛋'], ['mahjong', '四川麻将'], ['niuniu', '牛牛']];

  function fillConfig(cfg) {
    cfgCache = cfg;
    $('wifiSsid').value = cfg.wifi.ssid || '';
    /* ap_mode is the current field; ap_fallback is only kept for older pages.
     * A device that has never been reconfigured reports no ap_mode, so fall
     * back to the boolean rather than silently showing "关闭". */
    var mode = cfg.wifi.ap_mode;
    if (mode === undefined || mode === null) {
      mode = cfg.wifi.ap_fallback ? 1 : 0;
    }
    $('apMode').value = String(mode);
    $('apSsid').value = cfg.wifi.ap_ssid || '';
    $('apMaxClients').value = cfg.wifi.ap_max_clients || 8;
    $('idleKickMinutes').value = cfg.wifi.idle_kick_minutes === undefined
      ? 5 : cfg.wifi.idle_kick_minutes;
    $('maxRooms').value = String(cfg.table.max_rooms || 2);
    $('turnSeconds').value = cfg.table.turn_seconds || 30;

    /* Per game 底分 rows. The device reports game_stakes[game] = [4 levels];
     * the legacy flat table.stakes is only a Dou Dizhu fallback. */
    var grid = $('stakeGrid');
    grid.innerHTML = '';
    var tables = cfg.table.game_stakes || {};
    GAMES.forEach(function (g) {
      var row = document.createElement('div');
      row.className = 'stake-row';
      var name = document.createElement('div');
      name.className = 'name';
      name.textContent = g[1];
      row.appendChild(name);
      var levels = tables[g[0]] || [];
      for (var i = 0; i < 4; i++) {
        var input = document.createElement('input');
        input.type = 'number';
        input.min = '1';
        input.max = '10000';
        input.dataset.game = g[0];
        input.dataset.level = String(i);
        input.title = g[1] + ' 底分档 ' + (i + 1);
        input.value = levels[i] || '';
        row.appendChild(input);
      }
      grid.appendChild(row);
    });

    $('robotsEnabled').checked = !!cfg.table.robots_enabled;
    $('robotConfirm').checked = !!cfg.table.robot_confirm_required;

    var games = $('gameGrid');
    games.innerHTML = '';
    GAMES.forEach(function (g) {
      var label = document.createElement('label');
      var cb = document.createElement('input');
      cb.type = 'checkbox';
      cb.dataset.game = g[0];
      cb.checked = !!(cfg.games && cfg.games[g[0]]);
      var span = document.createElement('span');
      span.textContent = g[1];
      label.appendChild(cb);
      label.appendChild(span);
      games.appendChild(label);
    });
  }

  function loadConfig() {
    api('/api/config').then(function (data) {
      fillConfig(data.config);
      refreshStatus();
    }).catch(function (e) { toast('读取配置失败：' + e.message); });
  }

  function saveConfig() {
    var cfg = cfgCache;
    if (!cfg) { toast('配置尚未加载'); return; }
    var pw = $('wifiPassword').value;
    var tk = $('adminToken').value;

    /* Collect the per game 底分 table from the rendered inputs. An empty input
     * keeps the device's current value instead of writing 0 (validate() would
     * reset 0 to the factory level, silently discarding the operator's table). */
    var gameStakes = {};
    document.querySelectorAll('#stakeGrid input[data-game]').forEach(function (el) {
      var g = el.dataset.game;
      var level = +el.dataset.level;
      if (!gameStakes[g]) {
        gameStakes[g] = ((cfg.table.game_stakes || {})[g] || []).slice();
        while (gameStakes[g].length < 4) { gameStakes[g].push(0); }
      }
      var v = +el.value;
      if (v > 0) { gameStakes[g][level] = v; }
    });

    var body = {
      version: cfg.version,
      wifi: {
        ssid: $('wifiSsid').value.trim(),
        hostname: cfg.wifi.hostname,
        ap_mode: +$('apMode').value,
        ap_ssid: $('apSsid').value.trim(),
        ap_max_clients: +$('apMaxClients').value,
        idle_kick_minutes: +$('idleKickMinutes').value
      },
      table: {
        game_stakes: gameStakes,
        robots_enabled: $('robotsEnabled').checked,
        robot_confirm_required: $('robotConfirm').checked,
        robot_fill_delay_s: cfg.table.robot_fill_delay_s,
        max_rooms: +$('maxRooms').value,
        turn_seconds: +$('turnSeconds').value,
        /* No control for strict_rules in the page; keep whatever the device
         * has instead of reading a missing element (that used to throw and
         * make the whole save button do nothing). */
        strict_rules: !!(cfg.table && cfg.table.strict_rules)
      },
      games: {}
    };
    if (pw) { body.wifi.password = pw; }
    if (tk) { body.table.admin_token = tk; }
    document.querySelectorAll('#gameGrid input[data-game]').forEach(function (cb) {
      body.games[cb.dataset.game] = cb.checked;
    });

    api('/api/config', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify(body)
    }).then(function () {
      if (tk) {
        localStorage.setItem(tokenKey, tk);
        $('adminToken').value = '';
      }
      $('wifiPassword').value = '';
      toast('配置已保存');
      loadConfig();
    }).catch(function (e) { toast('保存失败：' + e.message); });
  }

  // --------------------------------------------------------------- wifi ----
  function scanWifi() {
    var ul = $('scanList');
    ul.innerHTML = '<li>扫描中…</li>';
    api('/api/wifi/scan').then(function (data) {
      ul.innerHTML = '';
      var nets = (data && data.networks) || [];
      if (!nets.length) {
        ul.innerHTML = '<li>没有发现网络</li>';
        return;
      }
      nets.forEach(function (n) {
        var li = document.createElement('li');
        var a = document.createElement('span');
        a.textContent = (n.ssid || '(隐藏)');
        var b = document.createElement('span');
        b.textContent = n.rssi + ' dBm' + (n.secure ? ' 🔒' : '');
        li.appendChild(a);
        li.appendChild(b);
        li.onclick = function () { $('wifiSsid').value = n.ssid || ''; };
        ul.appendChild(li);
      });
    }).catch(function (e) {
      ul.innerHTML = '';
      toast('扫描失败：' + e.message);
    });
  }

  // ------------------------------------------------------------ devices ----
  /* State labels come from pb_clients.c: slot_state() maps the joined fields to
   * one of seated / playing / browsing / wifi. "wifi" means the phone is on our
   * hotspot but holds no socket at all - the squatter this page exists for. */
  var DEV_STATE = {
    seated: '已入座',
    playing: '游戏中',
    browsing: '浏览中',
    wifi: '仅连着热点'
  };

  function fmtDuration(sec) {
    if (sec === undefined || sec === null || sec < 0) { return '-'; }
    if (sec < 60) { return sec + ' 秒'; }
    var m = Math.floor(sec / 60);
    if (m < 60) { return m + ' 分钟'; }
    return Math.floor(m / 60) + ' 小时 ' + (m % 60) + ' 分';
  }

  /* Reuse the <dt>/<dd> pairs of a definition list. Both status and client
   * tables have a fixed row count, so the structure is built once and only the
   * values are rewritten on each poll. */
  function syncKv(dl, rows) {
    if (dl.children.length !== rows.length * 2) {
      dl.innerHTML = '';
      rows.forEach(function () {
        dl.appendChild(document.createElement('dt'));
        dl.appendChild(document.createElement('dd'));
      });
    }
    rows.forEach(function (r, i) {
      dl.children[i * 2].textContent = r[0];
      dl.children[i * 2 + 1].textContent =
        r[1] === undefined || r[1] === null ? '-' : String(r[1]);
    });
  }

  function refreshClients() {
    /* Same one-at-a-time rule as refreshStatus(): /api/clients walks the
     * connection table and can be slow on a busy device. */
    if (refreshClients.busy) { return Promise.resolve(); }
    refreshClients.busy = true;
    return api('/api/clients').then(function (data) {
      var kv = $('clientsKv');
      syncKv(kv, [
        ['连接占用', (data.live || 0) + ' / ' + (data.slots || 0) + '　（服务器 socket ' +
          (data.sockets || 0) + ' 个）'],
        ['已入座', data.seated || 0],
        ['仅连热点未进入游戏', data.apOnly || 0],
        ['热点状态', data.apActive ? '已开启' : '未开启（只连路由器，无法踢掉 WiFi）'],
        ['自动断开的空闲时长', data.idleMinutes ? data.idleMinutes + ' 分钟' : '已关闭（仅手动）'],
        ['拉黑中的设备', data.blocked || 0]
      ]);

      var ul = $('deviceList');
      var list = data.clients || [];
      if (!list.length) {
        ul.innerHTML = '<li class="empty">当前没有设备</li>';
        return;
      }
      syncRows(ul, list, function (c) { return c.id !== undefined ? c.id : (c.mac || c.ip || ''); },
        function () {
          var li = document.createElement('li');
          var main = document.createElement('div');
          main.className = 'dev-main';
          var who = document.createElement('div');
          who.className = 'dev-name';
          var meta = document.createElement('div');
          meta.className = 'dev-meta';
          main.appendChild(who);
          main.appendChild(meta);
          var side = document.createElement('div');
          side.className = 'dev-side';
          var tag = document.createElement('span');
          tag.className = 'tag';
          var idle = document.createElement('span');
          idle.className = 'dev-idle';
          var btn = document.createElement('button');
          btn.className = 'btn danger small';
          btn.textContent = '踢下线';
          side.appendChild(tag);
          side.appendChild(idle);
          side.appendChild(btn);
          li.appendChild(main);
          li.appendChild(side);
          return li;
        },
        function (li, c) {
          li.className = 'device ' + (c.state || 'wifi');
          li.children[0].children[0].textContent = c.name ? c.name : (c.ip || '未知设备');
          var bits = [];
          if (c.ip) { bits.push(c.ip); }
          if (c.mac) { bits.push(c.mac); }
          if (c.rssi) { bits.push(c.rssi + ' dBm'); }
          li.children[0].children[1].textContent = bits.join(' · ');

          var side = li.children[1];
          side.children[0].className = 'tag ' + (c.state || 'wifi');
          side.children[0].textContent = DEV_STATE[c.state] || c.state || '未知';
          /* The clock only matters for a connection the policy may release; a
           * seated player is exempt, so showing "空闲 40 分钟" next to them would
           * only invite a mistaken kick. */
          side.children[1].textContent = c.seated ? '不受空闲限制' : '空闲 ' + fmtDuration(c.idleSec);
          /* The button outlives the poll, so its handler must see the newest
           * copy of the row: a stale one would kick with an obsolete id. */
          side.children[2].onclick = function () { kickDevice(c); };
        });
    }).catch(function (e) { toast('读取在线设备失败：' + e.message); })
      .then(function () { refreshClients.busy = false; });
  }

  function kickDevice(c) {
    var who = c.name ? c.name : (c.ip || c.mac || '该设备');
    var msg = '确定把「' + who + '」踢下线？';
    if (c.deauthable) {
      msg += '\n\n它连着本机热点，会被断开并拒绝重连 2 分钟，这段时间内无法自行回连。';
    } else {
      msg += '\n\n它连的是路由器，本机只能断开它的连接，手机可能立刻自行重连。';
    }
    if (!confirm(msg)) { return; }
    api('/api/clients/kick', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ id: c.id, blockSeconds: 120 })
    }).then(function (data) {
      toast((data && data.message) || '已断开');
      refreshClients();
      refreshStatus();
    }).catch(function (e) { toast('踢人失败：' + e.message); });
  }

  function releaseIdle() {
    api('/api/clients/release', { method: 'POST' })
      .then(function (data) {
        var n = (data && data.closed) || 0;
        $('clientsHint').textContent = n ? ('已断开 ' + n + ' 个空闲连接') : '没有需要清理的连接';
        toast(n ? ('已清理 ' + n + ' 个空闲连接') : '没有空闲连接');
        refreshClients();
        refreshStatus();
      })
      .catch(function (e) { toast('清理失败：' + e.message); });
  }

  // ---------------------------------------------------------------- ota ----
  function uploadOta() {
    var file = $('otaFile').files[0];
    if (!file) { return; }
    var xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/ota');
    xhr.setRequestHeader('Content-Type', 'application/octet-stream');
    if (token()) { xhr.setRequestHeader('X-Admin-Token', token()); }

    xhr.upload.onprogress = function (ev) {
      if (ev.lengthComputable) {
        var pct = Math.round(ev.loaded / ev.total * 100);
        $('otaBar').style.width = pct + '%';
        $('otaHint').textContent = '上传中 ' + pct + '%';
      }
    };
    xhr.onload = function () {
      if (xhr.status >= 200 && xhr.status < 300) {
        $('otaHint').textContent = '上传完成，设备正在重启…';
        toast('固件已写入，设备即将重启');
      } else {
        $('otaHint').textContent = '更新失败：' + xhr.responseText;
        toast('OTA 失败');
      }
    };
    xhr.onerror = function () {
      $('otaHint').textContent = '连接中断（设备可能已重启）';
    };
    xhr.send(file);
    $('btnOta').disabled = true;
    $('otaHint').textContent = '上传中…';
  }

  // ------------------------------------------------------------ records ----
  function loadRecordNames() {
    var sel = $('recordPlayer');
    if (!sel) { return; }
    api('/api/records/names').then(function (data) {
      var names = (data && data.names) || [];
      sel.innerHTML = '';
      if (!names.length) {
        var opt = document.createElement('option');
        opt.value = '';
        opt.textContent = '（暂无战绩记录）';
        sel.appendChild(opt);
        $('btnClearPlayer').disabled = true;
        return;
      }
      $('btnClearPlayer').disabled = false;
      names.forEach(function (n) {
        var opt = document.createElement('option');
        opt.value = n;
        opt.textContent = n;
        sel.appendChild(opt);
      });
    }).catch(function (e) { toast('读取玩家列表失败：' + e.message); });
  }

  function clearPlayerRecords() {
    var sel = $('recordPlayer');
    var name = sel ? sel.value : '';
    if (!name) { toast('请先选择玩家'); return; }
    if (!confirm('确定把「' + name + '」的战绩清空？该玩家会从排行榜消失，其他玩家分数不变。')) {
      return;
    }
    api('/api/records/clear', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ name: name })
    }).then(function (data) {
      $('recordHint').textContent = (data && data.message) || '已清除';
      toast(name + ' 的战绩已重置');
      loadRecordNames();
    }).catch(function (e) { toast('清空失败：' + e.message); });
  }

  function clearAllRecords() {
    if (!confirm('确定清空全部战绩？所有玩家都会回到默认值，此操作不可撤销。')) { return; }
    api('/api/records/clear', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ name: '' })
    }).then(function (data) {
      $('recordHint').textContent = (data && data.message) || '已清空';
      toast('全部战绩已清空');
      loadRecordNames();
    }).catch(function (e) { toast('清空失败：' + e.message); });
  }

  // --------------------------------------------------------------- wiring ----
  function bind() {
    $('adminToken').value = '';
    $('btnSave').onclick = saveConfig;

    /* The top bar repeats the save action so a config edit made in 网络管理
     * does not force a scroll back down to 游戏配置. */
    document.querySelectorAll('[data-save]').forEach(function (b) {
      b.onclick = saveConfig;
    });

    /* 侧边栏高亮. The anchors jump by hash; observing which panel is nearest
     * the top keeps the mark on the section the operator is actually reading. */
    var items = Array.prototype.slice.call(document.querySelectorAll('#nav .nav-item'));
    function markNav(id) {
      items.forEach(function (a) {
        a.classList.toggle('active', a.getAttribute('href') === '#' + id);
      });
    }
    if ('IntersectionObserver' in window) {
      var seen = {};
      var io = new IntersectionObserver(function (entries) {
        entries.forEach(function (en) { seen[en.target.id] = en.intersectionRatio; });
        var best = '', ratio = 0;
        Object.keys(seen).forEach(function (k) {
          if (seen[k] > ratio) { ratio = seen[k]; best = k; }
        });
        if (best) { markNav(best); }
      }, { rootMargin: '-20% 0px -60% 0px', threshold: [0, .25, .5, .75, 1] });
      items.forEach(function (a) {
        var el = document.getElementById(a.getAttribute('href').slice(1));
        if (el) { io.observe(el); }
      });
    } else {
      items.forEach(function (a) {
        a.onclick = function () { markNav(a.getAttribute('href').slice(1)); };
      });
    }
    if (items.length) { markNav(items[0].getAttribute('href').slice(1)); }

    $('btnStatusRefresh').onclick = refreshStatus;
    $('btnScan').onclick = scanWifi;
    $('btnClientsRefresh').onclick = refreshClients;
    $('btnReleaseIdle').onclick = releaseIdle;
    $('btnRecordRefresh').onclick = loadRecordNames;
    $('btnClearPlayer').onclick = clearPlayerRecords;
    $('btnClearAll').onclick = clearAllRecords;
    $('btnRestart').onclick = function () {
      if (!confirm('确定重启设备？正在进行的牌局会中断。')) { return; }
      api('/api/restart', { method: 'POST' })
        .then(function () { toast('设备重启中'); })
        .catch(function (e) { toast('重启失败：' + e.message); });
    };
    $('btnFactoryReset').onclick = function () {
      if (!confirm('恢复出厂将清除全部配置与战绩，确定继续？')) { return; }
      api('/api/factory-reset', { method: 'POST' })
        .then(function () { toast('已清除，设备重启中'); })
        .catch(function (e) { toast('操作失败：' + e.message); });
    };
    $('otaFile').onchange = function () {
      $('btnOta').disabled = !$('otaFile').files.length;
      $('otaBar').style.width = '0';
      $('otaHint').textContent = '';
    };
    $('btnOta').onclick = uploadOta;

    // The admin token field is only used when saving; keep the existing one.
    $('adminToken').oninput = function () {
      $('btnSave').textContent = this.value ? '保存配置（含新令牌）' : '保存配置';
    };
  }

  /* ---------- polling ----------
   * The console polls the device, so it must not poll while the tab is in the
   * background. The device answers one HTTP request at a time, and a forgotten
   * admin tab on a phone would otherwise keep taking a connection slot away
   * from the players. Coming back to the tab refreshes at once, then resumes
   * the schedule, so nothing shown is stale by the time it is read. */
  var statusTimer = null;
  var clientsTimer = null;

  function startPolling() {
    stopPolling();
    statusTimer = setInterval(refreshStatus, 10000);
    /* The device table drives a destructive action, so it is polled a little
     * faster than the status block: a stale "仅连着热点" row would let an admin
     * kick a device that has since started playing. */
    clientsTimer = setInterval(refreshClients, 5000);
  }

  function stopPolling() {
    if (statusTimer) { clearInterval(statusTimer); statusTimer = null; }
    if (clientsTimer) { clearInterval(clientsTimer); clientsTimer = null; }
  }

  bind();
  loadConfig();
  loadRecordNames();
  refreshClients();
  if (document.visibilityState !== 'hidden') { startPolling(); }

  document.addEventListener('visibilitychange', function () {
    if (document.visibilityState === 'hidden') {
      stopPolling();
    } else {
      refreshStatus();
      refreshClients();
      startPolling();
    }
  });
})();
