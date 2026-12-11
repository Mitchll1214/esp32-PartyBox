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
    pingTimer: null,
    landscapeOk: false, // the player dismissed the "turn the phone" hint
    autoplayTold: false, // already warned that the server took over this seat
    turnSeat: -1,      // seat the server is waiting on, -1 when nobody
    turnDeadline: 0,   // local Date.now() at which that turn is dropped
    turnTotalMs: 0,    // the whole turn budget, for the bar's full width
    lastPlayKey: '',   // the play currently on the felt, so a 炸弹 flashes once
  };

  /* Last label the countdown banner painted. The banner ticks four times a
   * second but its text only changes once a second, so this keeps the DOM
   * write count down; it is cleared whenever the banner is hidden. */
  var bannerKey = '';

  var $ = function (id) { return document.getElementById(id); };

  // ---------------------------------------------------------------- cards ----
  var RANKS = ['3', '4', '5', '6', '7', '8', '9', '10', 'J', 'Q', 'K', 'A', '2'];
  var SUIT_KEY = ['spade', 'heart', 'club', 'diamond'];
  var SUIT_GLYPH = { spade: '\u2660', heart: '\u2665', club: '\u2663', diamond: '\u2666' };

  /* Filled 24x24 suit silhouettes, so a card face is a real drawing instead of
   * a font glyph that changes shape between Android and iOS. */
  var SUIT_PATH = {
    spade: 'M12 1.6C12 1.6 3.9 8.9 3.9 13.9a4.6 4.6 0 0 0 8.1 2.7 4.6 4.6 0 0 0 8.1-2.7C20.1 8.9 12 1.6 12 1.6Z' +
           'M9.7 15.1c-.3 2.3-1.5 4-3.1 5.5h10.8c-1.6-1.5-2.8-3.2-3.1-5.5Z',
    heart: 'M12 21.6S3.2 15.7 3.2 9.7A4.9 4.9 0 0 1 12 6.6a4.9 4.9 0 0 1 8.8 3.1c0 6-8.8 11.9-8.8 11.9Z',
    club: 'M12 2.2a3.6 3.6 0 0 0-3.1 5.4 3.6 3.6 0 1 0-1.5 6.9 3.6 3.6 0 0 0 3.5-1.4c-.2 2.7-1.2 4.8-2.8 6.5h7.8c-1.6-1.7-2.6-3.8-2.8-6.5a3.6 3.6 0 0 0 3.5 1.4 3.6 3.6 0 1 0-1.5-6.9A3.6 3.6 0 0 0 12 2.2Z',
    diamond: 'M12 1.4 19.7 12 12 22.6 4.3 12Z',
  };

  function cardInfo(id) {
    if (id === 52) { return { rank: '小王', short: '小', suit: '', red: true, joker: true }; }
    if (id === 53) { return { rank: '大王', short: '大', suit: '', red: true, joker: true }; }
    var r = Math.floor(id / 4);
    var s = id % 4;
    return { rank: RANKS[r], short: RANKS[r], suit: SUIT_GLYPH[SUIT_KEY[s]],
             key: SUIT_KEY[s], red: (s === 1 || s === 3), joker: false };
  }

  /* Suit marks are built once per (suit, size) pair and cloned after that. A
   * 27-card Guandan hand draws 54 of these, and a discard pile adds more, so
   * rebuilding the same two-element SVG every time is the single cheapest
   * saving in the renderer. The template is never attached to the document. */
  var SUIT_TPL = {};

  function suitIcon(key, cls) {
    var tplKey = key + '|' + (cls || '');
    var tpl = SUIT_TPL[tplKey];
    if (!tpl) {
      var ns = 'http://www.w3.org/2000/svg';
      tpl = document.createElementNS(ns, 'svg');
      tpl.setAttribute('viewBox', '0 0 24 24');
      tpl.setAttribute('class', 'suit ' + (cls || ''));
      tpl.setAttribute('aria-hidden', 'true');
      var p = document.createElementNS(ns, 'path');
      p.setAttribute('d', SUIT_PATH[key]);
      p.setAttribute('fill', 'currentColor');
      tpl.appendChild(p);
      SUIT_TPL[tplKey] = tpl;
    }
    return tpl.cloneNode(true);
  }

  /* One card face: top-left rank+suit, a centred suit, and an inverted
   * bottom-right corner, like a real playing card. On the cloth (`small`) the
   * centre pip shrinks and the bottom corner is dropped, because at 35px wide
   * a mirrored corner would collide with the rank. */
  function cardEl(id, small) {
    var c = cardInfo(id);
    var el = document.createElement('div');
    el.className = 'pcard' + (small ? ' small' : '') + (c.red ? ' red' : '') +
                   (c.joker ? ' joker' : '') + (c.key ? ' suit-' + c.key : '');
    el.dataset.card = String(id);

    function corner(cls) {
      var box = document.createElement('span');
      box.className = 'corner ' + cls;
      var r = document.createElement('span');
      /* "10" is two digits in a column meant for one, so it gets its own class
       * with a tighter size and tracking instead of overflowing the corner. */
      r.className = 'r' + (c.short === '10' ? ' ten' : '');
      r.textContent = c.short;
      box.appendChild(r);
      if (!c.joker) { box.appendChild(suitIcon(c.key, 'cs')); }
      return box;
    }

    el.appendChild(corner('tl'));

    var pip = document.createElement('span');
    pip.className = 'pip';
    if (c.joker) {
      pip.classList.add('joker-pip');
      var jt = document.createElement('span');
      jt.className = 'jt';
      jt.textContent = 'JOKER';
      pip.appendChild(jt);
    } else {
      pip.appendChild(suitIcon(c.key, 'big'));
    }
    el.appendChild(pip);

    if (!small) { el.appendChild(corner('br')); }
    return el;
  }

  /* Face-down card: the diamond-lattice back, used for other seats' hands. */
  function cardBackEl(small) {
    var el = document.createElement('div');
    el.className = 'pcard back' + (small ? ' mini' : '');
    el.setAttribute('aria-hidden', 'true');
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
    if (name !== 'table') {
      clearSel();
      /* The countdown belongs to the felt; leaving the table must take it
       * away, or it reappears on the next hand with a stale number. */
      var tb = $('turnBanner');
      if (tb) { tb.hidden = true; }
    }
    document.body.classList.toggle('on-table', name === 'table');
    updateRotateHint();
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
  /* The shelf. One card per ruleset, but the *list* comes from hello.games:
   * a ruleset the firmware does not implement never gets a card, and a
   * disabled one is dimmed rather than hidden so the shelf does not look
   * broken. Artwork and blurb are keyed by pb_game_slug(); anything unknown
   * falls back to a plain card. */
  var GAME_ART = {
    doudizhu: '<svg viewBox="0 0 40 40" role="presentation">' +
      '<rect x="6.5" y="10" width="15" height="22" rx="3" transform="rotate(-12 14 21)"/>' +
      '<rect x="18" y="8.5" width="15.5" height="23" rx="3"/>' +
      '<circle class="fill" cx="25.8" cy="20" r="2.6"/></svg>',
    paodekuai: '<svg viewBox="0 0 40 40" role="presentation">' +
      '<rect x="7" y="7.5" width="17" height="25" rx="3"/>' +
      '<path d="M28 13h6M28 20h9M28 27h6"/></svg>',
    zhajinhua: '<svg viewBox="0 0 40 40" role="presentation">' +
      '<rect x="16.5" y="12" width="12" height="18" rx="2.5" transform="rotate(22 22.5 21)"/>' +
      '<rect x="11.5" y="12" width="12" height="18" rx="2.5" transform="rotate(-22 17.5 21)"/>' +
      '<rect x="14" y="9" width="12.5" height="20" rx="2.5"/></svg>',
    guandan: '<svg viewBox="0 0 40 40" role="presentation">' +
      '<rect x="5" y="13" width="10" height="16" rx="2"/>' +
      '<rect x="10" y="10.5" width="10" height="16" rx="2"/>' +
      '<rect x="20" y="10.5" width="10" height="16" rx="2"/>' +
      '<rect x="25" y="13" width="10" height="16" rx="2"/></svg>',
    mahjong: '<svg viewBox="0 0 40 40" role="presentation">' +
      '<rect x="10" y="5.5" width="20" height="29" rx="4"/>' +
      '<circle class="fill" cx="16.5" cy="13" r="2"/>' +
      '<circle class="fill" cx="23.5" cy="13" r="2"/>' +
      '<circle class="fill" cx="16.5" cy="20" r="2"/>' +
      '<circle class="fill" cx="23.5" cy="20" r="2"/>' +
      '<circle class="fill" cx="20" cy="27" r="2"/></svg>',
    niuniu: '<svg viewBox="0 0 40 40" role="presentation">' +
      '<path d="M13 18c0-4.5-1-7-3-8.5 3 .3 5.5 2 6.8 4.6"/>' +
      '<path d="M27 18c0-4.5 1-7 3-8.5-3 .3-5.5 2-6.8 4.6"/>' +
      '<path d="M11 19.5c0-3 4-5 9-5s9 2 9 5v4.5c0 4-4 6.5-9 6.5s-9-2.5-9-6.5z"/>' +
      '<circle class="fill" cx="16.5" cy="22" r="1.4"/>' +
      '<circle class="fill" cx="23.5" cy="22" r="1.4"/></svg>',
    _default: '<svg viewBox="0 0 40 40" role="presentation">' +
      '<rect x="10" y="7" width="20" height="26" rx="3"/></svg>',
  };

  /* One line each, describing only what the ruleset actually does. Anything
   * longer is a lie on a 390px screen. */
  var GAME_BLURB = {
    doudizhu: '三人一桌，叫分抢地主，炸弹翻倍。',
    paodekuai: '三人或四人，先把手牌走完为胜。',
    zhajinhua: '三张牌定胜负，看牌、跟注、弃牌。',
    guandan: '双副牌四人组队，级牌升级。',
    mahjong: '四川血战到底，定缺、碰、杠、胡。',
    niuniu: '五张牌凑牛，庄闲比牌结算。',
  };

  /* The accent triple and the felt cloth are scoped to [data-game] in app.css.
   * Writing the slug on <body> lets every rule in the table screen pick up the
   * current ruleset's colour without a per-game class anywhere. */
  function setGameTheme(slug) {
    if (slug) { document.body.setAttribute('data-game', slug); }
    else { document.body.removeAttribute('data-game'); }
  }

  function seatRangeLabel(g) {
    if (!g.minSeats) { return ''; }
    return (g.minSeats === g.maxSeats)
      ? g.minSeats + ' 人'
      : g.minSeats + '–' + g.maxSeats + ' 人';
  }

  function renderGameCards() {
    var grid = $('gameGrid');
    if (!grid) { return; }
    grid.innerHTML = '';
    var playable = 0;

    S.games.forEach(function (g) {
      var on = !!(g.enabled && g.implemented);
      if (on) { playable++; }

      var card = document.createElement('div');
      card.className = 'game-card' + (on ? '' : ' off');
      card.setAttribute('data-game', g.id);

      var art = document.createElement('div');
      art.className = 'gc-art';
      art.innerHTML = GAME_ART[g.id] || GAME_ART._default;

      var name = document.createElement('div');
      name.className = 'gc-name';
      name.textContent = g.name;

      var blurb = document.createElement('div');
      blurb.className = 'gc-blurb';
      blurb.textContent = GAME_BLURB[g.id] || '';

      var meta = document.createElement('div');
      meta.className = 'gc-meta';
      var kinds = [];
      var seats = seatRangeLabel(g);
      if (seats) { kinds.push([seats, '']); }
      if (g.stakes && g.stakes.length) {
        kinds.push(['底分 ' + g.stakes.join('/'), '']);
      }
      kinds.push([(g.id === 'mahjong') ? '麻将' : '扑克', '']);
      kinds.forEach(function (kv) {
        var b = document.createElement('span');
        b.className = 'badge' + (kv[1] ? ' ' + kv[1] : '');
        b.textContent = kv[0];
        meta.appendChild(b);
      });
      /* Filled in by updateRoomCounts() on every lobby frame. */
      var rooms = document.createElement('span');
      rooms.className = 'badge gc-rooms';
      rooms.textContent = '空闲';
      meta.appendChild(rooms);

      var go = document.createElement('button');
      go.className = 'btn primary sm gc-go';
      go.textContent = on ? '开桌' : (g.enabled ? '暂未开放' : '已关闭');
      go.disabled = !on;
      go.onclick = function () { pickGame(g.id); };

      card.appendChild(art);
      card.appendChild(name);
      card.appendChild(blurb);
      card.appendChild(meta);
      card.appendChild(go);
      grid.appendChild(card);
    });

    var badge = $('gamesBadge');
    if (badge) {
      badge.className = 'badge' + (playable ? ' green' : '');
      badge.textContent = playable + ' / ' + S.games.length + ' 可玩';
    }
    var empty = $('gamesEmpty');
    if (empty) { empty.hidden = playable > 0; }
  }

  /* How many tables of each ruleset are open right now. The lobby frame is the
   * only source for this, so it is refreshed from there and nowhere else. */
  function updateRoomCounts(rooms) {
    var counts = {};
    (rooms || []).forEach(function (r) {
      if (r.state === 'empty') { return; }
      counts[r.game] = (counts[r.game] || 0) + 1;
    });
    var cards = $('gameGrid') ? $('gameGrid').children : [];
    for (var i = 0; i < cards.length; i++) {
      var b = cards[i].querySelector('.gc-rooms');
      if (!b) { continue; }
      var n = counts[cards[i].getAttribute('data-game')] || 0;
      b.className = 'badge gc-rooms' + (n ? ' green' : '');
      b.textContent = n ? (n + ' 桌') : '空闲';
    }
  }

  /* ---- create flow: pick the game, size the table, confirm ---- */
  var createStep = 1;

  function showStep(n) {
    createStep = n;
    $('stepPick').hidden = (n !== 1);
    $('stepTable').hidden = (n !== 2);
    $('stepConfirm').hidden = (n !== 3);
    var bar = $('createSteps');
    if (bar) {
      for (var i = 0; i < bar.children.length; i++) {
        bar.children[i].className = (i < n) ? 'on' : '';
      }
    }
    if (n === 3) { fillConfirm(); }
  }

  function pickedGame() {
    var sel = $('gameSelect');
    var opt = sel && sel.selectedOptions[0];
    if (!opt || !opt.value) { return null; }
    return opt;
  }

  function fillConfirm() {
    var opt = pickedGame();
    $('cfGame').textContent = opt ? opt.textContent.replace(/（.*$/, '') : '—';
    $('cfSeats').textContent = $('seatSelect').value ? ($('seatSelect').value + ' 人') : '—';
    $('cfStake').textContent = $('stakeSelect').value ? ($('stakeSelect').value + ' 分') : '—';
  }

  /* Tapping a card jumps straight to step 2 with that game already selected:
   * the pick is the first step, so repeating it in the form would be dead UI. */
  function pickGame(slug) {
    var sel = $('gameSelect');
    if (!sel) { return; }
    sel.value = slug;
    fillSeatSelect();
    var badge = $('createGame');
    if (badge) {
      var g = gameById(slug);
      badge.textContent = g ? g.name : '';
      badge.className = 'badge gold';
    }
    showStep(2);
    if (S.screen !== 'lobby') { setScreen('lobby'); }
  }

  function gameById(slug) {
    for (var i = 0; i < S.games.length; i++) {
      if (S.games[i].id === slug) { return S.games[i]; }
    }
    return null;
  }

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
      o.dataset.stakes = JSON.stringify(g.stakes || []);
      sel.appendChild(o);
      any = true;
    });
    if (!any) {
      var o = document.createElement('option');
      o.textContent = '暂无可用的游戏';
      o.disabled = true;
      sel.appendChild(o);
    }
    renderGameCards();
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
      if (n === min) { o.selected = true; }
      seats.appendChild(o);
    }
    fillStakes();
  }

  /* 底分 levels come from the device per game: Dou Dizhu scores a bid multiple
   * while Zhajinhua treats the same number as an ante, so one shared table
   * would be wrong for at least one of them. */
  function fillStakes() {
    var sel = $('stakeSelect');
    var game = $('gameSelect').selectedOptions[0];
    var levels = [];
    if (game && game.dataset.stakes) {
      try { levels = JSON.parse(game.dataset.stakes) || []; } catch (e) { levels = []; }
    }
    if (!levels.length) { levels = [1, 2, 5, 10]; }
    sel.innerHTML = '';
    levels.forEach(function (v, i) {
      var o = document.createElement('option');
      o.value = String(v);
      o.textContent = v + ' 分';
      if (i === 0) { o.selected = true; }
      sel.appendChild(o);
    });
  }

  function renderLobby(rooms) {
    var list = $('roomList');
    list.innerHTML = '';
    var joinable = 0;
    rooms.forEach(function (r) {
      if (r.state === 'empty') { return; }
      var open = (r.state === 'waiting' && (r.humans || 0) + (r.robots || 0) < r.seats);
      if (open) { joinable++; }

      var li = document.createElement('li');
      li.className = 'room-item' + (open ? '' : ' busy');
      li.setAttribute('data-game', r.game);

      var info = document.createElement('div');
      info.className = 'info';
      var title = document.createElement('div');
      title.className = 'title';
      title.textContent = r.gameName + ' · 房间 ' + (r.id + 1);
      var sub = document.createElement('div');
      sub.className = 'sub';
      sub.textContent = '底分 ' + r.stake + ' · 真人 ' + (r.humans || 0) +
                        ' / 机器人 ' + (r.robots || 0) +
                        ' · 已打 ' + (r.handsPlayed || 0) + ' 局';
      info.appendChild(title);
      info.appendChild(sub);

      /* Occupancy is the number a player actually looks for, so it is a badge
       * of its own rather than a phrase buried in the sub line. */
      var seats = document.createElement('span');
      seats.className = 'badge' + (open ? ' green' : '');
      seats.textContent = ((r.humans || 0) + (r.robots || 0)) + '/' + r.seats;

      var state = document.createElement('span');
      state.className = 'state' + (r.state === 'playing' ? ' playing' : '');
      state.textContent = stateName(r.state);

      var btn = document.createElement('button');
      btn.className = 'btn ghost sm';
      btn.textContent = open ? '加入' : (r.state === 'playing' ? '进行中' : '不可加入');
      btn.disabled = !open;
      btn.onclick = function () { send({ t: 'join_room', room: r.id }); };

      li.appendChild(info);
      li.appendChild(seats);
      li.appendChild(state);
      li.appendChild(btn);
      list.appendChild(li);
    });

    var empty = $('lobbyEmpty');
    if (empty) { empty.hidden = list.children.length > 0; }
    var badge = $('roomsBadge');
    if (badge) {
      badge.className = 'badge' + (joinable ? ' green' : '');
      badge.textContent = joinable ? (joinable + ' 桌可加入') : '暂无可加入';
    }
    updateRoomCounts(rooms);
    if (S.screen === 'lobby') { loadLeaderboard(); }
  }

  function stateName(s) {
    return { waiting: '等待中', confirm_robots: '确认机器人', playing: '进行中',
             settled: '已结束', empty: '空闲' }[s] || s;
  }

  /* Rank, name, then the three numbers the server actually keeps for a player:
   * total score, matches played and wins. Nothing else is invented here. */
  function loadLeaderboard() {
    fetch('/api/leaderboard')
      .then(function (r) { return r.json(); })
      .then(function (rows) {
        var ol = $('leaderboard');
        ol.innerHTML = '';
        var has = !!(rows && rows.length);
        if (!has) {
          var li = document.createElement('li');
          li.className = 'empty';
          li.textContent = '还没有战绩';
          ol.appendChild(li);
        }
        (rows || []).slice(0, 8).forEach(function (row) {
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
        var empty = $('boardEmpty');
        if (empty) { empty.hidden = has; }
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
  /* navigator.clipboard only exists in a secure context, and this client is
   * served over plain http from the device's LAN address, so the fallback is
   * the normal path here rather than an afterthought: select the number and
   * copy it with execCommand, or show it so the player can read it out. */
  function copyRoomCode() {
    var code = $('roomCode');
    var text = code ? code.textContent : '';
    if (!text || text === '—') { toast('还没有房间号'); return; }

    var done = function () { toast('房间号 ' + text + ' 已复制'); };
    var selectAndCopy = function () {
      var range = document.createRange();
      range.selectNodeContents(code);
      var sel = window.getSelection();
      if (!sel) { toast('房间号：' + text); return; }
      sel.removeAllRanges();
      sel.addRange(range);
      var ok = false;
      try { ok = document.execCommand('copy'); } catch (e) { ok = false; }
      sel.removeAllRanges();
      if (ok) { done(); } else { toast('房间号：' + text); }
    };

    if (navigator.clipboard && navigator.clipboard.writeText) {
      navigator.clipboard.writeText(text).then(done, selectAndCopy);
    } else {
      selectAndCopy();
    }
  }

  function onRoom(msg) {
    S.room = msg;
    var r = msg.room;
    $('roomTitle').textContent = r.gameName + ' · 房间 ' + (r.id + 1);
    $('roomMeta').textContent = r.seats + ' 人桌 · 底分 ' + r.stake + ' · ' +
                                stateName(r.state) + ' · 已打 ' + (r.handsPlayed || 0) + ' 局';
    /* The room number is what a player reads out loud to the person next to
     * them, so it is shown as the same 1-based number the lobby and the title
     * use -- never the raw 0-based index. */
    var code = $('roomCode');
    if (code) { code.textContent = String(r.id + 1); }
    /* The felt and the waiting room both carry the ruleset's colour. */
    setGameTheme(r.game);

    var ul = $('seatList');
    ul.innerHTML = '';
    var you0 = msg.you || {};
    (msg.players || []).forEach(function (p) {
      var isMe = (p.seat === you0.seat);
      var li = document.createElement('li');
      li.className = 'seat' + (p.occupied ? '' : ' empty') + (isMe ? ' me' : '');
      li.setAttribute('data-game', r.game);

      /* A monogram stands in for the avatar: the server has no pictures, and a
       * coloured circle with the first character stays readable at 24px. */
      var av = document.createElement('span');
      av.className = 'av';
      av.textContent = p.occupied ? (p.name || '?').slice(0, 1) : '+';
      li.appendChild(av);

      var nm = document.createElement('span');
      nm.className = 'nm';
      nm.textContent = p.occupied ? p.name : '空位';
      li.appendChild(nm);

      if (p.occupied) {
        if (r.host === p.seat) {
          var host = document.createElement('span');
          host.className = 'tag host';
          host.textContent = '房主';
          li.appendChild(host);
        }
        var t;
        if (p.robot) {
          t = document.createElement('span');
          t.className = 'tag robot';
          t.textContent = '机器人';
        } else if (!p.connected) {
          t = document.createElement('span');
          t.className = 'tag off';
          t.textContent = '掉线';
        } else if (p.ready) {
          t = document.createElement('span');
          t.className = 'tag ready';
          t.textContent = '已准备';
        } else {
          t = document.createElement('span');
          t.className = 'tag';
          t.textContent = '未准备';
        }
        li.appendChild(t);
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

    /* 连续超时后服务端接管这一座位。不提示的话，玩家只会看到自己的操作
     * 按钮变灰，像是卡住了；只说一次，恢复操作后再告一次。 */
    if (you.autoplay && !S.autoplayTold) {
      S.autoplayTold = true;
      toast('你已连续超时，本局由机器人托管');
    } else if (!you.autoplay) {
      S.autoplayTold = false;
    }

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
    anchorTurn(msg);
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
    renderTurnBanner();
  }

  // ------------------------------------------------------- turn countdown ----
  /* The server only pushes a frame when the state changes, so the countdown has
   * to run on the local clock: a frame says "this seat has N ms left" and the
   * bar then drains by itself until the next frame re-anchors it. */
  function anchorTurn(msg) {
    var r = msg && msg.room;
    var playing = r && r.state === 'playing';
    var seat = playing ? r.turnSeat : null;
    if (seat === null || seat === undefined || seat < 0 || !(r.turnLeftMs > 0)) {
      S.turnSeat = -1;
      S.turnDeadline = 0;
      S.turnTotalMs = 0;
      renderTurnBanner();
      return;
    }
    var prev = S.turnSeat;
    S.turnSeat = seat;
    S.turnTotalMs = r.turnTotalMs > 0 ? r.turnTotalMs : r.turnLeftMs;
    S.turnDeadline = Date.now() + r.turnLeftMs;
    var me = (msg.you && msg.you.seat !== undefined) ? msg.you.seat : -1;
    /* Announce the hand-over once: a phone lying on the table gives no clue
     * that it is waiting for its owner. */
    if (me >= 0 && seat === me && prev !== me) {
      toast('轮到你了');
      if (navigator.vibrate) { navigator.vibrate(60); }
    }
    renderTurnBanner();
  }

  function renderTurnBanner() {
    var box = $('turnBanner');
    if (!box) { return; }
    if (S.turnSeat < 0 || S.screen !== 'table') {
      if (!box.hidden) { box.hidden = true; }
      /* Forget the label: the next time the banner appears it must repaint
       * even if the seat and second happen to repeat a previous value. */
      bannerKey = '';
      return;
    }
    var me = (S.room && S.room.you) ? S.room.you.seat : -1;
    var mine = S.turnSeat === me;
    var total = S.turnTotalMs > 0 ? S.turnTotalMs : 1;
    var left = Math.max(0, S.turnDeadline - Date.now());
    var secs = Math.ceil(left / 1000);
    box.hidden = false;
    /* This runs four times a second against a clock that only moves once, so
     * the label is rewritten only when the second (or the urgency) changes.
     * The bar's width does move every tick and is cheap to set. */
    var key = (mine ? 'm' : 'o:' + S.turnSeat) + ':' + secs + ':' + (left > 0 ? 1 : 0) +
              ':' + (left <= 5000 ? 1 : 0);
    if (key !== bannerKey) {
      bannerKey = key;
      box.classList.toggle('mine', mine);
      box.classList.toggle('hurry', left <= 5000);
      $('turnText').textContent = mine
        ? (left > 0 ? '轮到你了 · ' + secs + 's' : '轮到你了 · 即将托管')
        : nameOf((S.room && S.room.players) || [], S.turnSeat) +
          (left > 0 ? ' 思考中 · ' + secs + 's' : ' 即将托管');
    }
    $('turnBar').style.width = (Math.min(100, left / total * 100)) + '%';
  }

  /* Keep every hand on one row. Guandan deals 27 cards and a 390px phone gives
   * roughly 380px of usable width, so the cards have to overlap. The overlap is
   * measured from the real layout instead of assumed, because the card width
   * changes at the 380px breakpoint and with the device pixel ratio. */
  function fitHand() {
    var box = $('hand');
    if (!box) { return; }
    var cards = box.children;
    /* Both knobs are recomputed from scratch on every frame, so a hand that
     * shrinks (a card played) gets its full card width back. */
    box.style.removeProperty('--overlap');
    box.style.removeProperty('--card-w');
    if (!cards.length) { return; }

    var avail = box.clientWidth - 8;
    var cardW = cards[0].getBoundingClientRect().width || 46;
    if (!avail || !cardW) { return; }
    var n = cards.length;
    if (cardW * n <= avail) { return; }

    /* Spread the shortfall over the gaps, but never hide more than 78% of a
     * card: the rank in the top-left corner must stay readable. */
    var cap = cardW * 0.78;
    var need = (cardW * n - avail) / (n - 1);
    if (need <= cap) {
      box.style.setProperty('--overlap', need.toFixed(2) + 'px');
      return;
    }

    /* Even the deepest overlap cannot fit -- 27 cards on a very narrow phone.
     * Narrow the cards instead of clipping the outer ones, solving for the
     * widest card that fits at maximum overlap:
     *   w * n - (n - 1) * 0.78w <= avail   =>   w <= avail / (0.22n + 0.78) */
    var w = Math.max(24, avail / (0.22 * n + 0.78));
    box.style.setProperty('--card-w', w.toFixed(2) + 'px');
    box.style.setProperty('--overlap', (w * 0.78).toFixed(2) + 'px');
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

  /* Real tile faces, drawn as inline SVG in a 100x140 box. The ivory body,
   * edge and shadow live in CSS (.mtile); only the engraved face is SVG, so
   * the drawing scales from the 46px hand tile down to the 28px discard. */
  var MJ_DOTS = {
    1: [[50, 70]],
    2: [[50, 42], [50, 98]],
    3: [[30, 40], [50, 70], [70, 100]],
    4: [[34, 46], [66, 46], [34, 94], [66, 94]],
    5: [[32, 44], [68, 44], [50, 70], [32, 96], [68, 96]],
    6: [[34, 40], [66, 40], [34, 70], [66, 70], [34, 100], [66, 100]],
    7: [[34, 34], [66, 34], [34, 62], [66, 62], [50, 86], [34, 112], [66, 112]],
    8: [[34, 32], [66, 32], [34, 58], [66, 58], [34, 84], [66, 84], [34, 110], [66, 110]],
    9: [[28, 38], [50, 38], [72, 38], [28, 70], [50, 70], [72, 70], [28, 102], [50, 102], [72, 102]]
  };
  var MJ_STICKS = {
    2: [[50, 42], [50, 98]],
    3: [[50, 34], [50, 70], [50, 106]],
    4: [[34, 46], [66, 46], [34, 94], [66, 94]],
    5: [[34, 42], [66, 42], [50, 70], [34, 98], [66, 98]],
    6: [[34, 40], [66, 40], [34, 70], [66, 70], [34, 100], [66, 100]],
    7: [[50, 28], [30, 60], [50, 60], [70, 60], [30, 100], [50, 100], [70, 100]],
    8: [[26, 44], [42, 44], [58, 44], [74, 44], [26, 96], [42, 96], [58, 96], [74, 96]],
    9: [[28, 36], [50, 36], [72, 36], [28, 70], [50, 70], [72, 70], [28, 104], [50, 104], [72, 104]]
  };
  var MJ_ROW_H = { 2: 42, 3: 28, 4: 34, 5: 26, 6: 24, 7: 21, 8: 30, 9: 22 };

  /* 筒子：同心环，外圈着色、内圈留象牙白，像真牌上的圆孔；一筒整颗红、
   * 五筒中心一颗红，沿用传统筒子的配色。 */
  function mjDot(cx, cy, r, red) {
    var c = red ? '#b3322c' : 'currentColor';
    return '<circle cx="' + cx + '" cy="' + cy + '" r="' + r + '" fill="' + c + '"/>' +
           '<circle cx="' + cx + '" cy="' + cy + '" r="' + (r * 0.74) + '" fill="#fffdf7"/>' +
           '<circle cx="' + cx + '" cy="' + cy + '" r="' + (r * 0.48) + '" fill="' + c + '"/>' +
           '<circle cx="' + cx + '" cy="' + cy + '" r="' + (r * 0.22) + '" fill="#fffdf7"/>';
  }

  /* 条子：一根竹子，中间一道留白作节，上下各压一道浅刻痕；五条中间那根
   * 按传统上红。 */
  function mjStick(cx, cy, h, w, red) {
    var x = cx - w / 2, y = cy - h / 2;
    var c = red ? '#b3322c' : 'currentColor';
    return '<rect x="' + x + '" y="' + y + '" width="' + w + '" height="' + h +
           '" rx="' + (w / 2) + '" fill="' + c + '"/>' +
           '<rect x="' + (cx - w * 0.15) + '" y="' + (y + w * 0.5) + '" width="' + (w * 0.3) +
           '" height="' + (h - w) + '" rx="' + (w * 0.15) +
           '" fill="rgba(255,255,255,.74)"/>' +
           '<rect x="' + (x + w * 0.08) + '" y="' + (y + h * 0.2) + '" width="' + (w * 0.84) +
           '" height="1.5" rx="0.75" fill="rgba(0,0,0,.14)"/>' +
           '<rect x="' + (x + w * 0.08) + '" y="' + (y + h * 0.8) + '" width="' + (w * 0.84) +
           '" height="1.5" rx="0.75" fill="rgba(0,0,0,.14)"/>';
  }

  /* 一条是传统的那只鸟：绿身、红冠红尾，28px 下也认得出。 */
  function mjBird() {
    return '<path d="M50 20 L58 39 L42 39 Z" fill="#b3322c"/>' +
           '<circle cx="50" cy="49" r="13" fill="currentColor"/>' +
           '<path d="M63 51 L86 57 L64 63 Z" fill="#c98a1e"/>' +
           '<ellipse cx="50" cy="93" rx="21" ry="27" fill="currentColor"/>' +
           '<path d="M50 116 L26 136 L74 136 Z" fill="#b3322c"/>' +
           '<circle cx="45" cy="46" r="3.4" fill="#fffdf7"/>' +
           '<path d="M31 93 Q50 108 69 93" fill="none" stroke="rgba(255,255,255,.72)" stroke-width="2.8"/>' +
           '<path d="M38 78 Q50 88 62 78" fill="none" stroke="rgba(255,255,255,.5)" stroke-width="2.2"/>';
  }

  function mjFace(kind) {
    var suit = Math.floor(kind / 9);
    var n = (kind % 9) + 1;
    var body = '';
    if (suit === 0) {
      body = '<text class="mn" x="50" y="66" text-anchor="middle">' + MJ_NUMS[n - 1] + '</text>' +
             '<text class="mw" x="50" y="128" text-anchor="middle">萬</text>';
    } else if (suit === 1) {
      if (n === 1) {
        body = mjBird();
      } else {
        var sticks = MJ_STICKS[n] || [];
        var h = MJ_ROW_H[n] || 26;
        var w = n >= 8 ? 8 : 11;
        var redStick = n === 5 ? 2 : -1; /* 五条中间那根 */
        for (var i = 0; i < sticks.length; i++) {
          body += mjStick(sticks[i][0], sticks[i][1], h, w, i === redStick);
        }
      }
    } else {
      var dots = MJ_DOTS[n] || [];
      var r = n === 1 ? 27 : n === 2 ? 21 : n <= 4 ? 17 : n <= 6 ? 15 : n === 7 ? 13 : 12;
      var allRed = n === 1;        /* 一筒整颗红 */
      var redDot = n === 5 ? 2 : -1; /* 五筒中心那颗红 */
      for (var k = 0; k < dots.length; k++) {
        body += mjDot(dots[k][0], dots[k][1], r, allRed || k === redDot);
      }
    }
    return '<svg class="mface" viewBox="0 0 100 140" preserveAspectRatio="xMidYMid meet">' +
           body + '</svg>';
  }

  /* Each of the 27 tile faces is built once and reused: the engraving is a
   * fixed string per kind, and a full hand plus the discard piles ask for the
   * same faces on every frame. */
  var MJ_FACE = {};

  /* `size` is false for a hand tile, true for the 28px discard, and 'micro'
   * for the seat / meld strips where the face only has to stay recognisable. */
  function tileEl(kind, size) {
    var t = tileInfo(kind);
    var el = document.createElement('div');
    el.className = 'mtile' +
                   (size === 'micro' ? ' micro' : (size ? ' small' : '')) +
                   (t.suitNo === 0 ? ' wan' : t.suitNo === 1 ? ' tiao' : ' tong');
    el.innerHTML = MJ_FACE[kind] || (MJ_FACE[kind] = mjFace(kind));
    return el;
  }

  function tileName(kind) {
    var t = tileInfo(kind);
    return t.rank + t.suit;
  }

  function suitName(n) { return MJ_SUITS[n] || ('缺' + n); }

  function nameOf(players, seat) {
    var p = players[seat];
    return (p && p.name) ? p.name : '座位' + (seat + 1);
  }

  function gameLabel(v) { return { doudizhu: '斗地主', paodekuai: '跑得快',
    zhajinhua: '炸金花', guandan: '掼蛋', mahjong: '四川麻将',
    niuniu: '牛牛' }[v.game] || v.game; }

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
    /* Niu Niu reveals the hand type instead of a card count once the round is
     * settled: five cards are always held, so the count says nothing. */
    if (v.game === 'niuniu' && v.hands && v.hands[s]) {
      return v.hands[s].type + ' x' + v.hands[s].multiplier;
    }
    var n = (v.cardsLeft && v.cardsLeft[s] !== undefined) ? v.cardsLeft[s] : '-';
    return n + ' 张';
  }

  /* Where an opponent sits around the felt. Seats are spread evenly on an arc
   * from the right edge (0°) over the top (90°) to the left edge (180°),
   * skipping the bottom, which is the local player. `index` counts clockwise
   * from the local player, and the server advances turns with
   * `(seat + 1) % seats`, so index 0 -- the 下家 -- has to land on the right
   * and the 上家 on the left, matching the direction play actually travels. */
  function seatRail(index, total) {
    var angle = (index + 1) * 180 / (total + 1);
    if (angle <= 65) { return 'right'; }
    if (angle >= 115) { return 'left'; }
    return 'top';
  }

  function seatCardBacks(v, s) {
    var n = (v.cardsLeft && v.cardsLeft[s] !== undefined) ? v.cardsLeft[s] : 0;
    var wrap = document.createElement('div');
    wrap.className = 'backs';
    var shown = Math.max(0, Math.min(3, n));
    for (var i = 0; i < shown; i++) {
      var b = cardBackEl(true);
      b.style.setProperty('--i', String(i));
      wrap.appendChild(b);
    }
    return wrap;
  }

  /* Roles are colour-coded because they change how a hand is read: the
   * landlord and the banker are on their own side, a Guandan partner is not,
   * and a Mahjong 定缺 suit is a warning. Shared by the opponent plates and
   * the local status line so the two never disagree. */
  function seatRoles(v, seat, me, offline) {
    var roles = [];
    if (v.game === 'doudizhu' && v.landlord !== null && v.landlord !== undefined) {
      var isLord = (v.landlord === seat);
      roles.push([isLord ? '地主' : '农民', isLord ? 'lord' : 'farm']);
    }
    if (v.game === 'guandan' && me >= 0 && (seat & 1) === (me & 1)) {
      roles.push(['队友', 'mate']);
    }
    if (v.game === 'zhajinhua' && v.looked && v.looked[seat]) { roles.push(['已看牌', 'info']); }
    if (v.game === 'niuniu' && v.banker === seat) { roles.push(['庄', 'lord']); }
    if (v.game === 'niuniu' && v.bet && v.bet[seat] > 0 && v.banker !== seat) {
      roles.push(['注 x' + v.bet[seat], 'info']);
    }
    if (v.game === 'mahjong' && v.dingque && v.dingque[seat] !== null &&
        v.dingque[seat] !== undefined) {
      roles.push(['缺' + suitName(v.dingque[seat]), 'warn']);
    }
    if (v.game === 'mahjong' && v.hu && v.hu[seat]) { roles.push(['已胡', 'info']); }
    /* 欢乐斗地主 明牌: everybody can see who turned their hand face up. */
    if (v.game === 'doudizhu' && v.shown && v.shown[seat]) { roles.push(['明牌', 'info']); }
    if (offline) { roles.push(['掉线', 'warn']); }
    return roles;
  }

  function renderOpponents(v, players, me) {
    var rails = { top: $('seatsTop'), left: $('seatsLeft'), right: $('seatsRight') };
    rails.top.innerHTML = '';
    rails.left.innerHTML = '';
    rails.right.innerHTML = '';

    /* Collect the other seats clockwise from the local player, then deal them
     * onto the rails so the arrangement matches the circle. Starting at seat 0
     * instead would put the next player on the left at a 4-seat table, which
     * reads as playing in the wrong direction. */
    var others = [];
    for (var k = 1; k < v.seats; k++) {
      others.push(me >= 0 ? (me + k) % v.seats : k);
    }

    others.forEach(function (seat, i) {
      var active = v.currentSeat === seat || !!(v.pending && v.pending.seat === seat);
      var pinfo = players[seat] || {};
      /* A seat whose owner dropped is not the same as one who folded: the
       * cards are still there, so it gets its own quiet state instead of the
       * greyed-out "out" look. */
      var offline = (pinfo.occupied && !pinfo.connected && !pinfo.robot);
      var d = document.createElement('div');
      d.className = 'opponent' + (active ? ' active' : '') +
                    (seatOut(v, seat) ? ' out' : '') +
                    (offline ? ' offline' : '');

      var head = document.createElement('div');
      head.className = 'op-head';

      var avatar = document.createElement('div');
      avatar.className = 'avatar';
      avatar.textContent = (nameOf(players, seat) || '?').slice(0, 1);
      head.appendChild(avatar);

      var meta = document.createElement('div');
      meta.className = 'op-meta';
      var nm = document.createElement('div');
      nm.className = 'nm';
      nm.textContent = nameOf(players, seat);
      meta.appendChild(nm);
      var cnt = document.createElement('div');
      cnt.className = 'cnt';
      /* The count is the number a player watches, so it leads and the running
       * score follows it -- both come from the server's player frame. */
      var score = (typeof pinfo.score === 'number') ? pinfo.score : null;
      cnt.textContent = handBox(v, seat) +
        (score === null ? '' : ' · ' + (score > 0 ? '+' : '') + score);
      meta.appendChild(cnt);
      head.appendChild(meta);
      d.appendChild(head);

      var roles = seatRoles(v, seat, me, offline);
      if (roles.length) {
        var row = document.createElement('div');
        row.className = 'roles';
        roles.forEach(function (rv) {
          var t = document.createElement('span');
          t.className = 'role ' + rv[1];
          t.textContent = rv[0];
          row.appendChild(t);
        });
        d.appendChild(row);
      }

      /* The face-down stack is the visual cue for "this many cards left"; the
       * number next to it stays exact for tables above 3 cards. 欢乐斗地主
       * 明牌 replaces it with the real faces: a revealed hand is public. */
      if (!seatOut(v, seat) && v.game !== 'mahjong') {
        var shownHand = v.game === 'doudizhu' && v.shownHands && v.shownHands[seat];
        if (shownHand) {
          var hrow = document.createElement('div');
          hrow.className = 'backs shown-hand';
          shownHand.forEach(function (id, ci) {
            var card = cardEl(id, true);
            card.style.setProperty('--i', String(ci));
            hrow.appendChild(card);
          });
          d.appendChild(hrow);
        } else {
          d.appendChild(seatCardBacks(v, seat));
        }
      }

      /* Mahjong melds are public information: show the peng / gang groups so
       * the table knows what every seat has exposed. The group is drawn with
       * real tiles, because "碰五万" in text forces a player to rebuild the
       * board in their head while a stack of tiles reads at a glance. */
      if (v.game === 'mahjong' && v.melds && v.melds[seat] && v.melds[seat].length) {
        var mrow = document.createElement('div');
        mrow.className = 'melds';
        v.melds[seat].forEach(function (m) {
          var g = document.createElement('span');
          g.className = 'meld mj-meld' + (m.type === 'gang' ? ' gang' : '');
          /* A gang shows all four tiles; a peng shows three. `count` is not in
           * the view, but the meld type fixes it: 4 for 杠, 3 for 碰. */
          var reps = (m.type === 'gang') ? 4 : 3;
          for (var mi = 0; mi < reps; mi++) {
            g.appendChild(tileEl(m.tile, 'micro'));
          }
          mrow.appendChild(g);
        });
        d.appendChild(mrow);
      }

      /* Seats are appended in clockwise order; the rails that run against the
       * flow (right, top) reverse themselves in CSS so the circle reads
       * correctly without reordering the DOM. */
      rails[seatRail(i, others.length)].appendChild(d);
    });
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
      if (v.phase === 'bidding' && v.bids) {
        /* Show what every seat has done so far: 3 分 / 不叫 / 还没轮到. */
        var said = [];
        for (var bs = 0; bs < v.bids.length; bs++) {
          var bv = v.bids[bs];
          if (bv === null || bv === undefined || bv < 0) { continue; }
          said.push(nameOf(players, bs) + ' ' + (bv === 0 ? '不叫' : bv + ' 分'));
        }
        if (said.length) { info.push(said.join('，')); }
        if (v.bidHigh) { info.push('最高 ' + v.bidHigh + ' 分'); }
      }
      /* 炸弹 and 王炸 double the whole hand, so the running count belongs next
       * to the multiplier it is inflating. The server tracks it; showing it
       * lets a player work out why the pot is suddenly worth 8x. */
      if (v.bombs > 0) { info.push('炸弹 ' + v.bombs); }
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
      /* 欢乐麻将 查花猪 / 查大叫: only the ended round has verdicts to show. */
      if (v.phase === 'over' && v.joyRules) {
        var pigs = [];
        var notReady = [];
        for (var ms = 0; ms < v.seats; ms++) {
          if (v.flowerPig && v.flowerPig[ms]) { pigs.push(nameOf(players, ms)); }
          else if (!(v.hu && v.hu[ms]) && !(v.ready && v.ready[ms])) {
            notReady.push(nameOf(players, ms));
          }
        }
        if (pigs.length) { info.push('花猪：' + pigs.join('、')); }
        if (notReady.length) { info.push('未听：' + notReady.join('、')); }
      }
    } else if (v.game === 'niuniu') {
      info.push(v.phase === 'over' ? '结束' : '下注');
      if (v.banker !== null && v.banker !== undefined) {
        info.push('庄家：' + nameOf(players, v.banker));
      }
      info.push('上限 x' + v.maxBet);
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
    return { hu: '胡', peng: '碰', gang: '杠', qianggang: '抢杠胡' }[t] || t;
  }

  function renderCenter(v, players, me) {
    var tp = $('tablePlay');
    tp.innerHTML = '';

    if (v.game === 'mahjong') {
      /* 血战到底: once a seat hus the round goes on without it, so the felt has
       * to say how many seats are still fighting -- otherwise a table with two
       * winners on it reads as a frozen game. */
      var live = 0;
      for (var ls = 0; ls < v.seats; ls++) {
        if (!(v.hu && v.hu[ls])) { live++; }
      }
      if (v.phase === 'playing' && v.seats && live < v.seats) {
        var war = document.createElement('div');
        war.className = 'table-info mj-war';
        war.textContent = '血战 · 还 ' + live + ' 家';
        tp.appendChild(war);
      }

      /* The discard pile is the table in Mahjong; keep the last dozen on the
       * felt and mark the freshest one, which is the tile the table is
       * answering right now. */
      var ds = (v.discards || []).slice(-12);
      if (ds.length) {
        var strip = document.createElement('div');
        strip.className = 'mj-discards';
        ds.forEach(function (d, di) {
          var wrap = document.createElement('div');
          wrap.className = 'pile' + (di === ds.length - 1 ? ' last' : '');
          wrap.appendChild(tileEl(d.tile, true));
          var by = document.createElement('div');
          by.className = 'who';
          by.textContent = d.from === me ? '你' : nameOf(players, d.from);
          wrap.appendChild(by);
          strip.appendChild(wrap);
        });
        tp.appendChild(strip);
      }
      if (v.pending) {
        var note = document.createElement('div');
        note.className = 'table-info';
        /* A 抢杠胡 window is opened by a 补杠, not by a discard: naming the
         * kong seat as "the one who just threw it" would be wrong. */
        note.textContent = v.pending.type === 'qianggang'
          ? nameOf(players, v.pending.from) + ' 补杠 ' + tileName(v.pending.tile) + '，等待抢杠胡'
          : '刚打出 ' + tileName(v.pending.tile) + '（' +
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

    if (v.game === 'niuniu') {
      /* Niu Niu has no cards on the felt: the table shows the dealer, the bets
       * and (once settled) every hand type with its multiplier. */
      var nn = document.createElement('div');
      nn.className = 'table-info';
      var parts = ['庄家 ' + nameOf(players, v.banker)];
      if (v.maxBet) { parts.push('下注上限 x' + v.maxBet); }
      nn.textContent = parts.join(' · ');
      tp.appendChild(nn);

      var rows = document.createElement('div');
      rows.className = 'nn-rows';
      for (var ns = 0; ns < v.seats; ns++) {
        var row = document.createElement('div');
        row.className = 'nn-row' + (ns === v.banker ? ' banker' : '');
        var who = document.createElement('span');
        who.className = 'who';
        who.textContent = (ns === me ? '你' : nameOf(players, ns)) +
                          (ns === v.banker ? '（庄）' : '');
        row.appendChild(who);
        var hand = v.hands ? v.hands[ns] : null;
        var what = document.createElement('span');
        what.className = 'what';
        if (hand) {
          /* Only the settled table sees every seat's cards. */
          what.textContent = hand.type + ' x' + hand.multiplier;
          (hand.cards || []).forEach(function (id) {
            var c = cardEl(id, true);
            c.classList.add('nn-mini');
            what.appendChild(c);
          });
        } else {
          what.textContent = v.bet && v.bet[ns] > 0 && ns !== v.banker
            ? '注 x' + v.bet[ns] : '等待';
        }
        row.appendChild(what);
        rows.appendChild(row);
      }
      tp.appendChild(rows);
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
      /* A 炸弹 or 王炸 is the loudest event in the hand, so it gets one flash
       * when it lands -- not a loop. `lastPlayKey` remembers what is already
       * on the felt, so a re-render (a countdown tick, a seat repaint) does
       * not replay it. The round number is part of the key: a new hand can
       * open with an identical 炸弹, and that one has to flash again. */
      var bomb = v.table.type === 'bomb' || v.table.type === 'rocket';
      var playKey = v.game + ':' + v.round + ':' + v.table.type + ':' + v.table.cards.join(',');
      var fresh = playKey !== S.lastPlayKey;
      S.lastPlayKey = playKey;

      var row = document.createElement('div');
      row.className = 'play-cards' + (bomb ? ' bomb' : '') + (bomb && fresh ? ' flash' : '');
      v.table.cards.forEach(function (id) { row.appendChild(cardEl(id, true)); });
      tp.appendChild(row);

      var who = document.createElement('div');
      who.className = 'table-info' + (bomb ? ' bomb-note' : '');
      var ln = players[v.lastPlayer];
      who.textContent = (ln ? ln.name : '玩家') + ' 出 ' + comboName(v.table.type) +
        (bomb ? ' ×2' : '');
      tp.appendChild(who);
    } else {
      /* The felt is empty again (a new trick), so the next bomb must flash. */
      S.lastPlayKey = '';
    }
  }

  /* 我的副露：碰 / 杠 的明牌放在手牌上方一行。The server only reports the
   * meld kind and the claimed tile, and a 碰 always exposes three tiles while
   * a 杠 exposes four, so the group is reconstructed from that alone. */
  function renderMyMelds(v, me) {
    var box = $('myMelds');
    if (!box) { return; }
    var melds = (v.game === 'mahjong' && me >= 0 && v.melds) ? v.melds[me] : null;
    if (!melds || !melds.length) {
      box.hidden = true;
      box.textContent = '';
      return;
    }
    box.textContent = '';
    melds.forEach(function (m) {
      var g = document.createElement('span');
      g.className = 'meld mj-meld' + (m.type === 'gang' ? ' gang' : '');
      var reps = (m.type === 'gang') ? 4 : 3;
      for (var i = 0; i < reps; i++) {
        g.appendChild(tileEl(m.tile, 'micro'));
      }
      box.appendChild(g);
    });
    box.hidden = false;
  }

  function renderHand(v, me, players) {
    var hbox = $('hand');
    hbox.innerHTML = '';
    var hand = v.hand || [];
    var mine = v.game === 'mahjong'
      ? hand.slice().sort(function (a, b) { return a - b; })
      : hand.slice().sort(function (a, b) { return b - a; });
    S.handSorted = mine;

    /* 定缺 marks the suit that must leave the hand first; the server refuses
     * any other discard while such a tile is still held, so the tiles of that
     * suit are dimmed to show what has to go. */
    var que = (v.game === 'mahjong' && me >= 0 && v.dingque) ? v.dingque[me] : null;

    mine.forEach(function (id, idx) {
      var el;
      if (v.game === 'mahjong') {
        el = tileEl(id, false);
        if (que !== null && que !== undefined && Math.floor(id / 9) === que) {
          el.classList.add('que');
          el.title = '定缺 ' + suitName(que) + '，先打这张';
        }
      } else {
        el = cardEl(id, false);
      }
      if ((S.selIdx || []).indexOf(idx) >= 0) { el.classList.add('sel'); }
      el.onclick = function () { toggleIndex(idx, el); };
      hbox.appendChild(el);
    });

    renderMyMelds(v, me);

    var hidden = v.game === 'zhajinhua' && !v.lookedAtHand;
    /* My own seat needs the same identity the opponents' plates carry, or a
     * landlord cannot tell at a glance whose side they are on. `seatRoles`
     * reports 队友 relative to me, which is meaningless about myself, so that
     * one entry is dropped here. */
    var status = $('myStatus');
    status.textContent = '';
    var myRoles = (me >= 0 ? seatRoles(v, me, me, false) : [])
      .filter(function (r) { return r[1] !== 'mate'; });
    myRoles.forEach(function (rv) {
      var chip = document.createElement('span');
      chip.className = 'role ' + rv[1];
      chip.textContent = rv[0];
      status.appendChild(chip);
    });
    var line = document.createElement('span');
    line.className = 'ms-text';
    line.textContent = (me >= 0 ? nameOf(players, me) : '') +
      (hidden ? ' · 牌面未看' : ' · ' + mine.length + ' 张');
    status.appendChild(line);

    /* Cards are in the DOM now; measure the row and overlap only as much as the
     * current width requires. */
    fitHand();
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
    if (v.game === 'niuniu') { renderNnActions(v, me, players); return; }
    /* 叫地主: you cannot play, pass or ask for a hint before the landlord is
     * decided, so the action bar shows the bid buttons alone. */
    if (v.game === 'doudizhu' && v.phase === 'bidding') {
      renderBidActions(v, me, players);
      return;
    }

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

  /* 抢地主: bid any value above the current high, or pass (不叫). The engine
   * caps bids at maxBid and rejects anything not above bidHigh, so those two
   * cases are disabled here rather than turned into a server error. */
  function renderBidActions(v, me, players) {
    var myBid = (v.bids || [])[me];
    if (myBid !== null && myBid !== undefined && myBid >= 0) {
      var note = document.createElement('div');
      note.className = 'bid-note';
      note.textContent = myBid === 0 ? '你已不叫，等其他人' : '你叫了 ' + myBid + ' 分，等其他人';
      $('actions').appendChild(note);
      return;
    }
    var canAct = !!v.yourTurn;
    var high = v.bidHigh || 0;
    var maxBid = v.maxBid || 3;
    if (!canAct) {
      var wait = document.createElement('div');
      wait.className = 'bid-note';
      var who = v.currentSeat;
      wait.textContent = '等待 ' + (who === null || who === undefined
        ? '其他人' : nameOf(S.room && S.room.players || [], who)) + ' 叫分';
      $('actions').appendChild(wait);
      return;
    }
    addAction('不叫', 'ghost', false, function () { sendAction('bid', { value: 0 }); });
    /* 欢乐斗地主 明牌: the reveal doubles the whole table and keeps the turn,
     * so it sits beside 不叫 rather than replacing it. The server only allows
     * it on your own 叫分 turn and once per seat; `canShow` already encodes
     * both, so this is purely a paint of the server's answer. */
    if (v.showDoubles && v.canShow) {
      addAction('明牌 x' + Math.pow(2, (v.showCount || 0) + 1), 'ghost', false, function () {
        sendAction('show');
      });
    }
    for (var value = 1; value <= maxBid; value++) {
      (function (v2) {
        addAction(v2 + ' 分', v2 === maxBid ? 'primary' : 'ghost', v2 <= high,
          function () { sendAction('bid', { value: v2 }); });
      })(value);
    }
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

  /* 暗杠 / 补杠 candidates. `mj_self_gang` only accepts a self-gang right
   * after a draw, and it wants the tile kind in `value` rather than a card
   * list, so the two cases are derived from the hand counts: four of a kind
   * is a 暗杠, a kind already 碰过 with one back in hand is a 补杠. */
  function mjGangOptions(v, me) {
    var out = [];
    if (v.game !== 'mahjong' || me < 0) { return out; }
    var counts = {};
    (v.hand || []).forEach(function (id) { counts[id] = (counts[id] || 0) + 1; });
    Object.keys(counts).forEach(function (k) {
      if (counts[k] >= 4) { out.push({ tile: +k, concealed: true }); }
    });
    var melds = (v.melds && v.melds[me]) ? v.melds[me] : [];
    melds.forEach(function (m) {
      if (m.type === 'peng' && counts[m.tile] > 0) {
        out.push({ tile: m.tile, concealed: false });
      }
    });
    return out;
  }

  function renderMahjongActions(v, me, players) {
    var canAct = !!v.yourTurn;
    if (v.phase === 'dingque') {
      /* 定缺 is asked one seat at a time; a seat that is not being asked has
       * nothing to press, so it gets the waiting caption instead of an empty
       * bar that looks broken. */
      if (!canAct) {
        addAction('等 ' + nameOf(players, v.currentSeat) + ' 定缺…', 'ghost', true,
                  function () {});
        return;
      }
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
      /* 抢杠胡: only 胡 or 过 is legal while the 补杠 hangs in the air; the
       * engine rejects 碰 / 杠 because the kong itself is what is questioned. */
      if (p.type === 'qianggang') {
        addAction('抢杠胡', 'primary', false, function () { sendAction('hu'); });
        addAction('过', 'ghost', false, function () { sendAction('pass'); });
        return;
      }
      addAction('胡', 'primary', p.type !== 'hu', function () { sendAction('hu'); });
      addAction('碰', 'primary', p.type !== 'peng', function () { sendAction('peng'); });
      addAction('杠', 'ghost', p.type !== 'gang', function () { sendAction('gang'); });
      addAction('过', 'ghost', false, function () { sendAction('pass'); });
      return;
    }

    addAction('胡', 'ghost', !canAct, function () { sendAction('hu'); });

    /* 暗杠 / 补杠 are self-gangs: they are only legal right after a draw, and
     * the engine wants the tile kind in `value`. Offering them from the hand
     * counts keeps the bar honest -- the button exists only when the tiles for
     * it are actually in hand. */
    if (canAct) {
      mjGangOptions(v, me).forEach(function (g) {
        addAction((g.concealed ? '暗杠 ' : '补杠 ') + tileName(g.tile), 'ghost', false,
                  function () { sendAction('gang', { value: g.tile }); });
      });
    }

    addAction('弃牌', 'primary', !canAct, function () {
      var ids = pickIds();
      if (ids.length !== 1) { toast('请选择一张要打出的牌'); return; }
      /* 定缺 is compulsory, and the server rejects any other discard while a
       * tile of the missing suit is still in hand. Say so here instead of
       * letting the player learn it from an error frame. */
      var que = v.dingque ? v.dingque[me] : null;
      if (que !== null && que !== undefined && Math.floor(ids[0] / 9) !== que) {
        var hasQue = (v.hand || []).some(function (id) { return Math.floor(id / 9) === que; });
        if (hasQue) { toast('定缺 ' + suitName(que) + '，先打缺门牌'); return; }
      }
      sendAction('discard', { cards: ids });
    });
  }

  function renderNnActions(v, me, players) {
    var canAct = !!v.yourTurn;
    var top = v.maxBet || 5;
    /* Niu Niu needs one decision: how many units to bet against the banker. The
     * dealer never bets, so it just sees whose turn it is. */
    if (v.banker === me) {
      addAction('你是庄家，等闲家下注', 'ghost', true, function () {});
      return;
    }
    if (v.bet && v.bet[me] > 0 && !canAct) {
      addAction('已下注 x' + v.bet[me] + '，等其他人…', 'ghost', true, function () {});
      return;
    }
    if (!canAct) {
      addAction('等 ' + nameOf(players, v.currentSeat) + ' 下注…', 'ghost', true,
                function () {});
      return;
    }
    for (var u = 1; u <= top; u++) {
      (function (units) {
        addAction('下注 x' + units, units === 1 ? 'ghost' : 'primary', false,
                  function () { sendAction('bet', { value: units }); });
      })(u);
    }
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

  /* Repaint only the .sel marker on the hand that is already in the DOM.
   * The hint walks through its suggestions by rewriting S.selIdx alone, and
   * rebuilding the whole table for that would re-measure every card and
   * throw away the opponent plates and felt for no visual change. */
  function paintSelection() {
    var hbox = $('hand');
    if (!hbox) { return; }
    var sel = S.selIdx || [];
    for (var i = 0; i < hbox.children.length; i++) {
      hbox.children[i].classList.toggle('sel', sel.indexOf(i) >= 0);
    }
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
  /* The server returns every legal play, best first. Clicking 提示 again walks
   * down that list instead of showing the same suggestion forever, so the
   * player can compare a pair with the single next to it. */
  var hintState = { key: '', list: [], at: 0 };

  function onHint(plays) {
    if (!plays.length) {
      hintState = { key: '', list: [], at: 0 };
      toast('没有能大过当前的牌');
      return;
    }
    var key = JSON.stringify(plays);
    if (key === hintState.key) {
      hintState.at = (hintState.at + 1) % plays.length;
    } else {
      hintState = { key: key, list: plays, at: 0 };
    }
    var pick = plays[hintState.at];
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
    /* The hand is already on screen and the hint only changes which cards are
     * picked, so repaint the selection in place instead of rebuilding the
     * table (which would re-measure the row and repaint every plate). */
    paintSelection();
    var label = '提示' + (plays.length > 1
      ? ' ' + (hintState.at + 1) + '/' + plays.length : '') +
      '：' + comboName(pick.type);
    if (want.length > 1) { label += '（' + want.length + ' 张）'; }
    toast(plays.length > 1 ? label + ' · 再点提示看下一个' : label);
  }

  // --------------------------------------------------------------- result ----
  /* 胡牌类型 slug -> 中文。Keys must match pb_mj_hu_name() in
   * components/partybox_core; an unknown slug falls through to the raw value
   * instead of inventing a name. */
  function huName(t) {
    return { ping: '平胡', duidui: '对对胡', qingyise: '清一色', qingdui: '清对',
             qidui: '七对', longqidui: '龙七对', jingou: '金钩钓' }[t] || t;
  }

  /* 各游戏结算原因。Every entry here is read straight off the final game view
   * the server pushed with the result frame -- nothing is inferred or faked.
   * A game that reports no such field gets an empty list, and the line stays
   * hidden rather than showing a guess. */
  function resultDetail(v, players, me) {
    if (!v) { return []; }
    var out = [];
    if (v.game === 'doudizhu') {
      if (v.landlord !== null && v.landlord !== undefined) {
        out.push('地主：' + (v.landlord === me ? '你' : nameOf(players, v.landlord)));
      }
      out.push('倍数 x' + v.multiplier);
      if (v.bombs > 0) { out.push('炸弹 ' + v.bombs); }
      if (v.shown && v.shown.some(function (s) { return s; })) {
        var who = [];
        for (var s = 0; s < v.shown.length; s++) {
          if (v.shown[s]) { who.push(s === me ? '你' : nameOf(players, s)); }
        }
        out.push('明牌：' + who.join('、'));
      }
    } else if (v.game === 'paodekuai') {
      if (v.cardsLeft && v.cardsLeft[me] !== undefined) {
        out.push('你剩 ' + v.cardsLeft[me] + ' 张');
      }
    } else if (v.game === 'zhajinhua') {
      if (v.pot) { out.push('底池 ' + v.pot); }
      if (v.lastCompare) {
        out.push(nameOf(players, v.lastCompare.winner) + ' 比赢 ' +
                 nameOf(players, v.lastCompare.loser));
      }
      if (v.handType) { out.push('你的牌型：' + v.handType); }
    } else if (v.game === 'guandan') {
      if (v.level !== undefined && v.level !== null) { out.push('打 ' + levelLabel(v.level)); }
      if (v.promoted) { out.push('升 ' + v.promoted + ' 级'); }
      if (v.matchOver) { out.push('一组已过 A'); }
      if (v.finishOrder && v.finishOrder.length) {
        out.push('出完顺序：' + v.finishOrder.map(function (s, i) {
          return (i + 1) + '. ' + (s === me ? '你' : nameOf(players, s));
        }).join(' · '));
      }
    } else if (v.game === 'mahjong') {
      (v.winners || []).forEach(function (w) {
        out.push((w.seat === me ? '你' : nameOf(players, w.seat)) + ' ' +
                 (w.zimo ? '自摸' : '胡') + ' ' + tileName(w.tile) + ' · ' +
                 huName(w.type) + ' ' + w.fan + ' 番');
      });
      if (!out.length) { out.push('牌墙 ' + v.wall); }
    } else if (v.game === 'niuniu') {
      if (v.banker !== null && v.banker !== undefined) {
        out.push('庄家：' + (v.banker === me ? '你' : nameOf(players, v.banker)));
      }
      (v.hands || []).forEach(function (h, s) {
        if (h) { out.push(nameOf(players, s) + ' ' + h.type + ' x' + h.multiplier); }
      });
    }
    return out;
  }

  function onResult(msg) {
    var list = $('resultList');
    list.innerHTML = '';
    var players = msg.players || [];
    /* A Mahjong draw (流局) settles no win, so every place arrives as 0. Do not
     * dress that up as a ranking: sort the unranked seats by seat number and
     * print the name alone instead of "0. name". */
    var ranked = players.some(function (p) { return p.place > 0; });
    var top = players.slice().sort(function (a, b) {
      return ranked ? (a.place - b.place) : (a.seat - b.seat);
    });
    var you = (S.room && S.room.you) ? S.room.you.seat : -1;
    var mine = players[you];

    top.forEach(function (p) {
      var li = document.createElement('li');
      var won = p.place === 1;
      if (won) { li.className = 'win'; }
      if (p.seat === you) { li.classList.add('me'); }

      var left = document.createElement('span');
      left.className = 'rl-name';
      /* The place is a medal for the top three, the bare number after that:
       * a long list of "4. 5. 6." reads as data, the podium as a result. */
      if (ranked) {
        var place = document.createElement('span');
        place.className = 'rl-place' + (p.place <= 3 ? ' p' + p.place : '');
        place.textContent = String(p.place);
        left.appendChild(place);
      }
      var nm = document.createElement('span');
      nm.className = 'rl-text';
      nm.textContent = p.name + (p.seat === you ? '（你）' : '');
      left.appendChild(nm);

      var d = document.createElement('span');
      d.className = 'delta ' + (p.delta >= 0 ? 'pos' : 'neg');
      d.textContent = (p.delta > 0 ? '+' : '') + p.delta + '（总分 ' + p.total + '）';
      li.appendChild(left);
      li.appendChild(d);
      list.appendChild(li);
    });

    /* 胜负态: three states, not two -- a Mahjong 流局 has no winner and calling
     * it "你输了" would be wrong. */
    var hero = $('resultHero');
    var badge = $('resultBadge');
    hero.className = 'result-hero';
    if (!ranked) {
      hero.classList.add('draw');
      badge.textContent = '流局';
      $('resultTitle').textContent = '本局流局';
    } else if (!mine) {
      hero.classList.add('draw');
      badge.textContent = '结束';
      $('resultTitle').textContent = '本局结束';
    } else if (mine.place === 1) {
      hero.classList.add('win');
      badge.textContent = '胜';
      $('resultTitle').textContent = '你赢了！';
    } else {
      hero.classList.add('lose');
      badge.textContent = '第 ' + mine.place + ' 名';
      $('resultTitle').textContent = '本局第 ' + mine.place + ' 名';
    }

    /* Only the host can open the next hand, so do not offer the button to
     * everybody else: they get a "not the host" error from the server. */
    var isHost = !!(S.room && S.room.you && S.room.you.host);
    $('btnRematch').hidden = !isHost;

    var view = S.view;
    var detail = $('resultDetail');
    var bits = resultDetail(view, players, you);
    if (bits.length) {
      detail.textContent = bits.join(' · ');
      detail.hidden = false;
    } else {
      detail.textContent = '';
      detail.hidden = true;
    }

    /* 欢乐麻将 查花猪 / 查大叫: the final game view arrived with the settle
     * frame and still holds the verdicts. Spell them out under the title, or
     * the scoreboard reads as an arbitrary set of numbers after a draw. */
    var note = $('resultNote');
    note.hidden = true;
    note.textContent = '';
    if (view && view.game === 'mahjong' && view.joyRules && view.phase === 'over') {
      var pigs = [];
      var noTing = [];
      for (var ms = 0; ms < view.seats; ms++) {
        var nm2 = players[ms] ? players[ms].name : nameOf(players, ms);
        if (view.flowerPig && view.flowerPig[ms]) { pigs.push(nm2); }
        else if (!(view.hu && view.hu[ms]) && !(view.ready && view.ready[ms])) {
          noTing.push(nm2);
        }
      }
      var notes = [];
      if (pigs.length) { notes.push('查花猪：' + pigs.join('、')); }
      if (noTing.length) { notes.push('查大叫：' + noTing.join('、') + ' 未听'); }
      if (notes.length) {
        note.textContent = notes.join(' · ');
        note.hidden = false;
      }
    }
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

    $('gameSelect').onchange = function () {
      fillSeatSelect();
      var g = gameById($('gameSelect').value);
      var badge = $('createGame');
      if (badge && g) {
        badge.textContent = g.name;
        badge.className = 'badge gold';
      }
    };

    /* Step 1 shows the same select the shelf already drives, so "下一步"
     * simply reads the current value: the two entry points converge here. */
    $('btnStepPick').onclick = function () {
      if (!pickedGame()) { toast('暂无可用的游戏'); return; }
      pickGame($('gameSelect').value);
    };
    $('btnStepBack').onclick = function () { showStep(1); };
    $('btnStepTable').onclick = function () { showStep(3); };
    $('btnStepConfirmBack').onclick = function () { showStep(2); };

    $('btnCreate').onclick = function () {
      var game = $('gameSelect').value;
      if (!game) { toast('暂无可用的游戏'); return; }
      send({
        t: 'create',
        game: game,
        seats: +$('seatSelect').value,
        stake: +$('stakeSelect').value
      });
      /* The server answers with a "room" frame or an "error"; either way the
       * form must not stay on the confirm step pretending it succeeded. */
      showStep(1);
    };

    $('btnRefreshRooms').onclick = function () { send({ t: 'rooms' }); };

    $('btnLeaveRoom').onclick = function () {
      send({ t: 'leave_room' });
      S.room = null;
      S.view = null;
      setGameTheme(null);
      setScreen('lobby');
      send({ t: 'rooms' });
    };

    $('btnCopyRoom').onclick = copyRoomCode;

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
      setGameTheme(null);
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

    /* The table is designed for landscape. Offer a one-tap rotation into
     * fullscreen, but never trap the player: the hint is dismissible and the
     * portrait layout still works. */
    $('btnRotateGo').onclick = function () {
      requestLandscape();
      S.landscapeOk = true;
      updateRotateHint();
    };
    $('btnRotateSkip').onclick = function () {
      S.landscapeOk = true;
      updateRotateHint();
    };
    window.addEventListener('orientationchange', updateRotateHint);
    window.addEventListener('resize', function () {
      updateRotateHint();
      if (S.screen === 'table') { fitHand(); }
    });
  }

  /* Ask the browser to go fullscreen and lock to landscape. Both calls need the
   * click that got us here, and both are optional: iOS Safari has no
   * screen.orientation.lock and some WebViews refuse fullscreen, so every step
   * is guarded and a refusal just leaves the player rotating by hand. */
  function requestLandscape() {
    var root = document.documentElement;
    var lock = function () {
      var so = window.screen && window.screen.orientation;
      if (!so || typeof so.lock !== 'function') { return; }
      try {
        var p = so.lock('landscape');
        if (p && typeof p.catch === 'function') { p.catch(function () {}); }
      } catch (e) { /* not supported here: manual rotation it is */ }
    };

    var fs = root.requestFullscreen || root.webkitRequestFullscreen;
    if (!fs) { lock(); return; }
    try {
      var res = fs.call(root);
      if (res && typeof res.then === 'function') { res.then(lock, lock); }
      else { lock(); }
    } catch (e) { lock(); }
  }

  function isPortrait() {
    if (window.matchMedia && window.matchMedia('(orientation: portrait)').matches) {
      return true;
    }
    return window.innerHeight > window.innerWidth;
  }

  /* The whole client is laid out for a phone held sideways, so the hint is
   * offered on every screen, not just the felt. It is dismissible and the
   * portrait layouts below still work, so nobody is ever trapped. */
  function updateRotateHint() {
    $('rotateHint').hidden = S.landscapeOk || !isPortrait();
  }

  // ------------------------------------------------------------------ boot ----
  function boot() {
    fillStakes();
    bind();
    /* The create card opens on step 1; the other two panels ship hidden in the
     * HTML, so this only has to sync the step bar. */
    showStep(1);
    $('nameInput').value = S.name;
    /* The countdown runs off the local clock: one frame per turn is not enough
     * to move a bar, so repaint it four times a second while it is visible.
     * Nothing is drawn when the banner is hidden or the tab is in the
     * background, so this costs nothing away from the table. */
    setInterval(function () {
      if (S.turnSeat >= 0 && S.screen === 'table' &&
          document.visibilityState === 'visible') {
        renderTurnBanner();
      }
    }, 250);
    /* The whole client is landscape-first, so ask for the rotation as soon as
     * the page opens -- before the player has picked a name or a room. */
    updateRotateHint();
    if (S.name) {
      // Returning player: go straight in, the token restores the seat.
      connect();
    } else {
      setScreen('login');
    }
  }

  boot();
})();
