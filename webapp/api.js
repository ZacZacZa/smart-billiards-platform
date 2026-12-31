/* Smart Billiards — API layer
 *
 * Auto-detects mode:
 *  - hardware: web app served by the Camera Box (or mock) -> same-origin REST works
 *  - demo:     static host (Neocities) or box unreachable -> bundled sample data
 */
"use strict";

const DemoAPI = {
  mode: "demo",
  _frames: [],
  _frameIdx: 0,
  _manifest: null,
  _game: null,
  _t0: Date.now(),
  _fsmCycle: ["OBSTRUCTED", "MOVING", "SETTLING", "SETTLED", "MOVING", "SETTLING"],

  async init() {
    const res = await fetch("demo/manifest.json");
    this._manifest = await res.json();
    this._frames = this._manifest.demo_frames;
    return this;
  },

  streamUrl() { return null; },          // caller uses demoFrame() instead
  demoFrame() {
    const f = this._frames[this._frameIdx % this._frames.length];
    this._frameIdx++;
    return f;
  },

  async telemetry() {
    const elapsed = (Date.now() - this._t0) / 1000;
    const fsm = this._game
      ? this._fsmCycle[Math.floor(elapsed / 3) % this._fsmCycle.length]
      : "IDLE";
    return {
      fw: "demo",
      fsm,
      states_captured: this._manifest.game.states.length,
      latest_state: this._manifest.game.states.at(-1)?.url ?? null,
      imu: { pitch_deg: -89.6, roll_deg: 0.3, flat_ok: true },
      tof: { dist_mm: fsm === "OBSTRUCTED" ? 410 : 815, table_dist_mm: 815, clear_ok: fsm !== "OBSTRUCTED" },
      mount_ok: true,
      battery: { pct: 87, v_mv: 3980 },
      place: { active: false, target: null, diff: 0, locked: false },
      game: this._game
        ? { active: true, id: this._manifest.game.id, p1: this._game.p1, p2: this._game.p2,
            started_epoch: this._game.started, elapsed_s: Math.floor(Date.now() / 1000 - this._game.started) }
        : null,
    };
  },

  async history(game) {
    if (game) {
      return { game, started: null, ended: null,
               states: this._manifest.game.states };
    }
    return { games: [{ id: this._manifest.game.id, states: this._manifest.game.states.length, active: !!this._game }] };
  },

  async startGame() { this._game = { p1: 0, p2: 0, started: Date.now() / 1000 }; return { ok: true, game: this._manifest.game.id }; },
  async endGame() { this._game = null; return { ok: true }; },
  async setScore(p1, p2) { if (this._game) { this._game.p1 = p1; this._game.p2 = p2; } return { ok: true }; },
  async setPlaceTarget() { return { ok: true }; },
  async clearPlace() { return { ok: true }; },
  async saveSettings() { return { ok: true }; },
  async recalibrate() { return { ok: true }; },
  async calibrateStart() {
    return { ok: true, step: 1, tilt_deg: 0.5, table_dist_mm: 815,
             cloth: { h: 60, s: 120, v: 90, luma: 85 }, demo: true };
  },
  async calibrateBall() {
    this._n = (this._n || 0) + 1;
    return { ok: true, step: 2, sample: this._n,
             ball: { area_px: 78, radius_px: 5, center: [80, 60], hsv: [20, 200, 220] }, demo: true };
  },
  async calibrateFinish() {
    return { ok: true, step: 3,
             applied: { motion_thresh: 27, ball_radius_px: 5, exposure_locked: true, aec_value: 300 },
             demo: true };
  },
  async calibrateCorners() { return { ok: true, step: 4, homography: true, demo: true }; },
  async stateJson(stateUrl) {
    return { file: stateUrl.split("/").pop(),
             balls: [
               { x: 80, y: 60, r: 4, color: "white", count: 1, xmm: 965, ymm: 500 },
               { x: 100, y: 50, r: 4, color: "yellow", count: 1, xmm: 1180, ymm: 430 },
               { x: 108, y: 65, r: 4, color: "blue", count: 1, xmm: 1265, ymm: 540 },
               { x: 60, y: 75, r: 4, color: "red", count: 1, xmm: 700, ymm: 620 },
               { x: 115, y: 42, r: 4, color: "black", count: 1, xmm: 1350, ymm: 350 },
             ] };
  },
  frameUrl() { return null; },  // demo uses demoFrame() instead
  async selfTest() {
    return { pass: true, demo: true,
             checks: { camera_gray_mode: true, camera_jpeg_mode: true, sd_read_write: true,
                       tof_ok: true, tof_dist_mm: 815, mpu_ok: true, tilt_deg: 0.5,
                       oled_ok: true, amp_ok: true, free_psram: 8000000,
                       calibration_loaded: true } };
  },
  // AI box (demo stubs)
  async aiObjects() { return { objects: [{ id: 1, name: "spoon", hue: 15, area: 1434 }] }; },
  async aiRecognize() { return { ok: true, label: "spoon", color: "orange", confidence: 0.9, found: true }; },
  async aiRecognizeStatus() { return { status: "done", label: "spoon", color: "orange", confidence: 0.9, found: true }; },
  async aiEnroll() { return { ok: true, status: "ok", id: 2, hue: 100, area: 1400, demo: true }; },
  async aiDelete() { return { ok: true }; },
  async aiBaseline() { return { ok: true }; },
};

const HardwareAPI = {
  mode: "hardware",
  async init() { return this; },
  // On the real box the MJPEG stream lives on its own httpd instance (port 81)
  // so it never blocks API calls; the dev mock serves it same-origin.
  streamUrl() {
    const isMock = location.port === "8080";
    const p = isMock ? "" : ":81";
    return `${location.protocol}//${location.hostname}${p}/stream`;
  },
  demoFrame() { return null; },

  async _get(path) {
    const res = await fetch(path);
    if (!res.ok) throw new Error(`${path}: ${res.status}`);
    return res.json();
  },
  async _post(path, body = {}) {
    const res = await fetch(path, {
      method: "POST",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(body),
    });
    return res.json();
  },

  telemetry() { return this._get("/telemetry"); },
  history(game) { return this._get(game ? `/history?game=${encodeURIComponent(game)}` : "/history"); },
  startGame() { return this._post("/game/start"); },
  endGame() { return this._post("/game/end"); },
  setScore(p1, p2) { return this._post("/command", { score: { p1, p2 } }); },
  setPlaceTarget(url) { return this._post("/place/target", { state: url }); },
  clearPlace() { return this._post("/place/clear"); },
  saveSettings(s) { return this._post("/settings", s); },
  recalibrate() { return this._post("/mount/recalibrate"); },
  calibrateStart() { return this._post("/calibrate/start"); },
  calibrateBall() { return this._post("/calibrate/ball"); },
  calibrateFinish() { return this._post("/calibrate/finish"); },
  calibrateCorners(corners) { return this._post("/calibrate/corners", { corners }); },
  // ball sidecar for a state photo; null when the box has no ball data for it
  async stateJson(stateUrl) {
    try {
      const res = await fetch(stateUrl.replace(".jpg", ".json"));
      if (!res.ok) return null;
      return res.json();
    } catch (_) { return null; }
  },
  frameUrl() {
    const isMock = location.port === "8080";
    const p = isMock ? "" : "";
    return `${location.protocol}//${location.hostname}${p}/frame`;
  },
  selfTest() { return this._get("/selftest"); },
  // AI box
  aiObjects() { return this._get("/ai/objects"); },
  aiRecognize() { return this._post("/ai/recognize"); },
  aiRecognizeStatus() { return this._get("/ai/recognize"); },
  aiEnroll(name) { return this._post("/ai/enroll", { name }); },
  aiDelete(id) { return fetch(`/ai/objects/${id}`, { method: "DELETE" }).then(r => r.json()); },
  aiBaseline() { return this._post("/ai/baseline"); },
};

async function detectAPI() {
  try {
    const ctrl = new AbortController();
    const timer = setTimeout(() => ctrl.abort(), 2500);
    const res = await fetch("/telemetry", { signal: ctrl.signal });
    clearTimeout(timer);
    if (res.ok) return HardwareAPI.init();
  } catch (_) { /* fall through to demo */ }
  return DemoAPI.init();
}
