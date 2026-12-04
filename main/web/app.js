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
    selIdx: [],        // indices selected in the sorted hand
    handSorted: [],    // the hand exactly as rendered, so indices map to ids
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
    if (name !== 'table') { clearSel(); }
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
    clearSel();
    /* After a hand ends the server pushes room -> game -> result. Do not jump
     * back to the table on that last frame; the scoreboard is next. */
    var settled = !!(S.room && S.room.room && S.room.room.state === 'settled');
    if (!settled && S.screen !== 'table') { setScreen('table'); }
    renderTable();
  }

  function clearSel() {
    S.selIdx = [];
  }

  function renderTable() {
    var v = S.view;
    if (!v) { return; }
    var me = (S.room && S.room.you) ? S.room.you.seat : -1;
    var players = (S.room && S.room.players) || [];
    /* The selection is expressed as positions inside the sorted hand, so it must
     * be rebuilt in renderHand(). Callers that want a fresh selection (a new
     * frame, a sent action) call clearSel() first; the hint keeps it on purpose. */
    renderOpponents(v, players, me);
    $('tableInfo').textContent = tableInfo(v, players, me);
    renderCenter(v, players, me);
    renderHand(v, me, players);
    renderActions(v, me, players);
  }

  // ------------------------------------------------------------- per game ----
  /* Mahjong tile kinds: 0..8 characters (万), 9..17 bamboo (条), 18..26 dots
   * (筒), matching pb/mahjong.h. Poker ids reuse the same numbers, so the
   * renderer is chosen by the game, never by the value. */
  var MJ_SUITS = ['万', '条', '筒'];
  var MJ_NUMS = ['一', '二', '三', '四', '五', '六', '七', '八', '九'];

  function tileInfo(kind) {
    var suit = Math.floor(kind / 9);
    var rank = kind % 9;
    return { suit: MJ_SUITS[suit] || '?',
             rank: MJ_NUMS[rank] || String(rank + 1),
             suitNo: suit };
  }

  function tileEl(kind, small) {
    var t = tileInfo(kind);
    var el = document.createElement('div');
    el.className = 'mtile' + (small ? ' small' : '') +
                   (t.suitNo === 0 ? ' wan' : t.suitNo === 1 ? ' tiao' : ' tong');
    var r = document.createElement('span');
    r.className = 'r';
    r.textContent = t.rank;
    var s = document.createElement('span');
    s.className = 's';
    s.textContent = t.suit;
    el.appendChild(r);
    el.appendChild(s);
    return el;
  }

  function tileName(kind) {
    var t = tileInfo(kind);
    return t.rank + t.suit;
  }

  function suitName(n) { return MJ_SUITS[n] || ('缺' + n); }

  /* Keys must match pb_mj_meld_name() in components/partybox_core. */
  function meldName(m) {
    return { peng: '碰', gang: '杠' }[m && m.type] || '';
  }

  function nameOf(players, seat) {
    var p = players[seat];
    return (p && p.name) ? p.name : '座位' + (seat + 1);
  }

  function gameLabel(v) { return { doudizhu: '斗地主', paodekuai: '跑得快',
    zhajinhua: '炸金花', guandan: '掼蛋', mahjong: '四川麻将' }[v.game] || v.game; }

  /* Greyed-out seats: folded (Zhajinhua) or already hu (Mahjong). */
  function seatOut(v, s) {
    if (v.game === 'zhajinhua') { return !!(v.folded && v.folded[s]); }
    if (v.game === 'mahjong') { return !!(v.hu && v.hu[s]); }
    return false;
  }

  function handBox(v, s) {
    if (v.game === 'mahjong') {
      return v.hu && v.hu[s] ? '已胡' : ((v.cardsLeft && v.cardsLeft[s]) || 0) + ' 张';
    }
    if (v.game === 'zhajinhua' && seatOut(v, s)) { return '弃牌'; }
    var n = (v.cardsLeft && v.cardsLeft[s] !== undefined) ? v.cardsLeft[s] : '-';
    return n + ' 张';
  }

  function renderOpponents(v, players, me) {
    var box = $('opponents');
    box.innerHTML = '';
    for (var s = 0; s < v.seats; s++) {
      if (s === me) { continue; }
      var active = v.currentSeat === s || !!(v.pending && v.pending.seat === s);
      var d = document.createElement('div');
      d.className = 'opponent' + (active ? ' active' : '') + (seatOut(v, s) ? ' out' : '');

      var nm = document.createElement('div');
      nm.className = 'nm';
      nm.textContent = nameOf(players, s);
      d.appendChild(nm);

      var cnt = document.createElement('div');
      cnt.className = 'cnt';
      cnt.textContent = handBox(v, s);
      d.appendChild(cnt);

      var tags = [];
      if (v.game === 'doudizhu' && v.landlord !== null && v.landlord !== undefined) {
        if (v.landlord === s) { tags.push('地主'); }
        else { tags.push('农民'); }
      }
      if (v.game === 'guandan' && me >= 0 && (s & 1) === (me & 1)) { tags.push('队友'); }
      if (v.game === 'zhajinhua' && v.looked && v.looked[s]) { tags.push('已看牌'); }
      if (v.game === 'mahjong' && v.dingque && v.dingque[s] !== null &&
          v.dingque[s] !== undefined) {
        tags.push('缺' + suitName(v.dingque[s]));
      }
      tags.forEach(function (text) {
        var t = document.createElement('div');
        t.className = 'role';
        t.textContent = text;
        d.appendChild(t);
      });

      /* Mahjong melds are public information: show the peng / gang groups so
       * the table knows what every seat has exposed. */
      if (v.game === 'mahjong' && v.melds && v.melds[s] && v.melds[s].length) {
        var mrow = document.createElement('div');
        mrow.className = 'melds';
        v.melds[s].forEach(function (m) {
          var g = document.createElement('span');
          g.className = 'meld';
          g.textContent = meldName(m) + tileName(m.tile);
          mrow.appendChild(g);
        });
        d.appendChild(mrow);
      }
      box.appendChild(d);
    }
  }

  /* Table banner: one line that tells a player what the round is waiting for. */
  function tableInfo(v, players, me) {
    var info = [gameLabel(v)];
    if (v.round) { info.push('第 ' + v.round + ' 局'); }

    if (v.game === 'doudizhu') {
      info.push(v.phase === 'bidding' ? '叫地主' : (v.phase === 'over' ? '结束' : '出牌'));
      if (v.landlord !== null && v.landlord !== undefined) {
        info.push('地主：' + nameOf(players, v.landlord));
      }
      info.push('倍数 x' + v.multiplier);
    } else if (v.game === 'paodekuai') {
      info.push(v.phase === 'over' ? '结束' : '出牌');
    } else if (v.game === 'guandan') {
      info.push('打 ' + levelLabel(v.level));
      if (v.promoted) { info.push('升 ' + v.promoted + ' 级'); }
      if (v.matchOver) { info.push('一组已过 A'); }
    } else if (v.game === 'zhajinhua') {
      info.push(v.phase === 'over' ? '结束' : '下注');
      info.push('底池 ' + v.pot);
      info.push('注 ' + v.blind);
    } else if (v.game === 'mahjong') {
      info.push(v.phase === 'dingque' ? '定缺' : (v.phase === 'over' ? '结束' : '出牌'));
      info.push('牌墙 ' + v.wall);
      if (v.pending) {
        info.push(nameOf(players, v.pending.seat) + ' 可' + pendingLabel(v.pending.type));
      }
    }
    if (v.yourTurn) { info.push('轮到你了'); }
    if (v.over) { info.push('本局结束'); }
    return info.join(' · ');
  }

  function levelLabel(n) {
    var names = ['2', '3', '4', '5', '6', '7', '8', '9', '10', 'J', 'Q', 'K', 'A'];
    return names[n] || String(n);
  }

  function pendingLabel(t) {
    return { hu: '胡', peng: '碰', gang: '杠' }[t] || t;
  }

  function renderCenter(v, players, me) {
    var tp = $('tablePlay');
    tp.innerHTML = '';

    if (v.game === 'mahjong') {
      /* The discard pile is the table in Mahjong; show the last dozen tiles. */
      var ds = (v.discards || []).slice(-12);
      ds.forEach(function (d) {
        var wrap = document.createElement('div');
        wrap.className = 'pile';
        wrap.appendChild(tileEl(d.tile, true));
        var by = document.createElement('div');
        by.className = 'who';
        by.textContent = d.from === me ? '你' : nameOf(players, d.from);
        wrap.appendChild(by);
        tp.appendChild(wrap);
      });
      if (v.pending) {
        var note = document.createElement('div');
        note.className = 'table-info';
        note.textContent = '刚打出 ' + tileName(v.pending.tile) + '（' +
                           nameOf(players, v.pending.from) + '）';
        tp.appendChild(note);
      }
      return;
    }

    if (v.game === 'zhajinhua') {
      var pot = document.createElement('div');
      pot.className = 'table-info';
      var bits = ['底池 ' + v.pot];
      if (v.lastCompare) {
        bits.push(nameOf(players, v.lastCompare.winner) + ' 比赢 ' +
                  nameOf(players, v.lastCompare.loser));
      }
      pot.textContent = bits.join(' · ');
      tp.appendChild(pot);

      /* Once the seat has paid to look, the server sends its hand type. */
      if (v.handType) {
        var ht = document.createElement('div');
        ht.className = 'table-info';
        ht.textContent = '你的牌型：' + v.handType;
        tp.appendChild(ht);
      }
      return;
    }

    /* Guandan: the seats that already ran out, in finishing order. */
    if (v.game === 'guandan' && v.finishOrder && v.finishOrder.length) {
      var order = document.createElement('div');
      order.className = 'table-info';
      order.textContent = '出完顺序：' + v.finishOrder.map(function (s, i) {
        return (i + 1) + '. ' + (s === me ? '你' : nameOf(players, s));
      }).join(' · ');
      tp.appendChild(order);
    }

    if (v.table && v.table.cards) {
      v.table.cards.forEach(function (id) { tp.appendChild(cardEl(id, true)); });
      var who = document.createElement('div');
      who.className = 'table-info';
      var ln = players[v.lastPlayer];
      var word = v.game === 'guandan' ? comboName(v.table.type) : comboName(v.table.type);
      who.textContent = (ln ? ln.name : '玩家') + ' 出 ' + word;
      tp.appendChild(who);
    }
  }

  function renderHand(v, me, players) {
    var hbox = $('hand');
    hbox.innerHTML = '';
    var hand = v.hand || [];
    var mine = v.game === 'mahjong'
      ? hand.slice().sort(function (a, b) { return a - b; })
      : hand.slice().sort(function (a, b) { return b - a; });
    S.handSorted = mine;

    mine.forEach(function (id, idx) {
      var el = v.game === 'mahjong' ? tileEl(id, false) : cardEl(id, false);
      if ((S.selIdx || []).indexOf(idx) >= 0) { el.classList.add('sel'); }
      el.onclick = function () { toggleIndex(idx, el); };
      hbox.appendChild(el);
    });

    var hidden = v.game === 'zhajinhua' && !v.lookedAtHand;
    var extra = '';
    if (v.game === 'mahjong' && v.melds && me >= 0 && v.melds[me] && v.melds[me].length) {
      extra = ' · ' + v.melds[me].map(function (m) {
        return meldName(m) + tileName(m.tile);
      }).join(' ');
    }
    $('myStatus').textContent = (me >= 0 ? nameOf(players, me) : '') +
      (hidden ? ' · 牌面未看' : ' · ' + mine.length +
        (v.game === 'mahjong' ? ' 张' : ' 张')) + extra;
  }

  function addAction(label, cls, disabled, fn) {
    var b = document.createElement('button');
    b.className = 'btn ' + cls;
    b.textContent = label;
    b.disabled = !!disabled;
    b.onclick = fn;
    $('actions').appendChild(b);
    return b;
  }

  function sendAction(action, extra) {
    var msg = { t: 'action', action: action };
    if (extra) {
      for (var k in extra) {
        if (Object.prototype.hasOwnProperty.call(extra, k)) { msg[k] = extra[k]; }
      }
    }
    send(msg);
    clearSel();
  }

  function renderActions(v, me, players) {
    var box = $('actions');
    box.innerHTML = '';
    if (v.over || me < 0) { return; }

    if (v.game === 'mahjong') { renderMahjongActions(v, me, players); return; }
    if (v.game === 'zhajinhua') { renderZjhActions(v, me, players); return; }

    var canAct = !!v.yourTurn;
    var following = v.lastPlayer !== null && v.lastPlayer !== undefined;
    addAction('提示', 'ghost', !canAct, function () { send({ t: 'hint' }); });
    if (v.game === 'paodekuai' || v.game === 'guandan' || v.game === 'doudizhu') {
      addAction('不要', 'ghost', !canAct || !following, function () {
        sendAction('pass');
      });
    }
    addAction('出牌', 'primary', !canAct, function () {
      var ids = pickIds();
      if (!ids.length) { toast('请选择要出的牌'); return; }
      sendAction('play', { cards: ids });
    });
  }

  function renderZjhActions(v, me, players) {
    var box = $('actions');
    var canAct = !!v.yourTurn;
    addAction('看牌', 'ghost', !canAct || !!v.lookedAtHand, function () {
      sendAction('look');
    });
    addAction('跟注 ' + v.callCost, 'primary', !canAct, function () {
      sendAction('call');
    });

    /* A raise is measured in antes and must beat the current stake, so the
     * offerable units start one above it (pb_zjh rejects value * ante <= stake). */
    var cur = v.ante ? Math.floor(v.blind / v.ante) : 0;
    var top = v.maxRaise || 8;
    if (canAct && cur + 1 <= top) {
      var rsel = document.createElement('select');
      rsel.className = 'mini';
      for (var u = cur + 1; u <= top; u++) {
        var o = document.createElement('option');
        o.value = String(u);
        o.textContent = '加注到 ' + (u * v.ante);
        rsel.appendChild(o);
      }
      box.appendChild(rsel);
      addAction('加注', 'ghost', false, function () {
        sendAction('raise', { value: +rsel.value });
      });
    }
    addAction('弃牌', 'ghost', !canAct, function () { sendAction('fold'); });

    /* Compare needs a target: list the seats still in the hand. */
    var targets = [];
    for (var s = 0; s < v.seats; s++) {
      if (s === me || seatOut(v, s)) { continue; }
      targets.push(s);
    }
    if (targets.length) {
      var sel = document.createElement('select');
      sel.className = 'mini';
      targets.forEach(function (s) {
        var o = document.createElement('option');
        o.value = String(s);
        o.textContent = '比 ' + nameOf(players, s);
        sel.appendChild(o);
      });
      box.appendChild(sel);
      addAction('比牌', 'ghost', !canAct, function () {
        sendAction('compare', { value: +sel.value });
      });
    }
  }

  function renderMahjongActions(v, me, players) {
    var canAct = !!v.yourTurn;
    if (v.phase === 'dingque') {
      if (!canAct) { return; }
      MJ_SUITS.forEach(function (suit, i) {
        addAction('定缺' + suit, 'ghost', false, function () {
          sendAction('dingque', { value: i });
        });
      });
      return;
    }
    if (v.phase === 'over') { return; }

    if (v.pending) {
      var p = v.pending;
      /* The window asks one seat at a time; everybody else just watches. */
      if (p.seat !== me) {
        addAction('等待 ' + nameOf(players, p.seat) + '…', 'ghost', true, function () {});
        return;
      }
      addAction('胡', 'primary', p.type !== 'hu', function () { sendAction('hu'); });
      addAction('碰', 'primary', p.type !== 'peng', function () { sendAction('peng'); });
      addAction('杠', 'ghost', p.type !== 'gang', function () { sendAction('gang'); });
      addAction('过', 'ghost', false, function () { sendAction('pass'); });
      return;
    }

    addAction('胡', 'ghost', !canAct, function () { sendAction('hu'); });
    addAction('弃牌', 'primary', !canAct, function () {
      var ids = pickIds();
      if (ids.length !== 1) { toast('请选择一张要打出的牌'); return; }
      sendAction('discard', { cards: ids });
    });
  }

  function pickIds() {
    var hand = S.handSorted || [];
    var out = [];
    (S.selIdx || []).forEach(function (i) {
      if (i >= 0 && i < hand.length) { out.push(hand[i]); }
    });
    return out;
  }

  function toggleIndex(idx, el) {
    var at = S.selIdx.indexOf(idx);
    if (at >= 0) { S.selIdx.splice(at, 1); el.classList.remove('sel'); }
    else { S.selIdx.push(idx); el.classList.add('sel'); }
  }

  /* Keys must match pb_combo_type_name() (Dou Dizhu / Pao De Kuai) and
   * pb_gd_combo_name() (Guandan) in components/partybox_core. */
  function comboName(t) {
    return { single: '单张', pair: '对子', triple: '三张', triple_single: '三带一',
             triple_pair: '三带二', straight: '顺子', pair_straight: '连对',
             airplane: '飞机', airplane_single: '飞机带单', airplane_pair: '飞机带对',
             bomb: '炸弹', rocket: '王炸', four_two_single: '四带二',
             four_two_pair: '四带两对', steel_plate: '钢板',
             straight_flush: '同花顺', joker_bomb: '四王炸', none: '' }[t] || t;
  }

  // ----------------------------------------------------------------- hint ----
  function onHint(plays) {
    if (!plays.length) { toast('没有能大过当前的牌'); return; }
    var pick = plays[0];
    /* Map the suggested ids back to rendered hand indices; duplicates matter
     * for the two-deck games, so each id may only consume one slot. */
    var want = (pick.cards || []).slice();
    var used = [];
    S.selIdx = [];
    for (var i = 0; i < want.length; i++) {
      for (var j = 0; j < S.handSorted.length; j++) {
        if (used.indexOf(j) < 0 && S.handSorted[j] === want[i]) {
          used.push(j);
          S.selIdx.push(j);
          break;
        }
      }
    }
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

    /* The table action bar is rebuilt per frame in renderActions(), so there
     * are no static play / pass / hint buttons to bind here. */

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
