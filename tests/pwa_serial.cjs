'use strict';

const assert = require('node:assert/strict');
const { spawn } = require('node:child_process');
const { readFile } = require('node:fs/promises');
const http = require('node:http');
const path = require('node:path');
const readline = require('node:readline');
const { chromium } = require(process.env.PLAYWRIGHT_MODULE || 'playwright');

const root = path.resolve(__dirname, '..');
const site = path.join(root, 'build/webinstaller');
const types = { '.html': 'text/html; charset=utf-8', '.js': 'text/javascript', '.css': 'text/css',
  '.png': 'image/png', '.webmanifest': 'application/manifest+json' };

function firmware(mode) {
  const child = spawn(path.join(root, 'build/test-serial-fixture'), [mode], {stdio: ['pipe', 'pipe', 'inherit']});
  const lines = readline.createInterface({ input: child.stdout })[Symbol.asyncIterator]();
  let pending = Promise.resolve();
  function request(line) {
    const result = pending.then(async () => {
      child.stdin.write(line + '\n');
      const reply = await lines.next();
      if (reply.done) throw Error('Simulator terminated');
      return reply.value;
    });
    pending = result.catch(() => {});
    return result;
  }
  return { request, close: () => child.stdin.end() };
}

async function withPort(browser, url, mode, run) {
  const target = firmware(mode);
  const context = await browser.newContext({ serviceWorkers: 'block' });
  let parity;
  let last = Date.now();
  await context.exposeBinding('simulationWrite', async (_, bytes) => {
    const now = Date.now();
    await target.request('t ' + Math.min(now - last, 1000));
    last = now;
    const answer = await target.request((mode === 'panel' ? 'p' : 'r') + Buffer.from(bytes).toString('hex'));
    return [...Buffer.from(answer, 'hex')];
  });
  await context.exposeBinding('simulationOpen', (_, format) => { parity = format; });
  await context.addInitScript(() => {
    window.telemetry = [];
    window.errors = [];
    document.addEventListener('pd3050:telemetry', event => window.telemetry.push(event.detail));
    document.addEventListener('pd3050:error', event => window.errors.push(event.detail));
    const port = {
      async open(format) {
        await window.simulationOpen(format);
        this.readable = new ReadableStream({start: controller => this.incoming = controller});
        this.writable = new WritableStream({write: async bytes => {
          const reply = await window.simulationWrite([...bytes]);
          if (reply.length) {
            this.incoming.enqueue(Uint8Array.from(reply.slice(0, 4)));
            this.incoming.enqueue(Uint8Array.from(reply.slice(4)));
          }
        }});
      },
      async close() {}
    };
    Object.defineProperty(navigator, 'serial', {value: {requestPort: async () => port}});
  });
  const page = await context.newPage();
  const errors = [];
  page.on('pageerror', error => errors.push(error.stack));
  page.setDefaultTimeout(6000);
  try {
    await page.goto(url);
    await run(page, target.request, () => parity);
    assert.deepEqual(errors, []);
  } finally {
    await context.close();
    target.close();
  }
}

async function comparePolling() {
  const base = firmware('control');
  const loaded = firmware('control');
  try {
    const crc16 = bytes => {
      let crc = 0xffff;
      for (const byte of bytes) {
        crc ^= byte;
        for (let i = 0; i < 8; ++i) crc = crc >>> 1 ^ (crc & 1 ? 0xa001 : 0);
      }
      return crc;
    };
    const send = (target, bytes) => {
      const crc = crc16(bytes);
      return target.request('r' + Buffer.from([...bytes, crc & 255, crc >>> 8]).toString('hex'));
    };
    for (const target of [base, loaded]) {
      const bytes = Buffer.alloc(39);
      bytes.set([1, 16, 1, 0, 0, 16, 32]);
      bytes.writeUInt16BE(100, 7);
      bytes.writeUInt32BE(1, 9);
      bytes.writeUInt32BE(1, 13);
      bytes.writeUInt32BE(1234, 17);
      bytes.writeUInt32BE(16, 21);
      bytes.writeUInt16BE(1, 25);
      bytes.writeUInt16BE(3, 27);
      bytes.writeInt32BE(-30000, 29);
      bytes.writeInt32BE(28000, 33);
      assert.match(await send(target, bytes), /^0110/);
    }
    for (let i = 0; i < 450; ++i) {
      for (const target of [base, loaded]) await target.request('t 5');
      assert.match(await send(loaded, [1, 3, 0, 0, 0, 40]), /^010350/);
      // Exercise the explicit exception response while the axes run.
      assert.match(await send(loaded, [1, 3, 0, 64, 0, 1]), /^018302/);
      assert.equal(await loaded.request('s'), await base.request('s'));
    }
    assert.match(await loaded.request('s'), /^30 28 0 30 28 /);
  } finally {
    base.close();
    loaded.close();
  }
}

(async () => {
  await comparePolling();
  const server = http.createServer(async (request, response) => {
    try {
      const file = new URL(request.url, 'http://localhost').pathname.replace(/^\/pts-3050-rotator\//, '') || 'index.html';
      if (file.startsWith('/') || file.includes('..')) throw Error('path');
      const bytes = await readFile(path.join(site, file));
      response.setHeader('Content-Type', types[path.extname(file)] ?? 'text/plain');
      response.end(bytes);
    } catch { response.writeHead(404).end(); }
  });
  await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
  let browser;
  try {
    browser = await chromium.launch({executablePath: process.env.CHROMIUM_BINARY,
                                     args: ['--no-sandbox'], headless: true});
    const url = `http://127.0.0.1:${server.address().port}/pts-3050-rotator/`;
    for (const connection of ['rs485', 'uart']) {
      await withPort(browser, url, 'control', async (page, request, format) => {
        await page.selectOption('#transport', connection);
        await page.click('#connect');
        await page.waitForFunction(() => telemetry.some(t => t.transport === 'modbus'));
        assert.equal(format().baudRate, 115200);
        assert.equal(format().parity, 'even');
        assert.equal(await page.locator('[data-position]').first().textContent(), '-60°');
        await page.fill('[data-target-axis="0"]', '-52');
        await page.fill('[data-target-axis="1"]', '6');
        await page.click('#rtu-target');
        await page.waitForFunction(() => telemetry.at(-1)?.axes[0].target === -52);
        await page.waitForFunction(() => telemetry.at(-1)?.axes[0].position === -52);
        const button = page.locator('[data-hold="0,1"]');
        const box = await button.boundingBox();
        await page.mouse.move(box.x + box.width / 2, box.y + box.height / 2);
        await page.mouse.down();
        await page.waitForFunction(() => telemetry.at(-1)?.axes[0].moving);
        await page.mouse.up();
        await page.waitForFunction(() => !telemetry.at(-1)?.axes[0].moving);
        await request('t 12 12'); // Both AZ contacts active.
        await page.waitForFunction(() => telemetry.at(-1)?.faults & 1);
        assert.match(await page.locator('#rtu-status').textContent(), /AZ/);
        assert.match(await request('s'), /^\d+ \d+ 0 /);
        await page.click('#rtu-stop');
        await page.waitForFunction(() => document.querySelector('#rtu-status').textContent.includes('STOP'));
        assert.equal(await page.evaluate(() => errors.some(event => event.transport === 'modbus')), true);
      });
    }

    await withPort(browser, url, 'panel', async (page, request, format) => {
      await page.evaluate(() => {
        window.liveTimes = [];
        document.addEventListener('pd3050:telemetry', event => {
          if (event.detail.positions && event.detail.state?.moving === 2)
            window.liveTimes.push(performance.now());
        });
      });
      await page.click('#connect');
      await page.waitForFunction(() => telemetry.some(t => t.line?.startsWith('PD1 LIVE')));
      assert.equal(format().baudRate, 9600);
      assert.equal(format().parity, 'none');
      await page.fill('#travel', '40');
      await page.click('[data-axis="0"] [data-contact="2"]');
      await page.waitForFunction(() => telemetry.some(t => t.state?.moving === 1));
      await page.waitForFunction(() => document.querySelector('[data-axis="0"] .axis-result').textContent.includes('640 из 640'));
      assert.match(await request('s'), /^640 0 0$/);

      const toward = page.locator('[data-axis="0"] [data-contact="2"]');
      const away = page.locator('[data-axis="0"] [data-contact="1"]');
      await page.evaluate(() => { telemetry.length = 0; });
      await page.fill('#travel', '300');
      await toward.click();
      await page.waitForFunction(() => telemetry.at(-1)?.state?.moving === 1);
      await request('t 10 2');
      await page.waitForFunction(() => telemetry.some(t => t.state?.active === 2 && t.state?.moving === 0));
      assert.equal(await toward.isDisabled(), true);
      assert.equal(await away.isEnabled(), true);
      const hit = await page.evaluate(() => telemetry.filter(t => t.positions).at(-1).positions[0]);
      await away.click();
      await page.waitForFunction(position => telemetry.some(t =>
        t.state?.active === 2 && t.state?.moving === 1 && t.positions?.[0] < position), hit);
      await request('t 10 0');
      await page.waitForFunction(position => telemetry.some(t =>
        t.state?.active === 0 && t.state?.moving === 1 && t.positions?.[0] < position), hit);
      await page.waitForFunction(() => telemetry.at(-1)?.state?.moving === 0 && telemetry.at(-1)?.positions?.[0] < 0);

      const tiltZero = page.locator('[data-axis="0"] [data-axis-zero]');
      const panZero = page.locator('[data-axis="1"] [data-axis-zero]');
      await page.fill('#travel', '500');
      await page.click('[data-axis="1"] [data-contact="2"]');
      await page.waitForFunction(() => telemetry.at(-1)?.state?.moving === 2 && telemetry.at(-1)?.positions?.[1] > 0);
      await page.waitForFunction(() => liveTimes.length >= 5);
      const period = await page.evaluate(() => (liveTimes[4] - liveTimes[0]) / 4);
      assert.ok(period >= 200 && period <= 330, `Expected 250 ms polling, got ${period} ms`);
      assert.equal(await panZero.isDisabled(), true);
      await tiltZero.click();
      await page.waitForFunction(() => telemetry.at(-1)?.state?.moving === 2 &&
        telemetry.at(-1)?.positions?.[0] === 0 && telemetry.at(-1)?.positions?.[1] > 0);
      await page.click('[data-axis="1"] [data-axis-stop]');
      await panZero.click();
      await page.waitForFunction(() => telemetry.at(-1)?.state?.moving === 0 &&
        telemetry.at(-1)?.positions?.every(position => position === 0));

      const clickTravel = page.locator('#click-travel');
      assert.equal(await clickTravel.inputValue(), '3200');
      await clickTravel.fill('12');
      await page.click('#apply');
      await page.waitForFunction(() => !document.querySelector('#click-travel').disabled);
      const wireCommand = Buffer.from('PD1 CLICK\n').toString('hex');
      assert.equal(Buffer.from(await request('p' + wireCommand), 'hex').toString(), 'PD1 CLICK 12\n');
      await request('t 10 8');
      await request('t 10 0');
      await page.waitForFunction(() => document.querySelector('[data-axis="1"] .axis-result').textContent.includes('192 из 192'));
      assert.equal(await page.locator('[data-axis="1"] .axis-position output').textContent(), '12');
      await clickTravel.fill('0');
      await page.click('#apply');
      await page.waitForFunction(() => !document.querySelector('#click-travel').disabled);
      assert.equal(Buffer.from(await request('p' + wireCommand), 'hex').toString(), 'PD1 CLICK 0\n');
    });
    console.log('PASS PWA: Modbus and PD1, 4 Hz polling, position reset, configurable end-switch travel and STOP.');
  } finally {
    await browser?.close();
    server.close();
  }
})().catch(error => { console.error(error); process.exitCode = 1; });
