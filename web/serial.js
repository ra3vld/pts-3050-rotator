'use strict';

const messages = {
  1: 'Плата отклонила значение.',
  2: 'Операция недоступна в текущем состоянии.',
  3: 'Пуск заблокирован концевиком или неподтверждённым входом.',
  4: 'Выберите активный уровень реле.',
  5: 'Плата не распознала команду.'
};

class DeviceError extends Error {
  constructor(code) {
    super(messages[code] ?? `Ошибка платы ${code}.`);
    this.code = code;
  }
}

function decode(line, command) {
  const error = /^PD1 ERR (\d+)$/.exec(line);
  if (error) throw new DeviceError(Number(error[1]));
  if (command === 'CLICK') {
    const match = /^PD1 CLICK (\d{1,5})$/.exec(line);
    if (!match || Number(match[1]) > 65000)
      throw new Error('Плата вернула некорректную длину хода по концевику.');
    return { line, clickSteps: Number(match[1]) };
  }
  if (command === 'REPORT') {
    if (!/^PD1 REPORT(?: [0-6] [0-3](?: [0-9A-F]{6}){2}){2}$/.test(line))
      throw new Error('Плата вернула некорректный отчёт о ходе.');
    const fields = line.split(' ').slice(2);
    const axisReport = offset => ({
      reason: Number(fields[offset]),
      contacts: Number(fields[offset + 1]),
      sent: parseInt(fields[offset + 2], 16),
      total: parseInt(fields[offset + 3], 16)
    });
    const report = [axisReport(0), axisReport(4)];
    if (report.some(axis => axis.sent > axis.total || axis.total > 1040000))
      throw new Error('Счётчики хода выходят за пределы протокола.');
    return { line, report };
  }
  const live = command === 'LIVE' || command.startsWith('ZERO ');
  const schema = live ? /^PD1 LIVE(?: \d+){9}(?: [0-9A-F]{8}){2}$/ : /^PD1 OK(?: \d+){9}$/;
  if (!schema.test(line)) throw new Error('Плата вернула некорректный ответ.');
  const fields = line.split(' ').slice(2);
  const [division, speed, duty, raw, valid, active, moving, relayMode, relayOn] = fields.slice(0, 9).map(Number);
  if (![1, 2, 4, 8, 16].includes(division) || speed < 1 || speed > 300 || duty < 1 || duty > 70 ||
      raw > 15 || valid > 15 || active > 15 || moving > 3 || relayMode > 2 || relayOn > 1 || (!relayMode && relayOn)) {
    throw new Error('Состояние платы выходит за пределы протокола.');
  }
  const positions = live ? fields.slice(9).map(field => parseInt(field, 16) | 0) : null;
  return { line, positions, state: { division, speed, duty, raw, valid, active, moving, relayMode, relayOn } };
}

class SerialLink {
  constructor(port, onLost) {
    this.port = port;
    this.onLost = onLost;
    this.closed = false;
    this.opened = false;
    this.pending = null;
  }

  async open() {
    await this.port.open({ baudRate: 9600, dataBits: 8, stopBits: 1, parity: 'none', flowControl: 'none' });
    this.opened = true;
    this.writer = this.port.writable.getWriter();
    this.reader = this.port.readable.getReader();
    this.readTask = this.readLines();
    await this.writer.write(new Uint8Array([10]));
  }

  settle(error, line) {
    if (!this.pending) return;
    const pending = this.pending;
    this.pending = null;
    clearTimeout(pending.timer);
    if (error) pending.reject(error);
    else pending.resolve(line);
  }

  async readLines() {
    const decoder = new TextDecoder();
    let buffer = '';
    let overflow = false;
    let failure = new Error('Связь с UART прервана.');
    try {
      while (!this.closed) {
        const { value, done } = await this.reader.read();
        if (done) break;
        for (const character of decoder.decode(value, { stream: true })) {
          if (character === '\n') {
            if (!overflow && buffer.startsWith('PD1 ')) this.settle(null, buffer.trimEnd());
            buffer = '';
            overflow = false;
          } else if (buffer.length >= 128) {
            overflow = true;
          } else if (!overflow) {
            buffer += character;
          }
        }
      }
    } catch (error) {
      failure = error;
    } finally {
      this.reader.releaseLock();
      if (!this.closed) {
        this.settle(failure);
        queueMicrotask(() => { if (!this.closed) this.onLost(failure); });
      }
    }
  }

  async request(command) {
    if (this.closed || !this.writer || this.pending) throw new Error('UART занят или закрыт.');
    const line = await new Promise((resolve, reject) => {
      const pending = { resolve, reject, timer: setTimeout(() => {
        this.settle(new Error('Плата не ответила. Проверьте подключение J6 и версию прошивки.'));
      }, 850) };
      this.pending = pending;
      this.writer.write(new TextEncoder().encode(`PD1 ${command}\n`)).catch(error => {
        if (this.pending === pending) this.settle(error);
      });
    });
    return decode(line, command);
  }

  async close() {
    if (this.closed) return;
    this.closed = true;
    this.settle(new Error('UART закрыт.'));
    try { await this.reader?.cancel(); } catch { /* The port may already be disconnected. */ }
    await this.readTask;
    if (this.writer) {
      try { await this.writer.abort(); } catch { /* Release the writer even after a transport error. */ }
      this.writer.releaseLock();
    }
    if (this.opened) {
      try { await this.port.close(); } catch { /* The adapter may have been removed. */ }
    }
  }
}
