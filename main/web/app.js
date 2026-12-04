/* PartyBox web client.
 *
 * The ESP32 is the authoritative server: this file never decides legality,
 * deals cards or computes scores. It renders the JSON views pushed over /ws and
 * forwards player intents.
 *
 * Server -> client: hello, lobby, room, game, result, hint, toast, notice,
 *                   roomClosed, error, pong
 * Client -> server: hello, rooms, rename, create, join_room, leave_room, ready,
 *                   start, vote_robots, action, hint, ping
 */
(function () {
  'use strict';

  // ---------------------------------------------------------------- state ----
  var S = {
    ws: null,
    token: localStorage.getItem('pb_token') || '',
    name: localStorage.getItem('pb_name') || '',
    conn: null,
    games: [],
    room: null,        // last "room" message
    view: null,        // last "game" message view
    selected: [],      // selected card ids in the hand
    screen: 'login',
    retry: 0,
    manualClose: false,
    pingTimer: null
  };

  var $ = function (id) { return document.getElementById(id); };

  // ---------------------------------------------------------------- cards ----
  var RANKS = ['3', '4', '5', '6', '7', '8', '9', '10', 'J', 'Q', 'K', 'A', '2'];
  var SUITS = ['\u2660', '\u2665', '\u2663', '\u2666']; // spade heart club diamond

  function cardInfo(id) {
    if (id === 52) { return { rank: '小王', suit: '', red: true, joker: true }; }
    if (id === 53) { return { rank: '大王', suit: '', red: true, joker: true }; }
    var r = Math.floor(id / 4);
    var s = id % 4;
    return { rank: RANKS[r], suit: SUITS[s], red: (s === 1 || s === 3), joker: false };
  }

  function cardEl(id, small) {
    var c = cardInfo(id);
    var el = document.createElement('div');
    el.className = 'pcard' + (small ? ' small' : '') + (c.red ? ' red' : '') +
                   (c.joker ? ' joker' : '');
    el.dataset.card = String(id);
    var r = document.createElement('span');
    r.className = 'r';
    r.textContent = c.rank;
    el.appendChild(r);
    if (!c.joker) {
      var s = document.createElement('span');
      s.className = 's';
      s.textContent = c.suit;
      el.appendChild(s);
    }
    return el;
  }

  // --------------------------------------------------------------- helpers ----
  function toast(msg) {
    var t = $('toast');
    t.textContent = msg;
    t.hidden = false;
    clearTimeout(toast._t);
    toast._t = setTimeout(function () { t.hidden = true; }, 2600);
  }

  function setScreen(name) {
    S.screen = name;
    ['login', 'lobby', 'room', 'table', 'result', 'history'].forEach(function (s) {
      $('screen-' + s).hidden = (s !== name);
    });
    if (name !== 'table') { S.selected = []; }
  }

  function setConn(state, text) {
    var box = $('connState');
    box.className = 'conn ' + state;
    $('connText').textContent = text;
  }

  // ------------------------------------------------------------------- ws ----
  function wsURL() {
    var proto = location.protocol === 'https:' ? 'wss://' : 'ws://';
    return proto + location.host + '/ws';
  }

  function send(obj) {
    if (!S.ws || S.ws.readyState !== 1) { return false; }
    S.ws.send(JSON.stringify(obj));
    return true;
  }

  function connect() {
    if (S.ws && (S.ws.readyState === 0 || S.ws.readyState === 1)) { return; }
    S.manualClose = false;
    setConn('connecting', S.retry ? '重连中…' : '连接中…');
    var ws = new WebSocket(wsURL());
    S.ws = ws;

    ws.onopen = function () {
      S.retry = 0;
      setConn('online', '已连接');
      send({ t: 'hello', name: S.name, token: S.token });
      clearInterval(S.pingTimer);
      S.pingTimer = setInterval(function () { send({ t: 'ping' }); }, 20000);
    };

    ws.onmessage = function (ev) {
      var msg;
      try { msg = JSON.parse(ev.data); } catch (e) { return; }
      handle(msg);
    };

    ws.onclose = function () {
      clearInterval(S.pingTimer);
      S.ws = null;
      if (S.manualClose) { return; }
      setConn('offline', '已断开，重连中…');
      S.retry = Math.min(S.retry + 1, 6);
      setTimeout(connect, 500 * S.retry);
    };

    ws.onerror = function () { setConn('offline', '连接失败'); };
  }

  // -------------------------------------------------------------- dispatch ----
  function handle(msg) {
    switch (msg.t) {
      case 'hello': onHello(msg); break;
      case 'lobby': renderLobby(msg.rooms || []); break;
      case 'room': onRoom(msg); break;
      case 'game': onGame(msg.view); break;
      case 'result': onResult(msg); break;
      case 'hint': onHint(msg.plays || []); break;
      case 'toast': toast(msg.message || ''); break;
      case 'notice': toast(msg.message || ''); break;
      case 'roomClosed':
        toast(msg.message || '房间已关闭');
        S.room = null;
        S.view = null;
        setScreen('lobby');
        send({ t: 'rooms' });
        break;
      case 'error': toast(msg.message || '操作失败'); break;
      case 'pong': break;
      default: break;
    }
  }

  function onHello(msg) {
    S.conn = msg.conn;
    S.games = msg.games || [];
    S.token = msg.token || '';
    S.name = msg.name || S.name;
    localStorage.setItem('pb_token', S.token);
    localStorage.setItem('pb_name', S.name);
    $('whoAmI').textContent = S.name;
    fillGameSelect();
    $('screen-login').hidden = true;
    send({ t: 'rooms' });

    if (msg.you && msg.you.room !== null && msg.you.room !== undefined) {
      // Reconnected into a running seat: the server resends the state, just
      // wait for the "room"/"game" frames.
      setScreen('room');
    } else if (S.screen === 'login') {
      setScreen('lobby');
    }
  }

  // ---------------------------------------------------------------- lobby ----
  function fillGameSelect() {
    var sel = $('gameSelect');
    sel.innerHTML = '';
    var any = false;
    S.games.forEach(function (g) {
      if (!g.enabled || !g.implemented) { return; }
      var o = document.createElement('option');
      o.value = g.id;
      o.textContent = g.name + '（' + g.minSeats + '-' + g.maxSeats + ' 人）';
      o.dataset.min = g.minSeats;
      o.dataset.max = g.maxSeats;
      sel.appendChild(o);
      any = true;
    });
    if (!any) {
      var o = document.createElement('option');
      o.textContent = '暂无可用的游戏';
      o.disabled = true;
      sel.appendChild(o);
    }
    fillSeatSelect();
  }

  function fillSeatSelect() {
    var game = $('gameSelect').selectedOptions[0];
    var seats = $('seatSelect');
    seats.innerHTML = '';
    if (!game || !game.dataset.min) { return; }
    var min = +game.dataset.min, max = +game.dataset.max;
    for (var n = min; n <= max; n++) {
      var o = document.createElement('option');
      o.value = String(n);
      o.textContent = n + ' 人';
      if (n === 3) { o.selected = true; }
      seats.appendChild(o);
    }
  }

  function fillStakes() {
    var sel = $('stakeSelect');
    var levels = [10, 50, 100, 500];
    sel.innerHTML = '';
    levels.forEach(function (v, i) {
      var o = document.createElement('option');
      o.value = String(v);
      o.textContent = v + ' 分';
      if (i === 1) { o.selected = true; }
      sel.appendChild(o);
    });
  }

  function renderLobby(rooms) {
    var list = $('roomList');
    list.innerHTML = '';
    rooms.forEach(function (r) {
      if (r.state === 'empty') { return; }
      var li = document.createElement('li');
      li.className = 'room-item';

      var info = document.createElement('div');
      info.className = 'info';
      var title = document.createElement('div');
      title.className = 'title';
      title.textContent = '房间 ' + (r.id + 1) + ' · ' + r.gameName;
      var sub = document.createElement('div');
      sub.className = 'sub';
      sub.textContent = r.seats + ' 人桌 · 底分 ' + r.stake + ' · 真人 ' +
                        (r.humans || 0) + ' / 机器人 ' + (r.robots || 0) +
                        ' · 已打 ' + (r.handsPlayed || 0) + ' 局';
      info.appendChild(title);
      info.appendChild(sub);

      var state = document.createElement('span');
      state.className = 'state' + (r.state === 'playing' ? ' playing' : '');
      state.textContent = stateName(r.state);

      var btn = document.createElement('button');
      btn.className = 'btn ghost';
      btn.textContent = '加入';
      btn.disabled = (r.state !== 'waiting');
      btn.onclick = function () { send({ t: 'join_room', room: r.id }); };

      li.appendChild(info);
      li.appendChild(state);
      li.appendChild(btn);
      list.appendChild(li);
    });
    $('lobbyEmpty').hidden = list.children.length > 0;
    if (S.screen === 'lobby') { loadLeaderboard(); }
  }

  function stateName(s) {
    return { waiting: '等待中', confirm_robots: '确认机器人', playing: '进行中',
             settled: '已结束', empty: '空闲' }[s] || s;
  }

  function loadLeaderboard() {
    fetch('/api/leaderboard')
      .then(function (r) { return r.json(); })
      .then(function (rows) {
        var ol = $('leaderboard');
        ol.innerHTML = '';
        if (!rows || !rows.length) {
          var li = document.createElement('li');
          li.className = 'muted small';
          li.textContent = '还没有战绩';
          ol.appendChild(li);
          return;
        }
        rows.slice(0, 8).forEach(function (row) {
          var li = document.createElement('li');
          var n = document.createElement('span');
          n.className = 'name';
          n.textContent = row.name;
          var sc = document.createElement('span');
          sc.className = 'score';
          sc.textContent = row.score + ' 分 · ' + row.matches + ' 局 · 胜 ' + row.wins;
          li.appendChild(n);
          li.appendChild(sc);
          ol.appendChild(li);
        });
      })
      .catch(function () {});
  }

  function loadHistory() {
    fetch('/api/records?limit=20')
      .then(function (r) { return r.json(); })
      .then(function (data) {
        var ul = $('historyList');
        ul.innerHTML = '';
        var recs = (data && data.records) || [];
        if (!recs.length) {
          var li = document.createElement('li');
          li.className = 'muted';
          li.textContent = '还没有打完的牌局';
          ul.appendChild(li);
          return;
        }
        recs.forEach(function (rec) {
          var li = document.createElement('li');
          var hd = document.createElement('div');
          hd.className = 'hd';
          var g = document.createElement('span');
          g.textContent = gameNameOf(rec.game) || rec.game;
          var t = document.createElement('span');
          t.textContent = rec.at ? new Date(rec.at * 1000).toLocaleString() : '';
          hd.appendChild(g);
          hd.appendChild(t);
          li.appendChild(hd);
          var who = document.createElement('div');
          who.textContent = (rec.players || []).map(function (p) {
            return p.name + (p.robot ? '(机)' : '') + ' ' +
                   (p.score > 0 ? '+' : '') + p.score;
          }).join('　');
          li.appendChild(who);
          ul.appendChild(li);
        });
      })
      .catch(function () { toast('读取战绩失败'); });
  }

  function gameNameOf(slug) {
    for (var i = 0; i < S.games.length; i++) {
      if (S.games[i].id === slug) { return S.games[i].name; }
    }
    return '';
  }

  // ----------------------------------------------------------------- room ----
  function onRoom(msg) {
    S.room = msg;
    var r = msg.room;
    $('roomTitle').textContent = r.gameName + ' · 房间 ' + (r.id + 1);
    $('roomMeta').textContent = r.seats + ' 人桌 · 底分 ' + r.stake + ' · ' +
                                stateName(r.state) + ' · 已打 ' + (r.handsPlayed || 0) + ' 局';

    var ul = $('seatList');
    ul.innerHTML = '';
    (msg.players || []).forEach(function (p) {
      var li = document.createElement('li');
      li.className = 'seat' + (p.occupied ? '' : ' empty');
      var n = document.createElement('span');
      n.className = 'n';
      n.textContent = (p.seat + 1);
      var nm = document.createElement('span');
      nm.className = 'nm';
      nm.textContent = p.occupied ? p.name : '空位';
      li.appendChild(n);
      li.appendChild(nm);

      if (p.occupied) {
        var tags = [];
        if (p.robot) { tags.push(['机器人', 'robot']); }
        else if (!p.connected) { tags.push(['掉线', 'off']); }
        else if (p.ready) { tags.push(['已准备', 'ready']); }
        else { tags.push(['未准备', '']); }
        if (r.host === p.seat) { tags.push(['房主', '']); }
        tags.forEach(function (tv) {
          var t = document.createElement('span');
          t.className = 'tag ' + tv[1];
          t.textContent = tv[0];
          li.appendChild(t);
        });
        var sc = document.createElement('span');
        sc.className = 'tag';
        sc.textContent = (p.score > 0 ? '+' : '') + p.score;
        li.appendChild(sc);
      }
      ul.appendChild(li);
    });

    var you = msg.you || {};
    var me = (msg.players || [])[you.seat] || {};
    $('roomHint').textContent = '';

    $('robotVote').hidden = (r.state !== 'confirm_robots');
    $('btnStart').hidden = !(you.host && (r.state === 'waiting' || r.state === 'settled'));
    $('btnStart').textContent = (r.state === 'settled') ? '再来一局' : '开始游戏';

    var readyBtn = $('btnReady');
    readyBtn.hidden = !(r.state === 'waiting' && !you.host);
    readyBtn.textContent = me.ready ? '取消准备' : '准备';
    readyBtn.onclick = function () { send({ t: 'ready', ready: !me.ready }); };

    if (r.state === 'waiting' && you.host) {
      $('roomHint').textContent = '人齐（或同意机器人加入）后点开始。';
    } else if (r.state === 'confirm_robots') {
      $('roomHint').textContent = '等待所有真人玩家确认…';
    }

    if (r.state === 'playing') {
      if (S.screen !== 'table') { setScreen('table'); }
    } else if (r.state === 'settled') {
      /* The result frame follows; show the scoreboard instead of the table. */
      if (S.screen === 'table') { setScreen('result'); }
    } else if (S.screen === 'table' || S.screen === 'result') {
      setScreen('room');
    } else if (S.screen === 'lobby') {
      setScreen('room');
    }
  }

  // ---------------------------------------------------------------- table ----
  function onGame(view) {
    if (!view) { return; }
    S.view = view;
    S.selected = [];
    /* After a hand ends the server pushes room -> game -> result. Do not jump
     * back to the table on that last frame; the scoreboard is next. */
    var settled = !!(S.room && S.room.room && S.room.room.state === 'settled');
    if (!settled && S.screen !== 'table') { setScreen('table'); }
    renderTable();
  }

  function renderTable() {
    var v = S.view;
    if (!v) { return; }

    // opponents: everyone except me
    var me = (S.room && S.room.you) ? S.room.you.seat : -1;
    var players = (S.room && S.room.players) || [];
    var box = $('opponents');
    box.innerHTML = '';
    for (var s = 0; s < v.seats; s++) {
      if (s === me) { continue; }
      var p = players[s] || { name: '座位' + (s + 1) };
      var d = document.createElement('div');
      d.className = 'opponent' + (v.currentSeat === s ? ' active' : '');
      var nm = document.createElement('div');
      nm.className = 'nm';
      nm.textContent = p.name || ('座位' + (s + 1));
      var cnt = document.createElement('div');
      cnt.className = 'cnt';
      var left = (v.cardsLeft && v.cardsLeft[s] !== undefined) ? v.cardsLeft[s] : '-';
      cnt.textContent = left + ' 张';
      d.appendChild(nm);
      d.appendChild(cnt);
      if (v.game === 'doudizhu' && v.landlord !== null && v.landlord === s) {
        var role = document.createElement('div');
        role.className = 'role';
        role.textContent = '地主';
        d.appendChild(role);
      }
      box.appendChild(d);
    }

    // table info
    var info = [];
    info.push('第 ' + v.round + ' 局');
    if (v.game === 'doudizhu') {
      info.push(v.phase === 'bidding' ? '叫地主' : (v.phase === 'over' ? '结束' : '出牌'));
      if (v.landlord !== null && v.landlord !== undefined) {
        var lp = players[v.landlord];
        info.push('地主：' + (lp ? lp.name : v.landlord + 1));
      }
      info.push('倍数 x' + v.multiplier);
    } else {
      info.push(v.phase === 'over' ? '结束' : '出牌');
    }
    if (v.yourTurn) { info.push('轮到你了'); }
    $('tableInfo').textContent = info.join(' · ');

    // last play
    var tp = $('tablePlay');
    tp.innerHTML = '';
    if (v.table && v.table.cards) {
      v.table.cards.forEach(function (id) { tp.appendChild(cardEl(id, true)); });
      var who = document.createElement('div');
      who.className = 'table-info';
      var ln = players[v.lastPlayer];
      who.textContent = (ln ? ln.name : '玩家') + ' 出 ' + comboName(v.table.type);
      tp.appendChild(who);
    }

    // my hand
    var hand = v.hand || [];
    var hbox = $('hand');
    hbox.innerHTML = '';
    var sorted = hand.slice().sort(function (a, b) { return b - a; });
    sorted.forEach(function (id) {
      var el = cardEl(id, false);
      if (S.selected.indexOf(id) >= 0) { el.classList.add('sel'); }
      el.onclick = function () { toggleCard(id, el); };
      hbox.appendChild(el);
    });

    var myP = players[me];
    $('myStatus').textContent = (myP ? myP.name + ' · ' + hand.length + ' 张' : '');

    var canAct = !!v.yourTurn && !v.over;
    $('btnPlay').disabled = !canAct;
    $('btnPass').disabled = !canAct;
    $('btnHint').disabled = !canAct;
    /* "不要" only exists while following a lead; the server rejects a pass on a
     * free lead anyway, so hide it instead of letting the player hit an error. */
    $('btnPass').hidden = !(v.game === 'paodekuai' || v.game === 'doudizhu') ||
                          v.phase === 'bidding' ||
                          (v.lastPlayer === null || v.lastPlayer === undefined);
  }

  function toggleCard(id, el) {
    var i = S.selected.indexOf(id);
    if (i >= 0) { S.selected.splice(i, 1); el.classList.remove('sel'); }
    else { S.selected.push(id); el.classList.add('sel'); }
  }

  /* Keys must match pb_combo_type_name() in components/partybox_core. */
  function comboName(t) {
    return { single: '单张', pair: '对子', triple: '三张', triple_single: '三带一',
             triple_pair: '三带二', straight: '顺子', pair_straight: '连对',
             airplane: '飞机', airplane_single: '飞机带单', airplane_pair: '飞机带对',
             bomb: '炸弹', rocket: '王炸', four_two_single: '四带二',
             four_two_pair: '四带两对', none: '' }[t] || t;
  }

  // ----------------------------------------------------------------- hint ----
  function onHint(plays) {
    if (!plays.length) { toast('没有能大过当前的牌'); return; }
    var pick = plays[0];
    S.selected = (pick.cards || []).slice();
    renderTable();
    toast('提示：' + comboName(pick.type));
  }

  // --------------------------------------------------------------- result ----
  function onResult(msg) {
    var list = $('resultList');
    list.innerHTML = '';
    var players = msg.players || [];
    var top = players.slice().sort(function (a, b) { return a.place - b.place; });
    top.forEach(function (p) {
      var li = document.createElement('li');
      if (p.place === 1) { li.className = 'win'; }
      var l = document.createElement('span');
      l.textContent = p.place + '. ' + p.name;
      var d = document.createElement('span');
      d.className = 'delta ' + (p.delta >= 0 ? 'pos' : 'neg');
      d.textContent = (p.delta > 0 ? '+' : '') + p.delta + '（总分 ' + p.total + '）';
      li.appendChild(l);
      li.appendChild(d);
      list.appendChild(li);
    });
    var you = (S.room && S.room.you) ? S.room.you.seat : -1;
    var mine = players[you];
    $('resultTitle').textContent = mine ?
      (mine.place === 1 ? '你赢了！' : '本局第 ' + mine.place + ' 名') : '本局结束';

    /* Only the host can open the next hand, so do not offer the button to
     * everybody else: they get a "not the host" error from the server. */
    var isHost = !!(S.room && S.room.you && S.room.you.host);
    $('btnRematch').hidden = !isHost;
    setScreen('result');
  }

  // ---------------------------------------------------------------- wiring ----
  function bind() {
    $('btnLogin').onclick = function () {
      var name = $('nameInput').value.trim();
      if (!name) { $('loginHint').textContent = '请输入昵称'; return; }
      S.name = name;
      if (S.ws && S.ws.readyState === 1) {
        send({ t: 'rename', name: name });
        onHello({ token: S.token, name: name, conn: S.conn, games: S.games, you: {} });
        setScreen('lobby');
        send({ t: 'rooms' });
      } else {
        connect();
        $('loginHint').textContent = '正在连接…';
      }
    };

    $('nameInput').addEventListener('keydown', function (e) {
      if (e.key === 'Enter') { $('btnLogin').click(); }
    });

    $('gameSelect').onchange = fillSeatSelect;

    $('btnCreate').onclick = function () {
      var game = $('gameSelect').value;
      if (!game) { toast('暂无可用的游戏'); return; }
      send({
        t: 'create',
        game: game,
        seats: +$('seatSelect').value,
        stake: +$('stakeSelect').value
      });
    };

    $('btnRefreshRooms').onclick = function () { send({ t: 'rooms' }); };

    $('btnLeaveRoom').onclick = function () {
      send({ t: 'leave_room' });
      S.room = null;
      S.view = null;
      setScreen('lobby');
      send({ t: 'rooms' });
    };

    $('btnStart').onclick = function () { send({ t: 'start' }); };
    $('btnVoteYes').onclick = function () { send({ t: 'vote_robots', accept: true }); };
    $('btnVoteNo').onclick = function () { send({ t: 'vote_robots', accept: false }); };

    $('btnPlay').onclick = function () {
      if (!S.selected.length) { toast('请选择要出的牌'); return; }
      send({ t: 'action', action: 'play', cards: S.selected.slice() });
      S.selected = [];
    };

    $('btnPass').onclick = function () { send({ t: 'action', action: 'pass' }); };
    $('btnHint').onclick = function () { send({ t: 'hint' }); };

    $('btnRematch').onclick = function () { send({ t: 'start' }); };
    $('btnBackLobby').onclick = function () {
      send({ t: 'leave_room' });
      S.room = null;
      S.view = null;
      setScreen('lobby');
      send({ t: 'rooms' });
    };

    $('btnHistory').onclick = function () { loadHistory(); setScreen('history'); };
    $('btnCloseHistory').onclick = function () {
      setScreen('lobby');
      send({ t: 'rooms' });
    };

    document.addEventListener('visibilitychange', function () {
      if (document.visibilityState === 'visible') {
        if (!S.ws) { connect(); }
        else if (S.ws.readyState === 1 && S.screen === 'lobby') { send({ t: 'rooms' }); }
      }
    });
  }

  // ------------------------------------------------------------------ boot ----
  function boot() {
    fillStakes();
    bind();
    $('nameInput').value = S.name;
    if (S.name) {
      // Returning player: go straight in, the token restores the seat.
      connect();
    } else {
      setScreen('login');
    }
  }

  boot();
})();
