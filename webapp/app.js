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
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c]));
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
async function renderLive() {
  const v = $("#view");
  // AI box mode has no stream (the recognition pipeline owns the camera):
  // the Live tab becomes the recognition panel instead.
  try {
    const t = await App.api.telemetry();
    if (t && t.mode === "aibox") return renderAiLive(v);
  } catch (_) { /* fall through to the normal live view */ }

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

/* ── LIVE tab, AI box mode ───────────────────────────────── */
function renderAiLive(v) {
  v.innerHTML = `
    <div class="ai-panel">
      <div class="ai-result" id="ai-result">…</div>
      <div class="telemetry-strip" id="ai-strip"></div>
      <button class="btn primary" id="ai-identify">Identify</button>
      <button class="btn" id="ai-teach">Teach this object…</button>
      <h3 style="margin:14px 0 6px">Taught objects</h3>
      <div id="ai-objects"></div>
    </div>`;

  const refresh = async () => {
    const t = await App.api.telemetry();
    const ai = t.ai || {};
    const r = $("#ai-result");
    if (!r) return;
    r.innerHTML = ai.busy
      ? "Looking…"
      : ai.found
        ? `Saw: <b>${esc(ai.label)}</b> (${Math.round(ai.confidence * 100)}%)`
        : ai.color
          ? `Unknown object (${esc(ai.color)})`
          : "Show me an object…";
    $("#ai-strip").innerHTML = `
      <span>Taught: <b>${ai.objects}</b></span>
      <span>Battery: <b>${t.battery.pct}%</b></span>`;
  };
  every(1500, refresh);
  refresh();

  $("#ai-identify").onclick = () => App.api.aiRecognize();
  $("#ai-teach").onclick = async () => {
    const name = prompt("Name this object (hold it steady 20-40 cm from the lens first):");
    if (!name || !name.trim()) return;
    const res = await App.api.aiEnroll(name.trim());
    if (!res.ok) alert(res.error || "Teach failed: hold the object steady in front of the lens.");
    renderAiObjects();
  };
  renderAiObjects();
}

async function renderAiObjects() {
  const box = $("#ai-objects");
  if (!box) return;
  const { objects } = await App.api.aiObjects();
  box.innerHTML = objects.length
    ? objects.map(o =>
        `<div class="ai-obj"><span>${esc(o.name)}</span><span class="del" data-id="${o.id}">✕</span></div>`).join("")
    : `<div class="empty-msg">Nothing taught yet.<br>Hold an object up and tap Teach.</div>`;
  box.querySelectorAll(".del").forEach(d => {
    d.onclick = async () => { await App.api.aiDelete(d.dataset.id); renderAiObjects(); };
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

const BALL_CSS = {
  white: "#f8fafc", yellow: "#facc15", red: "#ef4444", blue: "#3b82f6",
  green: "#22c55e", orange: "#fb923c", purple: "#a855f7", pink: "#ec4899",
  black: "#1a1a1a", gray: "#9ca3af", unknown: "#6b7280",
};

async function renderStateViewer(gameData, idx) {
  const v = $("#view");
  const s = gameData.states[idx];
  v.innerHTML = "";
  const wrap = el(`<div class="viewer">
    <span class="back-link" id="back">← ${gameData.game}</span>
    <div class="shot-wrap" id="shot-wrap">
      <img src="${s.url}" alt="${s.file}">
    </div>
    <div class="viewer-nav">
      <button class="btn" id="prev" ${idx === 0 ? "disabled" : ""}>← Prev</button>
      <span>${idx + 1} / ${gameData.states.length}</span>
      <button class="btn" id="next" ${idx === gameData.states.length - 1 ? "disabled" : ""}>Next →</button>
    </div>
    <div class="game-actions">
      <button class="btn" id="view-toggle" style="display:none">Table view</button>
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

  // ball overlay + top-down view, when the state has a ball sidecar
  const side = await App.api.stateJson(s.url);
  if (!side || !side.balls || !side.balls.length) return;
  const balls = side.balls;
  const wrap2 = $("#shot-wrap");
  if (!wrap2) return;
  for (const b of balls) {
    const dot = el(`<div class="ball-dot" title="${b.color}${b.count > 1 ? " x" + b.count : ""}"></div>`);
    dot.style.left = `${(b.x / 160) * 100}%`;
    dot.style.top = `${(b.y / 120) * 100}%`;
    dot.style.background = BALL_CSS[b.color] || BALL_CSS.unknown;
    dot.textContent = b.count > 1 ? b.count : "";
    wrap2.appendChild(dot);
  }
  if (balls[0].xmm !== undefined) {
    const tog = $("#view-toggle");
    tog.style.display = "";
    let topdown = false;
    tog.onclick = () => {
      topdown = !topdown;
      tog.textContent = topdown ? "Photo view" : "Table view";
      if (topdown) renderTopDown(wrap2, balls);
      else renderStateViewer(gameData, idx);
    };
  }
}

function renderTopDown(wrap, balls) {
  wrap.innerHTML = `<canvas id="top-canvas" width="330" height="171"></canvas>`;
  const cv = wrap.querySelector("canvas");
  const ctx = cv.getContext("2d");
  const W = 1930, H = 1000, sx = cv.width / W, sy = cv.height / H;
  ctx.fillStyle = "#0d2818";
  ctx.fillRect(0, 0, cv.width, cv.height);
  ctx.strokeStyle = "#4ade80";
  ctx.lineWidth = 2;
  ctx.strokeRect(1, 1, cv.width - 2, cv.height - 2);
  ctx.fillStyle = "#050505";
  const pk = 7;
  [[0, 0], [cv.width / 2, 0], [cv.width, 0],
   [0, cv.height], [cv.width / 2, cv.height], [cv.width, cv.height]]
    .forEach(([x, y]) => { ctx.beginPath(); ctx.arc(x, y, pk, 0, 7); ctx.fill(); });
  for (const b of balls) {
    ctx.beginPath();
    ctx.arc(b.xmm * sx, b.ymm * sy, 6, 0, 7);
    ctx.fillStyle = BALL_CSS[b.color] || BALL_CSS.unknown;
    ctx.fill();
    ctx.strokeStyle = "#000";
    ctx.lineWidth = 1;
    ctx.stroke();
  }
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

/* ── CALIBRATION WIZARD ──────────────────────────────────── */
const Calib = { step: 0, results: [] };

const hsvDot = ([h, s, v]) => {
  // hsv (OpenCV scale) → css color for a swatch dot
  const hf = h * 2, sf = s / 255, vf = v / 255;
  const c = vf * sf, x = c * (1 - Math.abs(((hf / 60) % 2) - 1)), m = vf - c;
  let r = 0, g = 0, b = 0;
  if (hf < 60) [r, g, b] = [c, x, 0]; else if (hf < 120) [r, g, b] = [x, c, 0];
  else if (hf < 180) [r, g, b] = [0, c, x]; else if (hf < 240) [r, g, b] = [0, x, c];
  else if (hf < 300) [r, g, b] = [x, 0, c]; else [r, g, b] = [c, 0, x];
  return `rgb(${Math.round((r + m) * 255)},${Math.round((g + m) * 255)},${Math.round((b + m) * 255)})`;
};

function renderCalibWizard() {
  const w = $("#calib-wizard");
  if (!w) return;
  if (Calib.step === 0) {
    w.innerHTML = `
      <h3 style="margin-bottom:8px">Table calibration</h3>
      <div class="note">Adapts detection to THIS table: mount angle, distance,
      cloth color, ball size and colors, camera exposure. Run it once per setup,
      before the first game.</div>
      <div class="settings-actions">
        <button class="btn primary" id="calib-begin">Start calibration</button>
        <button class="btn" id="selftest-btn">Run self-test</button>
      </div>
      <div class="note" id="calib-out"></div>`;
    $("#calib-begin").onclick = () => { Calib.step = 1; renderCalibWizard(); };
    $("#selftest-btn").onclick = runSelfTest;
  } else if (Calib.step === 1) {
    w.innerHTML = `
      <h3 style="margin-bottom:8px">Step 1 / 3: empty table</h3>
      <div class="note">Remove <b>ALL balls</b> and anything else from the table.
      Keep your hands out of view.</div>
      <div class="settings-actions">
        <button class="btn primary" id="calib-start">Measure empty table</button>
        <button class="btn" id="calib-cancel">Cancel</button>
      </div>
      <div class="note" id="calib-out"></div>`;
    $("#calib-cancel").onclick = () => { Calib.step = 0; renderCalibWizard(); };
    $("#calib-start").onclick = async () => {
      $("#calib-out").textContent = "Measuring…";
      const r = await App.api.calibrateStart();
      if (!r.ok) {
        $("#calib-out").innerHTML = `✖ ${r.error === "mount"
          ? `Mount problem: tilt ${r.tilt_deg}°, distance ${r.dist_mm} mm. ${r.hint}`
          : (r.error || "failed")}`;
        return;
      }
      const c = r.cloth || {};
      $("#calib-out").innerHTML =
        `✔ Mount ok (tilt ${r.tilt_deg}°, distance ${r.table_dist_mm} mm)<br>` +
        `✔ Cloth sampled <span style="display:inline-block;width:12px;height:12px;border-radius:50%;background:${hsvDot([c.h || 0, c.s || 0, c.v || 0])}"></span>`;
      Calib.step = 2;
      setTimeout(renderCalibWizard, 1200);
    };
  } else if (Calib.step === 2) {
    const samples = Calib.results.map((s, i) =>
      `<div>Ball ${i + 1}: radius ${s.ball.radius_px}px ` +
      `<span style="display:inline-block;width:12px;height:12px;border-radius:50%;background:${hsvDot(s.ball.hsv)}"></span></div>`).join("");
    w.innerHTML = `
      <h3 style="margin-bottom:8px">Step 2 / 3: measure a ball</h3>
      <div class="note">Place <b>exactly ONE ball</b> at the table center, step back,
      then measure. Repeat with different colored balls for better tuning
      (${Calib.results.length} sampled so far).</div>
      <div class="settings-actions">
        <button class="btn primary" id="calib-ball">Measure ball</button>
        <button class="btn" id="calib-finish" ${Calib.results.length ? "" : "disabled"}>Finish</button>
        <button class="btn" id="calib-cancel">Cancel</button>
      </div>
      <div class="note" id="calib-out">${samples}</div>`;
    $("#calib-cancel").onclick = () => { Calib.step = 0; Calib.results = []; renderCalibWizard(); };
    $("#calib-ball").onclick = async () => {
      $("#calib-out").innerHTML = "Measuring… keep still";
      const r = await App.api.calibrateBall();
      if (!r.ok) {
        $("#calib-out").innerHTML = `✖ ${r.hint || r.error || "no ball found"}`;
        return;
      }
      Calib.results.push(r);
      renderCalibWizard();
    };
    const fin = $("#calib-finish");
    if (fin) fin.onclick = async () => {
      $("#calib-out").innerHTML = "Applying…";
      const r = await App.api.calibrateFinish();
      if (!r.ok) { $("#calib-out").innerHTML = `✖ ${r.error}`; return; }
      Calib.step = 4;   // optional: table corners for the top-down view
      Calib.corners = [];
      renderCalibWizard();
      $("#calib-out").innerHTML =
        `✔ Calibration saved.<br>Motion threshold → <b>${r.applied.motion_thresh}</b> ` +
        `(ball radius ${r.applied.ball_radius_px}px), exposure locked.`;
    };
  } else if (Calib.step === 4) {
    const frameSrc = App.api.frameUrl() ? `${App.api.frameUrl()}?t=${Date.now()}` : App.api.demoFrame();
    const CORNER_NAMES = ["top-left", "top-right", "bottom-right", "bottom-left"];
    const marks = Calib.corners.map((c, i) =>
      `<div class="corner-marker" style="left:${c.pctX}%;top:${c.pctY}%">${i + 1}</div>`).join("");
    w.innerHTML = `
      <h3 style="margin-bottom:8px">Step 4 (optional): table corners</h3>
      <div class="note">Tap the 4 table corners on the photo, in order:
      <b>${CORNER_NAMES[Calib.corners.length] || "done"}</b>.
      This unlocks the top-down table view with real positions.</div>
      <div class="calib-corners-wrap" id="corners-wrap">
        <img src="${frameSrc}" alt="table frame" id="corners-img">
        ${marks}
      </div>
      <div class="settings-actions">
        <button class="btn primary" id="corners-save" ${Calib.corners.length === 4 ? "" : "disabled"}>Save corners</button>
        <button class="btn" id="corners-reset">Reset taps</button>
        <button class="btn" id="corners-skip">Skip</button>
      </div>
      <div class="note" id="calib-out"></div>`;
    $("#corners-wrap").onclick = (e) => {
      if (Calib.corners.length >= 4) return;
      const rect = e.currentTarget.getBoundingClientRect();
      const pctX = ((e.clientX - rect.left) / rect.width) * 100;
      const pctY = ((e.clientY - rect.top) / rect.height) * 100;
      Calib.corners.push({ pctX, pctY,
        x: Math.round((pctX / 100) * 160), y: Math.round((pctY / 100) * 120) });
      renderCalibWizard();
    };
    $("#corners-reset").onclick = () => { Calib.corners = []; renderCalibWizard(); };
    $("#corners-skip").onclick = () => { Calib.step = 0; Calib.results = []; renderCalibWizard(); };
    const save = $("#corners-save");
    if (save) save.onclick = async () => {
      const flat = Calib.corners.flatMap((c) => [c.x, c.y]);
      const r = await App.api.calibrateCorners(flat);
      $("#calib-out").innerHTML = r.ok
        ? "✔ Corners saved. State photos now show real table positions (Table view in History)."
        : `✖ ${r.error || "failed"}`;
      if (r.ok) { Calib.step = 0; Calib.results = []; }
    };
  }
}

async function runSelfTest() {
  const out = $("#calib-out");
  out.innerHTML = "Running self-test…";
  const r = await App.api.selfTest();
  const rows = Object.entries(r.checks || {}).map(([k, v]) => {
    const ok = v === true || (typeof v === "number" && v > 0);
    return `<div>${ok ? "✔" : "✖"} ${k.replaceAll("_", " ")}${typeof v === "boolean" ? "" : `: ${v}`}</div>`;
  }).join("");
  out.innerHTML = `<b>${r.pass ? "PASS" : "FAIL"}</b>${r.demo ? " (demo values)" : ""}<br>${rows}`;
}

/* ── SETTINGS tab ────────────────────────────────────────── */
function renderSettings() {
  const v = $("#view");
  v.innerHTML = `
    <div id="calib-wizard" class="game-row" style="cursor:default"></div>
    <div class="setting-row"><span>ToF obstruction margin (mm)</span>
      <input id="s-tof" type="number" value="150"></div>
    <div class="setting-row"><span>Motion threshold (changed px)</span>
      <input id="s-motion" type="number" value="60"></div>
    <div class="setting-row"><span>Settle frames (5 fps)</span>
      <input id="s-settle" type="number" value="10"></div>
    <div class="settings-actions">
      <button class="btn primary" id="save-settings">Save to box</button>
    </div>
    <div class="note" id="settings-note">
      Mode: <b>${App.api.mode}</b>.
      In demo mode these settings are not persisted.<br><br>
      Connect: join the <b>SmartBilliards-CAM</b> WiFi network, then open
      <b>http://192.168.4.1</b>. Add to Home Screen for full-screen use.
    </div>`;

  renderCalibWizard();

  $("#save-settings").onclick = async () => {
    await App.api.saveSettings({
      tof_margin_mm: +$("#s-tof").value,
      motion_thresh: +$("#s-motion").value,
      settle_frames: +$("#s-settle").value,
    });
    $("#settings-note").innerHTML = "Settings saved ✔";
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
