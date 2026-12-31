/* Escape Game dev panel — drives the box's /escape/* endpoints.
 *
 * Works against the mock (localhost:8080) and, once Stage 4 firmware lands,
 * against the real box in COMPANION mode (same-origin on 192.168.4.1).
 * This panel is the dev stand-in for the Remote: enrollment, planted objects,
 * and riddle judging, without the game engine (that lives on the Remote).
 */
"use strict";

const $ = (id) => document.getElementById(id);

async function get(path) {
  const res = await fetch(path);
  if (!res.ok) throw new Error(`${path}: ${res.status}`);
  return res.json();
}
async function post(path, body = {}) {
  const res = await fetch(path, {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify(body),
  });
  return res.json();
}
async function del(path) {
  const res = await fetch(path, { method: "DELETE" });
  return res.json();
}

// ── live view: mock serves /stream same-origin; real box on port 81 ──
(function setupStream() {
  const isMock = location.port === "8080";
  const port = isMock ? "" : ":81";
  $("live-img").src = `${location.protocol}//${location.hostname}${port}/stream`;
})();

// hue (OpenCV 0-179) → rough CSS color for swatches
function hueCss(h) {
  if (h < 0) return "#888";
  return `hsl(${h * 2}, 90%, 50%)`;
}

function log(line) {
  const el = $("log");
  const t = new Date().toLocaleTimeString();
  el.textContent = `[${t}] ${line}\n` + el.textContent;
}

// ── enrolled objects ──
async function refreshObjects() {
  try {
    const { objects } = await get("/escape/objects");
    const tbody = $("objects-table").querySelector("tbody");
    tbody.innerHTML = "";
    for (const o of objects) {
      const tr = document.createElement("tr");
      tr.innerHTML =
        `<td><span class="swatch" style="background:${hueCss(o.hue)}"></span></td>` +
        `<td>${o.id}</td><td>${o.name}</td><td>${o.hue}</td><td>${o.area}</td>`;
      const btn = document.createElement("button");
      btn.className = "small danger";
      btn.textContent = "delete";
      btn.onclick = async () => {
        await del(`/escape/objects/${o.id}`);
        log(`deleted object #${o.id} (${o.name})`);
        refreshObjects();
      };
      const td = document.createElement("td");
      td.appendChild(btn);
      tr.appendChild(td);
      tbody.appendChild(tr);
    }
    if (!objects.length) {
      tbody.innerHTML = `<tr><td colspan="6" style="color:var(--text-dim)">none enrolled yet</td></tr>`;
    }
  } catch (e) {
    log(`objects: ${e.message}`);
  }
}

$("enroll-btn").onclick = async () => {
  const name = $("enroll-name").value.trim();
  if (!name) return;
  const r = await post("/escape/enroll", { name });
  if (r.ok) {
    log(`enrolled #${r.id} "${r.name}" hue=${r.hue} area=${r.area}`);
    $("enroll-name").value = "";
  } else {
    log(`enroll failed: ${r.error || r.status}`);
  }
  refreshObjects();
};

// ── plant / remove (dev) ──
$("plant-btn").onclick = async () => {
  const bgr = $("plant-color").value.split(",").map(Number);
  const shape = $("plant-shape").value;
  const label = $("plant-label").value.trim();
  await post("/escape/plant_object", { bgr, shape, label });
  log(`held up: ${shape} bgr=[${bgr}]${label ? ` label=${label}` : ""}`);
};
$("remove-btn").onclick = async () => {
  await post("/escape/remove_object");
  log("object taken away");
};

// ── verify ──
let verdictTimer = null;
$("verify-btn").onclick = async () => {
  const judge = $("verify-judge").value;
  const target = $("verify-target").value.trim();
  if (!target) return;
  const r = await post("/escape/verify", { judge, target, timeout_ms: 30000 });
  if (!r.ok) {
    log(`verify rejected: ${r.error || r.status}`);
    return;
  }
  log(`judging ${judge} = "${target}" …`);
  setVerdict({ status: "pending" });
  clearInterval(verdictTimer);
  verdictTimer = setInterval(pollVerdict, 500);
};

function setVerdict(v) {
  const el = $("verdict");
  el.className = v.status || "";
  const det = $("verdict-detail");
  if (v.status === "pending") {
    el.textContent = "… waiting for object";
    det.textContent = "";
  } else if (v.status === "match") {
    el.textContent = `MATCH: ${v.label} (${Math.round(v.confidence * 100)}%)`;
    det.textContent = "";
    speak(`Yes! That is the ${v.label}.`);
  } else if (v.status === "no_match") {
    if (v.label) {
      el.textContent = `NO MATCH — I see a ${v.label}`;
      det.textContent = `"I'm not looking for a ${v.label}, sorry."`;
      speak(`I'm not looking for a ${v.label}, sorry.`);
    } else {
      el.textContent = "NO MATCH — object not recognized";
      det.textContent = `"That's not what I'm looking for."`;
      speak("That's not what I'm looking for.");
    }
  } else if (v.status === "timeout") {
    el.textContent = "TIMEOUT — nothing was shown";
    det.textContent = "";
  } else if (v.status) {
    el.textContent = v.status.toUpperCase();
    det.textContent = "";
  }
}

async function pollVerdict() {
  try {
    const v = await get("/escape/verify");
    if (!v.status || v.status === "none" || v.status === "pending") return;
    clearInterval(verdictTimer);
    setVerdict(v);
    log(`verdict: ${v.status} label=${v.label || "—"} conf=${v.confidence}`);
  } catch (e) { /* keep polling */ }
}

// ── speechSynthesis: dev stand-in for the box's WAV splicing ──
function speak(text) {
  try {
    const u = new SpeechSynthesisUtterance(text);
    u.rate = 1.0;
    speechSynthesis.speak(u);
  } catch (_) { /* not supported everywhere */ }
}

// ── ring ──
document.querySelectorAll("[data-ring]").forEach((btn) => {
  btn.onclick = async () => {
    const pattern = btn.dataset.ring;
    const rgb = pattern === "flash_red" ? [220, 0, 0]
      : pattern === "flash_green" ? [0, 220, 0]
      : pattern === "spin_cyan" ? [0, 200, 200]
      : [255, 255, 255];
    await post("/escape/ring", { pattern, rgb });
    $("ring-state").textContent = `ring: ${pattern}`;
  };
});

// ── baseline ──
$("baseline-btn").onclick = async () => {
  const r = await post("/escape/baseline");
  log(`baseline re-captured: ${r.ok}`);
};

// ── telemetry + events polling ──
async function pollTelemetry() {
  try {
    const t = await get("/telemetry");
    $("tof").textContent = `ToF ${t.tof.dist_mm} mm`;
    if (t.escape && t.escape.ring) {
      $("ring-state").textContent = `ring: ${t.escape.ring.pattern}`;
    }
  } catch (_) { /* box offline */ }
}
async function pollEvents() {
  try {
    const { events } = await get("/events");
    for (const e of events) log(`${e.type}${e.detail ? `: ${e.detail}` : ""}`);
  } catch (_) { /* box offline */ }
}

refreshObjects();
setInterval(pollTelemetry, 1500);
setInterval(pollEvents, 2000);
