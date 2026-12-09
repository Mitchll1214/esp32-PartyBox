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
  function refreshStatus() {
    api('/api/status').then(function (st) {
      var dl = $('statusKv');
      dl.innerHTML = '';
      var rows = [
        ['固件版本', st.device.version],
        ['运行分区', st.device.partition],
        ['上次 OTA', st.device.ota],
        ['运行时长', Math.round(st.device.uptimeMs / 1000) + ' 秒'],
        ['空闲内存', Math.round(st.device.freeHeap / 1024) + ' KB'],
        ['在线客户端', st.device.clients],
        ['Wi-Fi', st.wifi.state + '  ' + (st.wifi.ip || '')],
        ['信号', st.wifi.rssi ? st.wifi.rssi + ' dBm' : '-'],
        ['房间', (st.roomList || []).length + ' / ' + (cfgCache ? cfgCache.table.max_rooms : '?')]
      ];
      rows.forEach(function (r) {
        var dt = document.createElement('dt');
        dt.textContent = r[0];
        var dd = document.createElement('dd');
        dd.textContent = r[1] === undefined || r[1] === null ? '-' : String(r[1]);
        dl.appendChild(dt);
        dl.appendChild(dd);
      });
      $('footVersion').textContent = '固件 ' + st.device.version;
    }).catch(function (e) { toast('读取状态失败：' + e.message); });
  }

  // ------------------------------------------------------------- config ----
  /* Game list shared by the 底分 table and the enable switches. Keep the order
   * in sync with pb_game_id_t. */
  var GAMES = [['doudizhu', '斗地主'], ['paodekuai', '跑得快'], ['zhajinhua', '炸金花'],
               ['guandan', '掼蛋'], ['mahjong', '四川麻将'], ['niuniu', '牛牛']];

  function fillConfig(cfg) {
    cfgCache = cfg;
    $('wifiSsid').value = cfg.wifi.ssid || '';
    $('apFallback').checked = !!cfg.wifi.ap_fallback;
    $('apSsid').value = cfg.wifi.ap_ssid || '';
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
        ap_fallback: $('apFallback').checked,
        ap_ssid: $('apSsid').value.trim()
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

    $('btnStatusRefresh').onclick = refreshStatus;
    $('btnScan').onclick = scanWifi;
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

  bind();
  loadConfig();
  loadRecordNames();
  setInterval(refreshStatus, 10000);
})();
