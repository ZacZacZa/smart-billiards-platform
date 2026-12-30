/* Smart Billiards — app logic (vanilla JS, single-page tabs) */
"use strict";

const App = {
  api: null,
  tab: "live",
  telemetry: null,
  timers: [],
  historySel: null,        // {game, states, idx}
  placeTarget: null,       // url of ghost state
  demoTicker: null,
};

/* ── helpers ─────────────────────────────────────────────── */
const $ = (sel) => document.querySelector(sel);
const el = (html) => { const d = document.createElement("div"); d.innerHTML = html.trim(); return d.firstChild; };
const fmtTime = (s) => `${String(Math.floor(s / 60)).padStart(2, "0")}:${String(s % 60).padStart(2, "0")}`;
const fmtDate = (epoch) => epoch ? new Date(epoch * 1000).toLocaleString() : "—";

function clearTimers() {
  App.timers.forEach(clearInterval);
  App.timers = [];
}

function every(ms, fn) {
  fn();
  App.timers.push(setInterval(fn, ms));
}

/* ── status / badges ─────────────────────────────────────── */
function renderModeBadge() {
  const b = $("#mode-badge");
  if (!App.api) return;
  b.textContent = App.api.mode === "hardware" ? "Camera Box" : "Demo";
  b.className = `badge ${App.api.mode === "hardware" ? "hw" : "demo"}`;
}

function renderMountWarning(t) {
  $("#mount-warning").classList.toggle("hidden", !t || t.mount_ok !== false);
}

const FSM_LABEL = {
  IDLE: "No active game",
  OBSTRUCTED: "Table blocked: step back",
  MOVING: "Balls moving…",
  SETTLING: "Settling…",
  SETTLED: "State captured",
};

/* ── LIVE tab ────────────────────────────────────────────── */
function renderLive() {
  const v = $("#view");
  v.innerHTML = `
    <div class="stream-wrap">
      <img class="live" id="live-img" alt="live table view">
    </div>
    <div><span class="status-chip" id="fsm-chip">…</span></div>
    <div class="telemetry-strip" id="tele-strip"></div>`;

  const img = $("#live-img");
  if (App.api.streamUrl()) {
    img.src = `${App.api.streamUrl()}?t=${Date.now()}`; // bust any cached stream
  } else {
    const tick = () => { img.src = App.api.demoFrame(); };
    tick();
    App.timers.push(setInterval(tick, 500));
  }

  every(1500, async () => {
    const t = await App.api.telemetry();
    App.telemetry = t;
    renderMountWarning(t);
    const chip = $("#fsm-chip");
    if (!chip) return;
    chip.textContent = FSM_LABEL[t.fsm] || t.fsm;
    chip.className = `status-chip status-${t.fsm}`;
    $("#tele-strip").innerHTML = `
      <span>States: <b>${t.states_captured}</b></span>
      <span>ToF: <b>${t.tof.dist_mm} mm</b></span>
      <span>Tilt: <b>${t.imu.pitch_deg}° / ${t.imu.roll_deg}°</b></span>
      <span>Battery: <b>${t.battery.pct}%</b></span>`;
  });
}

/* ── HISTORY tab ─────────────────────────────────────────── */
async function renderHistory() {
  const v = $("#view");
  v.innerHTML = `<div class="empty-msg">Loading…</div>`;
  const { games } = await App.api.history();
  if (!games.length) {
    v.innerHTML = `<div class="empty-msg">No games yet.<br>Start one from the Game tab.</div>`;
    return;
  }
  v.innerHTML = "";
  for (const g of games.slice().reverse()) {
    const row = el(`<div class="game-row">
      <b>${g.id}</b> ${g.active ? '<span class="active-tag">• live</span>' : ""}
      <div class="sub">${g.states} captured states</div>
    </div>`);
    row.onclick = () => renderGameStates(g.id);
    v.appendChild(row);
  }
}

async function renderGameStates(gameId) {
  const v = $("#view");
  v.innerHTML = `<div class="empty-msg">Loading…</div>`;
  const data = await App.api.history(gameId);
  v.innerHTML = `<span class="back-link" id="back">← All games</span>
    <h3 style="margin-bottom:10px">${gameId}</h3>`;
  $("#back").onclick = renderHistory;
  if (!data.states.length) {
    v.appendChild(el(`<div class="empty-msg">No states captured in this game yet.</div>`));
    return;
  }
  const grid = el(`<div class="states-grid"></div>`);
  data.states.forEach((s, i) => {
    const img = el(`<img loading="lazy" src="${s.url}" alt="${s.file}">`);
    img.onclick = () => renderStateViewer(data, i);
    grid.appendChild(img);
  });
  v.appendChild(grid);
}

function renderStateViewer(gameData, idx) {
  const v = $("#view");
  const s = gameData.states[idx];
  v.innerHTML = "";
  const wrap = el(`<div class="viewer">
    <span class="back-link" id="back">← ${gameData.game}</span>
    <img src="${s.url}" alt="${s.file}">
    <div class="viewer-nav">
      <button class="btn" id="prev" ${idx === 0 ? "disabled" : ""}>← Prev</button>
      <span>${idx + 1} / ${gameData.states.length}</span>
      <button class="btn" id="next" ${idx === gameData.states.length - 1 ? "disabled" : ""}>Next →</button>
    </div>
    <div class="game-actions">
      <button class="btn primary" id="place-this">Place this layout</button>
    </div>
    <div class="note">Shot ${s.file} · ${fmtDate(s.epoch)}</div>
  </div>`);
  v.appendChild(wrap);
  $("#back").onclick = () => renderGameStates(gameData.game);
  $("#prev").onclick = () => renderStateViewer(gameData, idx - 1);
  $("#next").onclick = () => renderStateViewer(gameData, idx + 1);
  $("#place-this").onclick = async () => {
    App.placeTarget = s.url;
    await App.api.setPlaceTarget(s.url);
    switchTab("place");
  };
}

/* ── PLACE tab ───────────────────────────────────────────── */
function renderPlace() {
  const v = $("#view");
  if (!App.placeTarget) {
    v.innerHTML = `<div class="empty-msg">No layout selected.<br>
      Pick one from History → a state → “Place this layout”.</div>`;
    return;
  }
  v.innerHTML = `
    <div class="stream-wrap">
      <img class="live" id="live-img" alt="live table view">
      <img class="ghost" id="ghost-img" src="${App.placeTarget}" alt="target layout">
    </div>
    <div class="slider-row">
      <span>Ghost</span>
      <input type="range" id="ghost-opacity" min="0" max="100" value="45">
      <span id="ghost-val">45%</span>
    </div>
    <div class="place-status searching" id="place-status">Align balls with the ghost image…</div>
    <div class="game-actions">
      <button class="btn danger" id="cancel-place">Cancel Place mode</button>
    </div>`;

  const img = $("#live-img");
  if (App.api.streamUrl()) {
    img.src = `${App.api.streamUrl()}?t=${Date.now()}`;
  } else {
    const tick = () => { img.src = App.api.demoFrame(); };
    tick();
    App.timers.push(setInterval(tick, 500));
  }

  const slider = $("#ghost-opacity");
  slider.oninput = () => {
    $("#ghost-img").style.opacity = slider.value / 100;
    $("#ghost-val").textContent = `${slider.value}%`;
  };
  slider.oninput();

  $("#cancel-place").onclick = async () => {
    App.placeTarget = null;
    await App.api.clearPlace();
    renderPlace();
  };

  every(1500, async () => {
    const t = await App.api.telemetry();
    renderMountWarning(t);
    const p = t.place || {};
    const status = $("#place-status");
    if (!status) return;
    if (App.api.mode === "demo") {
      status.textContent = "Demo mode: box lock-in unavailable";
      status.className = "place-status searching";
    } else if (p.locked) {
      status.textContent = "✔ Locked in! Layout matches.";
      status.className = "place-status locked";
    } else {
      const pct = Math.max(0, Math.round((1 - (p.diff ?? 1)) * 100));
      status.textContent = `Aligning… ${pct}% match`;
      status.className = "place-status searching";
    }
  });
}

/* ── GAME tab ────────────────────────────────────────────── */
async function renderGame() {
  const v = $("#view");
  v.innerHTML = `<div class="empty-msg">Loading…</div>`;
  const t = await App.api.telemetry();
  const g = t.game;
  v.innerHTML = `
    <div class="game-timer" id="timer">${g ? fmtTime(g.elapsed_s) : "--:--"}</div>
    <div class="score-row">
      ${["p1", "p2"].map((p, i) => `
      <div class="score-box">
        <div class="name">Player ${i + 1}</div>
        <div class="val" id="score-${p}">${g ? g[p] : 0}</div>
        <div class="score-btns">
          <button class="btn" data-p="${p}" data-d="-1">−</button>
          <button class="btn" data-p="${p}" data-d="1">+</button>
        </div>
      </div>`).join("")}
    </div>
    <div class="game-actions">
      ${g
        ? `<button class="btn danger" id="end-game">End game</button>`
        : `<button class="btn primary" id="start-game">Start game</button>`}
    </div>
    <div class="note">Starting a game resets the state counter and begins
    auto-capture: the box saves the table layout every time the balls settle
    with nobody over the table.</div>`;

  let p1 = g ? g.p1 : 0, p2 = g ? g.p2 : 0;
  v.querySelectorAll(".score-btns .btn").forEach((b) => {
    b.onclick = async () => {
      if (b.dataset.p === "p1") p1 = Math.max(0, p1 + +b.dataset.d);
      else p2 = Math.max(0, p2 + +b.dataset.d);
      $(`#score-${b.dataset.p}`).textContent = b.dataset.p === "p1" ? p1 : p2;
      await App.api.setScore(p1, p2);
    };
  });

  const start = $("#start-game"), end = $("#end-game");
  if (start) start.onclick = async () => { await App.api.startGame(); renderGame(); };
  if (end) end.onclick = async () => {
    if (confirm("End this game? Captured states stay in History.")) {
      await App.api.endGame();
      renderGame();
    }
  };

  every(1000, async () => {
    const t2 = await App.api.telemetry();
    renderMountWarning(t2);
    const timer = $("#timer");
    if (timer) timer.textContent = t2.game ? fmtTime(t2.game.elapsed_s) : "--:--";
  });
}

/* ── SETTINGS tab ────────────────────────────────────────── */
function renderSettings() {
  const v = $("#view");
  v.innerHTML = `
    <div class="setting-row"><span>ToF obstruction margin (mm)</span>
      <input id="s-tof" type="number" value="150"></div>
    <div class="setting-row"><span>Motion threshold (changed px)</span>
      <input id="s-motion" type="number" value="60"></div>
    <div class="setting-row"><span>Settle frames (5 fps)</span>
      <input id="s-settle" type="number" value="10"></div>
    <div class="settings-actions">
      <button class="btn primary" id="save-settings">Save to box</button>
      <button class="btn" id="recal">Recalibrate mount</button>
    </div>
    <div class="note" id="settings-note">
      Mode: <b>${App.api.mode}</b>.
      In demo mode these settings are not persisted.<br><br>
      Connect: join the <b>SmartBilliards-CAM</b> WiFi network, then open
      <b>http://192.168.4.1</b>. Add to Home Screen for full-screen use.
    </div>`;

  $("#save-settings").onclick = async () => {
    await App.api.saveSettings({
      tof_margin_mm: +$("#s-tof").value,
      motion_thresh: +$("#s-motion").value,
      settle_frames: +$("#s-settle").value,
    });
    $("#settings-note").innerHTML = "Settings saved ✔";
  };
  $("#recal").onclick = async () => {
    await App.api.recalibrate();
    $("#settings-note").innerHTML = "Mount recalibrated ✔ (keep the table clear for 3 s next time)";
  };
}

/* ── tab plumbing ────────────────────────────────────────── */
const TABS = { live: renderLive, history: renderHistory, place: renderPlace, game: renderGame, settings: renderSettings };

function switchTab(tab) {
  App.tab = tab;
  clearTimers();
  document.querySelectorAll(".tab").forEach((b) =>
    b.classList.toggle("active", b.dataset.tab === tab));
  TABS[tab]();
}

async function boot() {
  App.api = await detectAPI();
  renderModeBadge();
  document.querySelectorAll(".tab").forEach((b) => (b.onclick = () => switchTab(b.dataset.tab)));
  $("#recal-btn").onclick = () => App.api.recalibrate();
  switchTab("live");
  if ("serviceWorker" in navigator && (location.protocol === "https:" || location.hostname === "localhost")) {
    navigator.serviceWorker.register("sw.js").catch(() => {});
  }
}

document.addEventListener("DOMContentLoaded", boot);
