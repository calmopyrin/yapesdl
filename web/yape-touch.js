(function () {
  "use strict";
  if (window.__yapeTouch) return;
  window.__yapeTouch = true;

  var M = (typeof Module !== "undefined") ? Module : (window.Module = {});

  var MIN_HOLD = 70;        // ms a key stays down at least, so a short tap is seen by the 50/60 Hz scan
  var LATCH_TAP = 350;      // ms; a modifier press shorter than this latches
  var DOUBLE_TAP = 450;     // ms; a second tap within this time locks the modifier
  var AUTOFIRE_MS = 80;

  var VK = { SHIFT: 160, CBM: 162, CTRL: 163, ENTER: 13, INSERT: 45,
             UP: 38, DOWN: 40, LEFT: 37, RIGHT: 39,
             PAD0: 96, PAD2: 98, PAD4: 100, PAD6: 102, PAD8: 104 };

  // Windows virtual-key -> [KeyboardEvent.code, KeyboardEvent.key]
  var vkInfo = {
    8: ["Backspace", "Backspace"], 9: ["Tab", "Tab"], 13: ["Enter", "Enter"],
    16: ["ShiftLeft", "Shift"], 17: ["ControlLeft", "Control"], 19: ["Pause", "Pause"], 27: ["Escape", "Escape"],
    32: ["Space", " "], 33: ["PageUp", "PageUp"], 35: ["End", "End"], 36: ["Home", "Home"],
    37: ["ArrowLeft", "ArrowLeft"], 38: ["ArrowUp", "ArrowUp"], 39: ["ArrowRight", "ArrowRight"],
    40: ["ArrowDown", "ArrowDown"], 45: ["Insert", "Insert"], 46: ["Delete", "Delete"],
    96: ["Numpad0", "0"], 98: ["Numpad2", "2"], 100: ["Numpad4", "4"], 102: ["Numpad6", "6"], 104: ["Numpad8", "8"],
    160: ["ShiftLeft", "Shift"], 161: ["ShiftRight", "Shift"], 162: ["ControlLeft", "Control"],
    163: ["ControlRight", "Control"], 164: ["AltLeft", "Alt"], 165: ["AltRight", "Alt"],
    186: ["Semicolon", ";"], 187: ["Equal", "="], 188: ["Comma", ","], 189: ["Minus", "-"],
    190: ["Period", "."], 191: ["Slash", "/"], 192: ["Backquote", "`"], 219: ["BracketLeft", "["],
    220: ["Backslash", "\\"], 221: ["BracketRight", "]"], 222: ["Quote", "'"]
  };
  var n;
  for (n = 0; n <= 9; n++) vkInfo[48 + n] = ["Digit" + n, String(n)];
  for (n = 0; n < 26; n++) vkInfo[65 + n] = ["Key" + String.fromCharCode(65 + n), String.fromCharCode(97 + n)];
  for (n = 1; n <= 12; n++) vkInfo[111 + n] = ["F" + n, "F" + n];

  var shiftedChars = { "1": "!", "2": "@", "3": "#", "4": "$", "5": "%", "6": "^", "7": "&", "8": "*", "9": "(", "0": ")",
    "-": "_", "=": "+", "[": "{", "]": "}", "\\": "|", ";": ":", "'": '"', ",": "<", ".": ">", "/": "?", "`": "~" };

  function store(key, def) {
    try { var v = localStorage.getItem("yape." + key); return v === null ? def : JSON.parse(v); } catch (_) { return def; }
  }
  function save(key, val) {
    try { localStorage.setItem("yape." + key, JSON.stringify(val)); } catch (_) {}
  }

  // ---------------------------------------------------------------- menu state
  var menuActive = false;
  var menuListeners = [];
  function setMenu(on) {
    on = !!on;
    if (on === menuActive) return;
    menuActive = on;
    menuListeners.forEach(function (f) { f(on); });
  }
  // Called from the emulator whenever the main loop switches between emulation and menu.
  M.onMenuChange = setMenu;

  // ---------------------------------------------------------------- key injection
  var canvas, toastEl;
  var held = new Map();      // vk -> press count
  var downAt = new Map();    // vk -> time of the keydown that SDL has seen
  var pendingUp = new Map(); // vk -> timer of a delayed keyup

  function modDown(vks) {
    for (var i = 0; i < vks.length; i++) if (held.has(vks[i]) || pendingUp.has(vks[i])) return true;
    return false;
  }
  function payload(vk) {
    var info = vkInfo[vk];
    var key = info[1];
    var shift = modDown([16, 160, 161]);
    if (shift && key.length === 1) key = /[a-z]/i.test(key) ? key.toUpperCase() : (shiftedChars[key] || key);
    return { key: key, code: info[0], shiftKey: shift, ctrlKey: modDown([17, 162, 163]), altKey: modDown([18, 164, 165]), metaKey: false };
  }
  function dispatchKey(type, vk) {
    if (!canvas || !vkInfo[vk]) return;
    var init = payload(vk);
    init.bubbles = true; init.cancelable = true; init.composed = true; init.repeat = false;
    var ev = new KeyboardEvent(type, init);
    try {
      Object.defineProperty(ev, "keyCode", { get: function () { return vk; } });
      Object.defineProperty(ev, "which", { get: function () { return vk; } });
    } catch (_) {}
    canvas.dispatchEvent(ev);
  }
  function press(vk) {
    if (!vkInfo[vk]) return;
    var c = held.get(vk) || 0;
    held.set(vk, c + 1);
    var pend = pendingUp.get(vk);
    if (pend !== undefined) {
      clearTimeout(pend);
      pendingUp.delete(vk);
      downAt.set(vk, performance.now());
    } else if (!c) {
      downAt.set(vk, performance.now());
      dispatchKey("keydown", vk);
    }
  }
  function finishUp(vk) {
    pendingUp.delete(vk);
    if (held.has(vk)) return;
    downAt.delete(vk);
    dispatchKey("keyup", vk);
  }
  function release(vk) {
    var c = held.get(vk) || 0;
    if (!c) return;
    if (c > 1) { held.set(vk, c - 1); return; }
    held.delete(vk);
    var wait = MIN_HOLD - (performance.now() - (downAt.get(vk) || 0));
    if (wait <= 0) finishUp(vk);
    else pendingUp.set(vk, setTimeout(function () { finishUp(vk); }, wait));
  }
  function pulse(vk) {
    dispatchKey("keyup", vk);
    dispatchKey("keydown", vk);
  }
  function tapKey(vk) {
    press(vk);
    setTimeout(function () { release(vk); }, MIN_HOLD);
  }
  var sticky = new Map(); // vk -> { state: off|holding|latch|lock, t, tapAt, used }
  function stickyOf(vk) {
    var s = sticky.get(vk);
    if (!s) { s = { state: "off", t: 0, tapAt: 0, used: false }; sticky.set(vk, s); }
    return s;
  }
  function paintSticky(vk) {
    var s = stickyOf(vk);
    document.querySelectorAll('.vkey.modifier[data-vk="' + vk + '"]').forEach(function (el) {
      el.classList.toggle("latched", s.state === "latch");
      el.classList.toggle("locked", s.state === "lock");
      el.classList.toggle("is-down", s.state === "holding");
    });
  }
  function clearLatched() {
    sticky.forEach(function (s, vk) {
      if (s.state === "latch") { s.state = "off"; release(vk); paintSticky(vk); }
    });
  }
  function releaseAll() {
    pendingUp.forEach(function (t) { clearTimeout(t); });
    var all = new Set();
    held.forEach(function (_, vk) { all.add(vk); });
    pendingUp.forEach(function (_, vk) { all.add(vk); });
    held.clear(); pendingUp.clear(); downAt.clear();
    all.forEach(function (vk) { dispatchKey("keyup", vk); });
    sticky.forEach(function (s, vk) { s.state = "off"; paintSticky(vk); });
    pointerSets.clear();
    stopAllRepeats();
    stickReset();
    fireReset();
    document.querySelectorAll(".is-down").forEach(function (el) { el.classList.remove("is-down"); });
  }

  // ---------------------------------------------------------------- feedback
  var toastTimer = 0;
  function toast(text) {
    if (!toastEl) return;
    toastEl.textContent = text;
    toastEl.classList.add("show");
    clearTimeout(toastTimer);
    toastTimer = setTimeout(function () { toastEl.classList.remove("show"); }, 1400);
  }
  function buzz() { try { if (navigator.vibrate) navigator.vibrate(8); } catch (_) {} }

  var unlockEvents = ["pointerdown", "keydown", "touchend"];
  var unlockArmed = false;
  function armUnlock() {
    if (unlockArmed) return;
    unlockArmed = true;
    unlockEvents.forEach(function (t) { window.addEventListener(t, unlockAudio, { capture: true, passive: true }); });
  }
  function disarmUnlock() {
    if (!unlockArmed) return;
    unlockArmed = false;
    unlockEvents.forEach(function (t) { window.removeEventListener(t, unlockAudio, true); });
  }
  // Resumes the audio context on a user gesture; once it runs, the global listeners are removed.
  function unlockAudio() {
    try {
      var s = M.SDL2;
      if (!s || !s.audioContext) return;
      if (s.audioContext.state === "running") { disarmUnlock(); return; }
      s.audioContext.resume().then(function () {
        if (s.audioContext.state === "running") disarmUnlock();
      });
    } catch (_) {}
  }

  // ---------------------------------------------------------------- pointer-held keys
  var pointerSets = new Map(); // pointerId -> Set of {el, vk}

  function bindHold(el, vk, opts) {
    opts = opts || {};
    el.addEventListener("pointerdown", function (e) {
      e.preventDefault();
      unlockAudio();
      try { el.setPointerCapture(e.pointerId); } catch (_) {}
      var set = pointerSets.get(e.pointerId);
      if (!set) { set = new Set(); pointerSets.set(e.pointerId, set); }
      var token = el.__token || (el.__token = {});
      if (set.has(token)) return;
      set.add(token);
      sticky.forEach(function (s) { if (s.state === "holding") s.used = true; });
      press(vk);
      el.classList.add("is-down");
      buzz();
    });
    function end(e) {
      var set = pointerSets.get(e.pointerId);
      var token = el.__token;
      if (!set || !token || !set.has(token)) return;
      set.delete(token);
      if (!set.size) pointerSets.delete(e.pointerId);
      release(vk);
      var still = false;
      pointerSets.forEach(function (s) { if (s.has(token)) still = true; });
      if (!still) el.classList.remove("is-down");
      if (!opts.isModifier) setTimeout(clearLatched, MIN_HOLD + 30);
    }
    el.addEventListener("pointerup", end);
    el.addEventListener("pointercancel", end);
    el.addEventListener("lostpointercapture", end);
    el.addEventListener("contextmenu", function (e) { e.preventDefault(); });
  }

  function bindModifier(el, vk) {
    var owners = new Map(); // pointerId -> true when this press owns the key
    el.addEventListener("pointerdown", function (e) {
      e.preventDefault();
      unlockAudio();
      try { el.setPointerCapture(e.pointerId); } catch (_) {}
      var s = stickyOf(vk), now = performance.now();
      buzz();
      if (s.state === "off") {
        press(vk);
        s.state = "holding"; s.t = now; s.used = false;
        owners.set(e.pointerId, true);
      } else if (s.state === "latch") {
        if (now - s.tapAt < DOUBLE_TAP) s.state = "lock";
        else { s.state = "off"; release(vk); }
      } else if (s.state === "lock") {
        s.state = "off"; release(vk);
      }
      paintSticky(vk);
    });
    function end(e) {
      if (!owners.get(e.pointerId)) return;
      owners.delete(e.pointerId);
      var s = stickyOf(vk), now = performance.now();
      if (s.state !== "holding") return;
      if (!s.used && now - s.t < LATCH_TAP) { s.state = "latch"; s.tapAt = now; }
      else { s.state = "off"; release(vk); }
      paintSticky(vk);
    }
    el.addEventListener("pointerup", end);
    el.addEventListener("pointercancel", end);
    el.addEventListener("lostpointercapture", end);
    el.addEventListener("contextmenu", function (e) { e.preventDefault(); });
  }

  // ---------------------------------------------------------------- keyboard layout
  // Each entry: [label, shifted legend, virtual key, width in columns, class].
  // Virtual keys are the PC keys at the positions the emulator's Plus/4 matrix reads.
  var rows = [
    [["ESC", "", 192],
     ["1", "!", 49], ["2", '"', 50], ["3", "#", 51], ["4", "$", 52], ["5", "%", 53],
     ["6", "&", 54], ["7", "'", 55], ["8", "(", 56], ["9", ")", 57], ["0", "", 48],
     ["+", "", 189], ["-", "", 187], ["=", "", 221],
     ["HOME", "CLR", 36], ["DEL", "INS", 8, 2], ["F1", "F4", 112]],
    [["CTRL", "", 163, 2],
     ["Q", "", 81], ["W", "", 87], ["E", "", 69], ["R", "", 82], ["T", "", 84],
     ["Y", "", 89], ["U", "", 85], ["I", "", 73], ["O", "", 79], ["P", "", 80],
     ["@", "", 219], ["£", "", 35], ["*", "", 220], ["CTRL", "", 163],
     ["↑", "", 38], ["F2", "F5", 113]],
    [["RUN/STOP", "", 9],
     ["A", "", 65], ["S", "", 83], ["D", "", 68], ["F", "", 70], ["G", "", 71],
     ["H", "", 72], ["J", "", 74], ["K", "", 75], ["L", "", 76],
     [":", "[", 186], [";", "]", 222],
     ["RETURN", "", 13, 3],
     ["←", "", 37], ["→", "", 39], ["F3", "F6", 114]],
    [["C=", "", 162], ["SHIFT", "", 160],
     ["Z", "", 90], ["X", "", 88], ["C", "", 67], ["V", "", 86], ["B", "", 66],
     ["N", "", 78], ["M", "", 77], [",", "<", 188], [".", ">", 190], ["/", "?", 191],
     ["SHIFT", "", 160, 2], ["", "", null, 2], ["↓", "", 40], ["HELP", "F7", 115]],
    [["SPACE", "", 32, 10, "space"]]
  ];

  function makeKey(def) {
    var label = def[0], alt = def[1], vk = def[2], span = def[3] || 1, cls = def[4];
    var el = document.createElement("button");
    el.type = "button";
    el.className = "vkey";
    el.tabIndex = -1;
    if (span === 2) el.classList.add("w2");
    if (span === 3) el.classList.add("w3");
    if (cls) el.classList.add(cls);
    var isMod = (label === "SHIFT" || label === "C=" || label === "CTRL");
    if (isMod) el.classList.add("modifier");
    if (vk === null) { el.classList.add("blank"); return el; }
    el.dataset.vk = String(vk);
    var main = document.createElement("span");
    main.textContent = label;
    el.appendChild(main);
    if (alt) {
      var sub = document.createElement("small");
      sub.className = "sub";
      sub.textContent = alt;
      el.appendChild(sub);
    }
    el.setAttribute("aria-label", label + (alt ? " / " + alt : ""));
    if (isMod) bindModifier(el, vk); else bindHold(el, vk);
    return el;
  }

  // ---------------------------------------------------------------- joystick
  var stickEl, fireEl;
  var arrowKeys = { up: VK.UP, down: VK.DOWN, left: VK.LEFT, right: VK.RIGHT };
  var padKeys = { up: VK.PAD8, down: VK.PAD2, left: VK.PAD4, right: VK.PAD6 };
  var dirKeys = { up: 0, down: 0, left: 0, right: 0 };   // key currently held for each direction
  // Arrows are cursor keys to the emulated machine. Mapped to a joystick port the stick sends
  // numpad keys, which only the joystick reads; in the menu or with no mapping it sends arrows.
  function wantArrows() { return menuActive || joyMode === 0; }
  var dirs = { up: false, down: false, left: false, right: false };
  var stickPointer = null;
  var repeats = new Map();

  function stopRepeat(vk) {
    var r = repeats.get(vk);
    if (!r) return;
    clearTimeout(r.t1); clearInterval(r.t2);
    repeats.delete(vk);
  }
  function stopAllRepeats() {
    Array.from(repeats.keys()).forEach(stopRepeat);
  }
  // In the menu a held direction repeats like a physical key would.
  function startRepeat(vk) {
    stopRepeat(vk);
    var r = {};
    r.t1 = setTimeout(function () {
      r.t2 = setInterval(function () {
        if (!menuActive || !dirs[nameOfDir(vk)]) { stopRepeat(vk); return; }
        pulse(vk);
      }, 100);
    }, 380);
    repeats.set(vk, r);
  }
  function nameOfDir(vk) {
    for (var k in arrowKeys) if (arrowKeys[k] === vk) return k;
    return "";
  }
  function setDirs(next) {
    for (var k in arrowKeys) {
      if (next[k] === dirs[k]) continue;
      dirs[k] = next[k];
      if (next[k]) {
        dirKeys[k] = wantArrows() ? arrowKeys[k] : padKeys[k];
        press(dirKeys[k]);
        if (menuActive) startRepeat(dirKeys[k]);
      } else {
        release(dirKeys[k]); stopRepeat(dirKeys[k]);
      }
    }
  }
  var cellNames = [["up", "left"], ["up"], ["up", "right"], ["left"], [], ["right"], ["down", "left"], ["down"], ["down", "right"]];
  function dpadUpdate(e) {
    var r = stickEl.getBoundingClientRect();
    var fx = (e.clientX - r.left) / r.width, fy = (e.clientY - r.top) / r.height;
    var next = { up: false, down: false, left: false, right: false };
    // Cells are the thirds of the pad; the finger may slide over them and past the edge.
    var cx = fx < 0.3333 ? 0 : (fx > 0.6667 ? 2 : 1);
    var cy = fy < 0.3333 ? 0 : (fy > 0.6667 ? 2 : 1);
    var cell = cy * 3 + cx;
    cellNames[cell].forEach(function (d) { next[d] = true; });
    var cells = stickEl.children;
    for (var i = 0; i < cells.length; i++) cells[i].classList.toggle("on", i === cell && cell !== 4);
    setDirs(next);
  }
  function stickReset() {
    stickPointer = null;
    if (stickEl) Array.prototype.forEach.call(stickEl.children, function (c) { c.classList.remove("on"); });
    setDirs({ up: false, down: false, left: false, right: false });
  }
  function initStick() {
    stickEl.addEventListener("pointerdown", function (e) {
      if (stickPointer !== null) return;
      e.preventDefault();
      unlockAudio();
      try { stickEl.setPointerCapture(e.pointerId); } catch (_) {}
      stickPointer = e.pointerId;
      buzz();
      dpadUpdate(e);
    });
    stickEl.addEventListener("pointermove", function (e) {
      if (e.pointerId !== stickPointer) return;
      e.preventDefault();
      dpadUpdate(e);
    });
    function end(e) { if (e.pointerId === stickPointer) stickReset(); }
    stickEl.addEventListener("pointerup", end);
    stickEl.addEventListener("pointercancel", end);
    stickEl.addEventListener("lostpointercapture", end);
    stickEl.addEventListener("contextmenu", function (e) { e.preventDefault(); });
  }

  var joyMode = 3, fireKey = VK.PAD0;
  var firePointer = null, autofire = false, autoTimer = 0, autoOn = false;
  function fireDown() {
    if (menuActive) { tapKey(VK.INSERT); return; }
    fireKey = VK.PAD0;
    press(fireKey);
    if (autofire) {
      autoOn = true;
      autoTimer = setInterval(function () {
        if (autoOn) { release(fireKey); autoOn = false; } else { press(fireKey); autoOn = true; }
      }, AUTOFIRE_MS);
    }
  }
  function fireUp(wasMenu) {
    if (wasMenu) return;
    if (autoTimer) {
      clearInterval(autoTimer); autoTimer = 0;
      if (autoOn) release(fireKey);
      autoOn = false;
    } else release(fireKey);
  }
  var fireWasMenu = false;
  function fireReset() {
    if (firePointer === null) return;
    fireUp(fireWasMenu);
    firePointer = null;
    if (fireEl) fireEl.classList.remove("is-down");
  }
  function initFire() {
    fireEl.addEventListener("pointerdown", function (e) {
      if (firePointer !== null) return;
      e.preventDefault();
      unlockAudio();
      try { fireEl.setPointerCapture(e.pointerId); } catch (_) {}
      firePointer = e.pointerId;
      fireWasMenu = menuActive;
      fireEl.classList.add("is-down");
      buzz();
      fireDown();
    });
    function end(e) {
      if (e.pointerId !== firePointer) return;
      fireReset();
    }
    fireEl.addEventListener("pointerup", end);
    fireEl.addEventListener("pointercancel", end);
    fireEl.addEventListener("lostpointercapture", end);
    fireEl.addEventListener("contextmenu", function (e) { e.preventDefault(); });
    autofire = !!store("auto", false);
  }

  // ---------------------------------------------------------------- toolbar
  function fsElement() { return document.fullscreenElement || document.webkitFullscreenElement || null; }
  function toggleFullscreen() {
    var app = document.getElementById("app");
    if (app.classList.contains("pseudo-fs")) { app.classList.remove("pseudo-fs"); return; }
    if (fsElement()) {
      (document.exitFullscreen || document.webkitExitFullscreen).call(document);
      return;
    }
    var req = app.requestFullscreen || app.webkitRequestFullscreen;
    if (!req) { app.classList.add("pseudo-fs"); return; }
    try {
      var p = req.call(app);
      if (p && p.catch) p.catch(function () { app.classList.add("pseudo-fs"); });
    } catch (_) { app.classList.add("pseudo-fs"); }
  }

  // Must match enum UserCommand in interface.h.
  var CMD = { HARD_RESET: 1, MENU: 2, PAUSE: 3, SWAP_JOY: 4 };
  function command(cmd) {
    unlockAudio();
    if (typeof M._yapeUserCommand === "function") M._yapeUserCommand(cmd);
  }

  function bindToolbar() {
    // Clears RAM, resets the memory banks and reloads the ROMs of the current machine.
    document.getElementById("btn-reset").addEventListener("click", function () {
      toast("Hard reset");
      command(CMD.HARD_RESET);
    });

    document.getElementById("btn-menu").addEventListener("click", function () { command(CMD.MENU); });
    document.getElementById("btn-pause").addEventListener("click", function () { command(CMD.PAUSE); });
    document.getElementById("btn-fs").addEventListener("click", toggleFullscreen);

    var joyBtn = document.getElementById("btn-joy");
    var joyNames = ["None", "Port 1", "Port 2", "Both"];
    // The emulator cycles none -> port 1 -> port 2 -> both and reports the result.
    M.onJoyChange = function (mode) {
      joyMode = mode & 3;
      var name = joyNames[mode & 3];
      joyBtn.textContent = "Joy: " + name;
      joyBtn.setAttribute("aria-pressed", String((mode & 3) !== 0));
      joyBtn.title = "Joystick mapping: " + name + (mode & 3 ? "" : " (stick acts as cursor keys)") + ". Tap to change (Alt+I).";
      if (joyShown) toast("Joystick: " + name + ((mode & 3) ? "" : " (cursor keys)"));
      joyShown = true;
    };
    var joyShown = false;
    joyBtn.addEventListener("click", function () { command(CMD.SWAP_JOY); });

    var autoBtn = document.getElementById("btn-auto");
    autoBtn.setAttribute("aria-pressed", String(autofire));
    autoBtn.addEventListener("click", function () {
      autofire = !autofire; save("auto", autofire);
      autoBtn.setAttribute("aria-pressed", String(autofire));
      toast(autofire ? "Autofire on" : "Autofire off");
    });

    var stage = document.getElementById("stage");
    var swapped = !!store("swap", false);
    stage.classList.toggle("swapped", swapped);
    document.getElementById("btn-swap").addEventListener("click", function () {
      swapped = !swapped; save("swap", swapped);
      stage.classList.toggle("swapped", swapped);
    });
  }

  // ---------------------------------------------------------------- layout helpers
  function syncAspect() {
    if (!canvas || !canvas.width || !canvas.height) return;
    var r = canvas.width / canvas.height;
    if (r > 1.2 && r < 1.9) document.documentElement.style.setProperty("--arn", r.toFixed(4));
  }

  var blocked = { Tab: 1, ArrowUp: 1, ArrowDown: 1, ArrowLeft: 1, ArrowRight: 1, Space: 1, PageUp: 1, PageDown: 1,
    Home: 1, End: 1, Backspace: 1, Insert: 1, Delete: 1, F1: 1, F2: 1, F3: 1, F4: 1, F6: 1, F7: 1, F8: 1, F9: 1, F10: 1, Pause: 1 };
  function keepBrowserOut(e) {
    var t = e.target;
    if (t && (t.tagName === "TEXTAREA" || t.tagName === "INPUT" || t.tagName === "SELECT")) return;
    if (e.ctrlKey || e.metaKey) return;
    if (blocked[e.code]) e.preventDefault();
  }
  window.KeyCheck = keepBrowserOut;

  // ---------------------------------------------------------------- start
  function init() {
    // only the shell page has the controls; on any other page leave everything to SDL
    if (!document.getElementById("virtual-keyboard") || !document.getElementById("dpad")) return;
    // ?bare turns off every page behaviour except the browser-key blocker, for A/B tests.
    if (/[?&]bare\b/.test(location.search)) {
      document.addEventListener("keydown", keepBrowserOut);
      return;
    }
    canvas = document.getElementById("canvas");
    toastEl = document.getElementById("toast");
    stickEl = document.getElementById("dpad");
    fireEl = document.getElementById("fire");

    var kb = document.getElementById("virtual-keyboard");
    rows.forEach(function (row) {
      var line = document.createElement("div");
      line.className = "key-row";
      row.forEach(function (def) { line.appendChild(makeKey(def)); });
      kb.appendChild(line);
    });

    initStick();
    initFire();
    bindToolbar();

    var panel = document.getElementById("keyboard-panel");
    var toggle = document.getElementById("keyboard-toggle");
    function showKeyboard(open) {
      panel.hidden = !open;
      toggle.setAttribute("aria-expanded", String(open));
      toggle.querySelector(".toggle-symbol").textContent = open ? "－" : "＋";
      save("kbd", open);
    }
    showKeyboard(!!store("kbd", false));
    toggle.addEventListener("click", function () { showKeyboard(panel.hidden); });

    document.addEventListener("keydown", keepBrowserOut);
    armUnlock();
    window.addEventListener("blur", releaseAll);
    window.addEventListener("pagehide", releaseAll);
    document.addEventListener("visibilitychange", function () { if (document.hidden) releaseAll(); });
    window.addEventListener("contextmenu", function (e) { e.preventDefault(); });
    document.addEventListener("fullscreenchange", syncAspect);
    window.addEventListener("resize", syncAspect);
    setInterval(syncAspect, 1000);
    syncAspect();

    menuListeners.push(function (on) { stopAllRepeats(); toast(on ? "Menu" : "Running"); });
  }

  if (document.readyState === "loading") document.addEventListener("DOMContentLoaded", init);
  else init();
})();
