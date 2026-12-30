/* Service worker: cache the app shell so the Neocities copy loads offline.
 * API calls, streams and state images always go to the network. */
"use strict";

const CACHE = "smart-billiards-v1";
const SHELL = [
  "index.html",
  "style.css",
  "api.js",
  "app.js",
  "manifest.webmanifest",
  "icon-192.png",
  "icon-512.png",
];

self.addEventListener("install", (e) => {
  e.waitUntil(caches.open(CACHE).then((c) => c.addAll(SHELL)).then(() => self.skipWaiting()));
});

self.addEventListener("activate", (e) => {
  e.waitUntil(
    caches.keys()
      .then((keys) => Promise.all(keys.filter((k) => k !== CACHE).map((k) => caches.delete(k))))
      .then(() => self.clients.claim())
  );
});

self.addEventListener("fetch", (e) => {
  const url = new URL(e.request.url);
  // never cache API / media traffic
  if (url.pathname.startsWith("/telemetry") || url.pathname.startsWith("/stream") ||
      url.pathname.startsWith("/history") || url.pathname.startsWith("/shots") ||
      url.pathname.startsWith("/state") || url.pathname.startsWith("/game") ||
      url.pathname.startsWith("/command") || url.pathname.startsWith("/settings") ||
      url.pathname.startsWith("/place") || url.pathname.startsWith("/mount") ||
      url.pathname.startsWith("/events") || e.request.method !== "GET") {
    return; // default network handling
  }
  e.respondWith(
    caches.match(e.request).then((hit) => hit || fetch(e.request))
  );
});
