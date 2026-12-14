const cacheName = 'pd3050-panel-v12';
const files = ['./', './index.html', './style.css', './app.js', './serial.js', './isp.js', './flash.js', './rotator.js', './app.webmanifest',
  './icon-192.png', './icon-512.png'];

self.addEventListener('install', event => {
  event.waitUntil(caches.open(cacheName).then(cache => cache.addAll(files)).then(() => self.skipWaiting()));
});
self.addEventListener('activate', event => {
  event.waitUntil(caches.keys().then(keys => Promise.all(keys
    .filter(key => key.startsWith('pd3050-panel-') && key !== cacheName)
    .map(key => caches.delete(key)))).then(() => self.clients.claim()));
});
self.addEventListener('fetch', event => {
  const url = new URL(event.request.url);
  if (event.request.method !== 'GET' || url.origin !== self.location.origin ||
      !files.some(file => new URL(file, self.registration.scope).pathname === url.pathname)) return;
  event.respondWith(caches.open(cacheName).then(async cache =>
    await cache.match(event.request, { ignoreSearch: true }) ?? fetch(event.request)));
});
