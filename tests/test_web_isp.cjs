'use strict';

const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const path = require('node:path');

const root = path.resolve(__dirname, '..');
const ispSource = fs.readFileSync(path.join(root, 'web/isp.js'), 'utf8');
const { parseFirmware, flashStc8g } = vm.runInNewContext(
  ispSource + '\n({ parseFirmware, flashStc8g });',
  { Uint8Array, setTimeout, clearTimeout, performance }
);

function hex(input) { return Buffer.from(input.replace(/\s/g, ''), 'hex'); }

function hexRecord(address, kind, data) {
  const record = [data.length, address >> 8, address & 255, kind, ...data];
  record.push(-record.reduce((sum, byte) => sum + byte, 0) & 255);
  return ':' + Buffer.from(record).toString('hex');
}

const tinyHex = [
  hexRecord(0, 0, [2, 0, 4, 0xff, 0x80, 0xfe]),
  hexRecord(0, 1, [])
].join('\n');
const statusFrame = hex(`
  46 B9 68 00 38 50 01 6E 23 40 B9 00 01 FF FF BF BF FF 27 23 F7 FE 73 55 00 F7 64
  0D 87 F0 90 BA 0F 20 20 FF 01 00 00 FE 04 A5 26 07 17 80 FF 63 16 3E 68 80 9A C5 FF 16 DD 16
`);
const coarseReply = hex('46 B9 68 00 12 00 05 18 E0 22 EB 22 E8 2C 30 2C 33 04 49 16');
const fineReply = hex('46 B9 68 00 20 00 0C 26 A5 26 BD 26 CC 26 E1 26 F3 27 05 27 11 27 26 27 38 27 50 27 5F 27 71 07 F9 16');
const writeReply = hex('46 B9 68 00 08 02 54 00 C6 16');

function repairResponse(frame) {
  const tail = frame.length - 3;
  frame.writeUInt16BE(frame.subarray(2, tail).reduce((sum, byte) => sum + byte, 0) & 0xffff, tail);
  return frame;
}

class FakePort {
  constructor(image, faults = {}) {
    this.code = Buffer.alloc(Math.ceil(image.length / 512) * 512, 0xff);
    Buffer.from(image).copy(this.code);
    this.faults = faults;
    this.opens = [];
    this.closes = 0;
    this.commands = [];
    this.written = 0;
    this.probe = null;
    this.statusSent = false;
  }

  async open(settings) {
    assert.equal(this.opens.length, this.closes);
    this.opens.push(settings.baudRate);
    assert.equal(settings.parity, 'even');
    assert.equal(settings.flowControl, 'none');
    this.readable = new ReadableStream({ start: controller => { this.rx = controller; } });
    this.writable = new WritableStream({ write: data => this.handle(Buffer.from(data)) });
  }

  async close() {
    assert.equal(this.readable.locked, false);
    assert.equal(this.writable.locked, false);
    ++this.closes;
  }

  reply(bytes) {
    for (const chunk of [bytes.subarray(0, 1), bytes.subarray(1, 4), bytes.subarray(4)])
      if (chunk.length) this.rx.enqueue(chunk);
  }

  handle(packet) {
    if (packet.length === 1) {
      if (packet[0] === 0x7f && !this.statusSent && !this.faults.silent) {
        this.statusSent = true;
        const status = Buffer.from(statusFrame);
        if (this.faults.model) status[26] = 0x65;
        if (this.faults.watchdog) status[20] &= 0xdf;
        const verified = repairResponse(status);
        this.reply(Buffer.concat([hex('00 ff 46 00'), verified.subarray(this.faults.cropped ? 2 : 0)]));
      } else if (packet[0] === 0xfe && this.probe) {
        this.reply(this.probe);
        this.probe = null;
      }
      return;
    }

    assert.deepEqual(packet.subarray(0, 3), hex('46 B9 6A'));
    const end = packet.readUInt16BE(3) + 2;
    assert.equal(packet[end - 1], 0x16);
    assert.equal(packet.readUInt16BE(end - 3), packet.subarray(2, end - 3).reduce((a, b) => a + b, 0) & 0xffff);
    const body = packet.subarray(5, end - 3);
    const command = body[0];
    this.commands.push(command);
    switch (command) {
      case 0:
        if (body[1] === 5) {
          assert.deepEqual(packet, hex('46 B9 6A 00 12 00 05 00 00 80 00 80 00 FF 00 FF 00 03 7F 16' + '66'.repeat(12)));
          this.probe = coarseReply;
        } else {
          assert.deepEqual(packet, hex('46 B9 6A 00 20 00 0C B3 00 B4 00 B5 00 B6 00 B7 00 B8 00 B9 00 BA 00 BB 00 BC 00 BD 00 BE 00 09 3C 16' + '66'.repeat(19)));
          this.probe = fineReply;
        }
        break;
      case 1:
        assert.deepEqual(packet, hex('46 B9 6A 00 0E 01 00 00 FE C8 00 B9 98 03 90 16'));
        this.reply(hex('46 B9 68 00 07 01 00 70 16'));
        break;
      case 5:
        assert.equal(this.opens.at(-1), 19200);
        this.reply(hex('46 B9 68 00 07 05 00 74 16'));
        break;
      case 3:
        assert.deepEqual(body, hex('03 00 00 5A A5'));
        this.reply(hex('46 B9 68 00 0E 03 F7 64 CA 69 0A 8C A2 04 3F 16'));
        break;
      case 0x22:
      case 2:
        assert.equal(command, this.written ? 2 : 0x22);
        assert.equal(body.readUInt16BE(1), this.written);
        assert.deepEqual(body.subarray(3, 5), hex('5A A5'));
        assert.deepEqual(body.subarray(5), this.code.subarray(this.written, this.written + 64));
        this.written += 64;
        this.reply(this.faults.writeError
          ? repairResponse(hex('46 B9 68 00 08 02 00 00 00 16')) : writeReply);
        break;
      case 7:
        assert.equal(this.written, this.code.length);
        this.reply(hex('46 B9 68 00 08 07 54 00 CB 16'));
        break;
      case 4:
        assert.deepEqual(packet, hex('46 B9 6A 00 33 04 00 00 5A A5 FF FF FF 00 FF FF 00 FF FF FF FF FF FF FF FF FF FF FF FF FF FF FF 00 FF 01 6E 3F 60 B9 00 01 FF FF FF FF FF BF BF F7 FE 20 C1 16'));
        this.reply(hex('46 B9 68 00 08 04 54 00 C8 16'));
        break;
      case 0xff:
        assert.deepEqual(packet, hex('46 B9 6A 00 07 FF 01 70 16'));
        break;
      default:
        assert.fail(`Unexpected command ${command}`);
    }
  }
}

async function exercise(image, faults = {}, overrides = {}) {
  const port = new FakePort(image, faults);
  const control = new AbortController();
  const stages = [];
  const steps = [];
  const job = flashStc8g(port, image, {
    signal: control.signal,
    allowEepromErase: true,
    onStage: stage => stages.push(stage),
    onProgress: written => steps.push(written),
    ...overrides
  });
  return { port, control, stages, steps, job };
}

if (require.main === module) (async () => {
  const tiny = parseFirmware(tinyHex);
  assert.deepEqual(Buffer.from(tiny), hex('02 00 04 FF 80 FE'));
  assert.throws(() => parseFirmware(tinyHex + '\n' + hexRecord(8, 0, [0])), /неверная запись/);
  assert.throws(() => parseFirmware(tinyHex.replace(/\n.*/, '')), /вектора|конца/);
  assert.throws(() => parseFirmware(tinyHex.replace(/.$/, '0')), /контрольная сумма/);
  assert.throws(() => parseFirmware([hexRecord(0xfe00, 0, [0]), hexRecord(0, 1, [])].join('\n')), /пределами Flash/);
  assert.throws(() => parseFirmware([hexRecord(0, 0, [2]), hexRecord(0, 0, [3]), hexRecord(0, 1, [])].join('\n')), /перекрывающиеся/);

  const image = process.argv[2] ? parseFirmware(fs.readFileSync(process.argv[2], 'utf8')) : tiny;
  if (process.argv[3]) assert.deepEqual(Buffer.from(image), fs.readFileSync(process.argv[3]));
  const success = await exercise(image, { cropped: true });
  const result = await success.job;
  assert.deepEqual(success.port.opens, [2400, 19200]);
  assert.equal(success.port.closes, 2);
  assert.deepEqual(success.stages, ['power', 'calibrate', 'erase', 'write', 'finish']);
  assert.equal(result.uid, 'F764CA690A8CA2');
  assert.equal(success.steps.at(-1), result.blocks);
  assert.equal(success.port.commands.at(-1), 0xff);

  for (const [faults, options, message] of [
    [{ model: true }, {}, /F764/],
    [{ watchdog: true }, {}, /watchdog/],
    [{}, { allowEepromErase: false }, /EEPROM/]
  ]) {
    const denied = await exercise(tiny, faults, options);
    await assert.rejects(denied.job, message);
    assert.equal(denied.port.commands.length, 0);
    assert.equal(denied.port.closes, 1);
  }

  const broken = await exercise(tiny, { writeError: true });
  await assert.rejects(broken.job, /0x22/);
  assert.equal(broken.port.closes, 2);
  assert.equal(broken.port.commands.at(-1), 0x22);

  const cancelled = await exercise(tiny, { silent: true });
  cancelled.control.abort();
  await assert.rejects(cancelled.job, { name: 'AbortError' });
  assert.equal(cancelled.port.closes, 1);
  assert.equal(cancelled.port.commands.length, 0);
  console.log(`OK Web ISP: Intel HEX, ${result.blocks} confirmed blocks, recorded STC frames, EEPROM and target checks, write failure and cancellation`);
})().catch(error => { console.error(error); process.exitCode = 1; });

module.exports = { FakePort, parseFirmware, flashStc8g, tinyHex };
