'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const vm = require('node:vm');
const { FakePort, parseFirmware, flashStc8g, tinyHex } = require('./test_web_isp.cjs');

const source = fs.readFileSync(path.resolve(__dirname, '../integrations/controller-isp/bridge.js'), 'utf8');
const ControllerIspPort = vm.runInNewContext(source + '\nControllerIspPort;', {
  Uint8Array, ReadableStream, WritableStream, setTimeout, clearTimeout, performance
});

class SimulatedController {
  constructor(image, faults) {
    this.target = new FakePort(image, faults);
    this.pending = Buffer.alloc(0);
    this.target.reply = bytes => { this.pending = Buffer.concat([this.pending, bytes]); };
    this.token = '1234abcd';
    this.occupant = null;
    this.offeredWait = false;
    this.closed = 0;
  }

  async request(body) {
    assert(!this.requesting, 'browser must serialize transactions');
    this.requesting = true;
    try {
      await Promise.resolve();
      const [action, token, data] = body.split(' ');
      if (action === 'ports') return 'pd-uart\n';
      if (action === 'open') {
        assert(!this.occupant, 'a second client cannot borrow the UART');
        this.occupant = token || 'uart0';
        return this.token;
      }
      assert.equal(token, this.token);
      assert(this.occupant);
      if (action === 'baud') {
        if (data === '19200' && !this.offeredWait) {
          this.offeredWait = true;
          return 'wait';
        }
        this.target.opens.push(Number(data));
        return '';
      }
      if (action === 'close') {
        this.occupant = null;
        ++this.closed;
        return '';
      }
      assert.equal(action, 'io');
      if (data) this.target.handle(Buffer.from(data, 'hex'));
      // Split frames at arbitrary boundaries and deliver them across requests.
      const part = this.pending.subarray(0, 19);
      this.pending = this.pending.subarray(part.length);
      return part.toString('hex');
    } finally {
      this.requesting = false;
    }
  }
}

async function program(image, options = {}) {
  const simulator = new SimulatedController(image, options.faults);
  const port = new ControllerIspPort(body => simulator.request(body), 2);
  await port.acquire(options.peer);
  const signal = new AbortController().signal;
  try {
    const result = await flashStc8g(port, image, {
      signal, allowEepromErase: options.allowEepromErase ?? true, onStage() {}, onProgress() {}
    });
    assert.deepEqual(simulator.target.opens, [2400, 19200]);
    assert.equal(simulator.target.commands.at(-1), 0xff);
    assert.equal(simulator.target.written, result.blocks * 64);
    return result.blocks;
  } catch (error) {
    assert(options.error);
    assert.match(error.message, options.error);
    if (!options.allowEepromErase) assert.deepEqual(simulator.target.commands, []);
    return 0;
  } finally {
    await port.release();
    assert.equal(simulator.closed, 1);
    assert.equal(simulator.occupant, null);
  }
}

if (require.main === module) (async () => {
  const tiny = parseFirmware(tinyHex);
  const image = process.argv[2] ? parseFirmware(fs.readFileSync(process.argv[2], 'utf8')) : tiny;
  const blocks = await program(image, { peer: 'pd-uart' });
  assert.equal(await program(tiny), 8);
  await program(tiny, { allowEepromErase: false, error: /EEPROM/ });
  await program(tiny, { allowEepromErase: true, faults: { writeError: true }, error: /0x22/ });
  console.log(`OK Controller ISP: ${blocks} blocks (USC), 8 blocks (G5500), baud transition, exclusive access, EEPROM and write errors`);
})().catch(error => { console.error(error); process.exitCode = 1; });

module.exports = { SimulatedController };
