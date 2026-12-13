'use strict';

// STC8G serial ISP framing and commands, checked against stcgal 1.10.
const ISP_MODEL = 0xf764;
const ISP_CODE_LIMIT = 65024;
const ISP_SYNC_BAUD = 2400;
const ISP_PROGRAM_BAUD = 19200;
const ISP_CLOCK = 24000000;
const ISP_BLOCK = 64;
const ISP_PAGE = 512;

function parseFirmware(source) {
  const bytes = new Uint8Array(ISP_CODE_LIMIT).fill(0xff);
  const occupied = new Uint8Array(bytes.length);
  let start = 0;
  let end = 0;
  let eof = false;
  const lines = source.trim().split(/\r?\n/);
  for (const [index, text] of lines.entries()) {
    const line = text.trim();
    if (!line) continue;
    const fail = message => { throw new Error(`Строка ${index + 1} HEX · ${message}.`); };
    if (eof || !/^:(?:[\da-f]{2}){5,260}$/i.test(line)) fail('неверная запись');
    const record = Uint8Array.from(line.slice(1).match(/../g), pair => parseInt(pair, 16));
    const [size, high, low, type] = record;
    if (record.length !== size + 5 || (record.reduce((sum, byte) => sum + byte, 0) & 255))
      fail('неверная длина или контрольная сумма');
    const offset = high * 256 + low;
    const data = record.subarray(4, 4 + size);
    if (type === 0) {
      const address = start + offset;
      if (offset + size > 65536 || address + size > bytes.length) fail('адрес за пределами Flash');
      for (let i = 0; i < size; ++i) {
        if (occupied[address + i] && bytes[address + i] !== data[i]) fail('перекрывающиеся записи');
        occupied[address + i] = 1;
        bytes[address + i] = data[i];
      }
      if (size) end = Math.max(end, address + size);
    } else if (type === 1 && !size && !offset) {
      eof = true;
    } else if ((type === 2 || type === 4) && size === 2 && !offset) {
      start = (data[0] * 256 + data[1]) * (type === 2 ? 16 : 65536);
    } else if (!((type === 3 || type === 5) && size === 4 && !offset)) {
      fail('неподдерживаемый тип записи');
    }
  }
  const resetAddress = bytes[1] * 256 + bytes[2];
  if (!eof || !occupied[0] || !occupied[1] || !occupied[2] || bytes[0] !== 2 || !occupied[resetAddress])
    throw new Error('В HEX нет конца файла или корректного вектора сброса SDCC.');
  return bytes.slice(0, end);
}

function ispChecksum(bytes) {
  return bytes.reduce((sum, byte) => sum + byte, 0) & 0xffff;
}

function ispPacket(payload, padding = 0) {
  const length = payload.length + 6;
  const packet = new Uint8Array(length + 2 + padding);
  packet.set([0x46, 0xb9, 0x6a, length >> 8, length & 255]);
  packet.set(payload, 5);
  const tail = length + 2 - 3;
  const checksum = ispChecksum(packet.subarray(2, tail));
  packet.set([checksum >> 8, checksum & 255, 0x16], tail);
  packet.fill(0x66, length + 2);
  return packet;
}

class IspSerial {
  constructor(port, signal) {
    this.port = port;
    this.signal = signal;
    this.opened = false;
    this.buffer = [];
  }

  async open(baudRate, parity = 'even') {
    this.signal.throwIfAborted();
    await this.port.open({ baudRate, dataBits: 8, stopBits: 1, parity, flowControl: 'none' });
    this.opened = true;
    this.stopping = false;
    this.failure = null;
    this.buffer = [];
    this.reader = this.port.readable.getReader();
    this.writer = this.port.writable.getWriter();
    this.readTask = this.read();
  }

  async read() {
    try {
      while (!this.stopping) {
        const { value, done } = await this.reader.read();
        if (done) break;
        this.buffer = this.buffer.concat(Array.from(value)).slice(-1024);
        this.wake?.();
      }
      if (!this.stopping) this.failure = new Error('Адаптер отключён.');
    } catch (error) {
      this.failure = error;
    } finally {
      this.wake?.();
    }
  }

  clear() { this.buffer.length = 0; }

  // The status packet can start at the direction byte on some bootloaders.
  takePacket() {
    while (this.buffer.length >= 3) {
      const full = this.buffer[0] === 0x46 && this.buffer[1] === 0xb9 && this.buffer[2] === 0x68;
      if (!full && this.buffer[0] !== 0x68) {
        this.buffer.shift();
        continue;
      }
      const header = full ? 2 : 0;
      if (this.buffer.length < header + 3) return null;
      const length = 256 * this.buffer[header + 1] + this.buffer[header + 2];
      if (length >= 7 && length <= 256) {
        if (this.buffer.length < header + length) return null;
        const tail = header + length - 3;
        const checksum = 256 * this.buffer[tail] + this.buffer[tail + 1];
        if (this.buffer[tail + 2] === 0x16 && ispChecksum(this.buffer.slice(header, tail)) === checksum) {
          const payload = this.buffer.slice(header + 3, tail);
          this.buffer.splice(0, header + length);
          return Uint8Array.from(payload);
        }
      }
      this.buffer.shift();
    }
    return null;
  }

  waitForBytes(milliseconds) {
    return new Promise(resolve => {
      const wake = () => {
        clearTimeout(timer);
        this.signal.removeEventListener('abort', wake);
        this.wake = null;
        resolve();
      };
      const timer = setTimeout(wake, milliseconds);
      this.wake = wake;
      this.signal.addEventListener('abort', wake, { once: true });
      if (this.signal.aborted) wake();
    });
  }

  async receive(timeout, pulse, ignoreStatus = false) {
    const deadline = performance.now() + timeout;
    while (performance.now() < deadline) {
      this.signal.throwIfAborted();
      if (this.failure) throw this.failure;
      let packet;
      while ((packet = this.takePacket())) {
        if (!ignoreStatus || packet[0] !== 0x50) return packet;
      }
      if (pulse !== undefined) {
        await this.send(Uint8Array.of(pulse));
        // Bound probe traffic independently of how USB splits incoming bytes.
        await new Promise(resolve => setTimeout(resolve, 30));
      } else {
        await this.waitForBytes(Math.max(0, deadline - performance.now()));
      }
    }
    throw new Error('Загрузчик не ответил в отведённое время.');
  }

  async send(data) {
    this.signal.throwIfAborted();
    if (this.failure) throw this.failure;
    await this.writer.write(data);
  }

  async close() {
    if (!this.opened) return;
    this.stopping = true;
    this.wake?.();
    try {
      try { await this.reader?.cancel(); } catch { /* The USB device may be gone. */ }
      await this.readTask;
    } finally {
      this.reader?.releaseLock();
      this.writer?.releaseLock();
      this.reader = this.writer = this.readTask = undefined;
      await this.port.close();
      this.opened = false;
    }
  }
}

function readIspTarget(packet) {
  const magic = (packet[20] << 8) | packet[21];
  if (packet[0] !== 0x50 || packet.length < 40 || magic !== ISP_MODEL)
    throw new Error('Ожидался загрузчик STC8G2K64S4 (F764).');
  if (packet[17] < 0x72 || packet[17] > 0x79)
    throw new Error('Поддерживается загрузчик STC8G версии 7.2–7.9.');
  const options = Uint8Array.of(packet[9], packet[10], packet[11], packet[15], packet[16]);
  const codeSize = options[4] * 256;
  if (!codeSize || codeSize > ISP_CODE_LIMIT || codeSize % ISP_PAGE)
    throw new Error('Загрузчик сообщил неподдерживаемое разделение Flash и EEPROM.');
  if (!(options[2] & 0x10) || !(options[3] & 0x20) || (options[1] & 0x40))
    throw new Error('Проверьте настройки ISP. Для PD-3050 нужны P5.4 в режиме GPIO, выключенный watchdog при старте и штатные выводы UART1.');
  return { options, codeSize, erasesEeprom: Boolean(options[0] & 2) };
}

async function expectIsp(serial, request, response, minimum = response.length) {
  await serial.send(ispPacket(request));
  const answer = await serial.receive(5000);
  if (answer.length < minimum || response.some((byte, index) => byte !== answer[index]))
    throw new Error(`Загрузчик не подтвердил команду 0x${request[0].toString(16).padStart(2, '0')}.`);
  return answer;
}

async function calibrateIsp(serial) {
  async function measure(settings, padding) {
    serial.clear();
    await serial.send(ispPacket([0, settings.length / 2, ...settings], padding));
    const answer = await serial.receive(1800, 0xfe, true);
    if (answer.length !== settings.length + 2 || answer[0] !== 0 || answer[1] !== settings.length / 2)
      throw new Error('Загрузчик вернул неверные данные калибровки.');
    return settings.filter((_, index) => index % 2 === 0)
      .map((_, index) => answer[2 + index * 2] * 256 + answer[3 + index * 2]);
  }

  // This board needs both endpoints of the lower IRC range for 24 MHz.
  const coarse = [0, 0, 0x80, 0, 0x80, 0, 0xff, 0, 0xff, 0];
  const counts = await measure(coarse, 12);
  const desired = ISP_CLOCK / ISP_SYNC_BAUD;
  let center;
  for (let i = 0; i < 4; i += 2) {
    if (counts[i] <= desired && desired <= counts[i + 1] && counts[i] < counts[i + 1]) {
      center = Math.round(coarse[i * 2] + (desired - counts[i]) *
        (coarse[(i + 1) * 2] - coarse[i * 2]) / (counts[i + 1] - counts[i]));
      break;
    }
  }
  if (center === undefined || center < 6 || center > 250)
    throw new Error('Не найден делитель 1 для частоты 24 МГц.');
  const samples = Array.from({ length: 12 }, (_, i) => center - 6 + i);
  const fine = await measure(samples.flatMap(trim => [trim, 0]), 19);
  const best = fine.reduce((index, count, i) =>
    Math.abs(count - desired) < Math.abs(fine[index] - desired) ? i : index, 0);
  if (Math.abs(fine[best] - desired) > desired / 100)
    throw new Error('Калибровка отклонилась от 24 МГц больше чем на 1%.');
  return { trim: samples[best], frequency: fine[best] * ISP_SYNC_BAUD };
}

function ispOptions(options, calibration) {
  const data = new Uint8Array(40).fill(0xff);
  data[3] = data[6] = data[22] = 0;
  new DataView(data.buffer).setUint32(24, calibration.frequency);
  data.set([calibration.trim, 0, 1], 28);
  data[32] = options[0];
  data.set(options.subarray(1), 36);
  return [4, 0, 0, 0x5a, 0xa5, ...data];
}

async function flashStc8g(port, image, { signal, allowEepromErase, onStage, onProgress }) {
  const serial = new IspSerial(port, signal);
  const length = Math.ceil(image.length / ISP_PAGE) * ISP_PAGE;
  if (!image.length || length > ISP_CODE_LIMIT) throw new Error('Некорректный размер прошивки.');
  const padded = new Uint8Array(length).fill(0xff);
  padded.set(image);
  const blocks = padded.length / ISP_BLOCK;
  let failed = false;
  try {
    await serial.open(ISP_SYNC_BAUD);
    onStage('power');
    let status = await serial.receive(90000, 0x7f);
    if (status[0] === 0x80) {
      await serial.send(ispPacket([0x80]));
      status = await serial.receive(5000, 0x7f);
    }
    const target = readIspTarget(status);
    if (padded.length > target.codeSize) throw new Error('Прошивка превышает размер области кода МК.');
    if (target.erasesEeprom && !allowEepromErase)
      throw new Error('В МК включено стирание внутренней EEPROM. Для записи требуется согласие.');
    onStage('calibrate');
    const calibration = await calibrateIsp(serial);
    const options = ispOptions(target.options, calibration);
    const baudReload = Math.round(65536 - ISP_CLOCK / (4 * ISP_PROGRAM_BAUD));
    await expectIsp(serial, [1, 0, 0, baudReload >> 8, baudReload & 255, 0, calibration.trim, 0x98], [1]);
    await serial.close();
    await serial.open(ISP_PROGRAM_BAUD);
    await expectIsp(serial, [5, 0, 0, 0x5a, 0xa5], [5]);
    signal.throwIfAborted();

    onStage('erase');
    const erased = await expectIsp(serial, [3, 0, 0, 0x5a, 0xa5], [3, 0xf7, 0x64], 8);
    onStage('write');
    onProgress(0, blocks);
    for (let offset = 0; offset < padded.length; offset += ISP_BLOCK) {
      const block = padded.subarray(offset, offset + ISP_BLOCK);
      const command = offset ? 2 : 0x22;
      await expectIsp(serial, [command, offset >> 8, offset & 255, 0x5a, 0xa5, ...block], [2, 0x54]);
      onProgress(offset / ISP_BLOCK + 1, blocks);
    }
    onStage('finish');
    await expectIsp(serial, [7, 0, 0, 0x5a, 0xa5], [7, 0x54]);
    await expectIsp(serial, options, [4, 0x54]);
    await serial.send(ispPacket([0xff]));
    // Keep the port open until the reset frame has had time to leave the USB UART.
    await new Promise(resolve => setTimeout(resolve, 60));
    return { blocks, uid: Array.from(erased.subarray(1, 8), byte => byte.toString(16).padStart(2, '0')).join('').toUpperCase() };
  } catch (error) {
    failed = true;
    throw error;
  } finally {
    try { await serial.close(); }
    catch (error) { if (!failed) throw error; }
  }
}
