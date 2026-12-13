'use strict';

// Present the UART borrowed from the controller as a Web Serial-shaped port.
class ControllerIspPort {
  constructor(request, pollInterval = 35) {
    this.request = request;
    this.pollInterval = pollInterval;
    this.tail = Promise.resolve();
  }

  async acquire(peer = '') {
    this.token = (await this.request(peer ? `open ${peer}` : 'open')).trim();
    if (!/^[0-9a-f]{8}$/.test(this.token)) throw new Error('Пульт вернул неверный номер сеанса.');
  }

  async release() {
    if (this.readable) await this.close();
    if (!this.token) return;
    const token = this.token;
    this.token = null;
    await this.request(`close ${token}`);
  }

  async open({ baudRate, parity, dataBits, stopBits }) {
    if (!this.token || parity !== 'even' || dataBits !== 8 || stopBits !== 1)
      throw new Error('Неверный режим UART для ISP.');
    const deadline = performance.now() + 1500;
    for (;;) {
      const result = await this.request(`baud ${this.token} ${baudRate}`);
      if (!result) break;
      if (result !== 'wait' || performance.now() >= deadline)
        throw new Error('Пульт не смог переключить скорость UART.');
      await new Promise(resolve => setTimeout(resolve, this.pollInterval));
    }
    this.running = true;
    this.readable = new ReadableStream({
      start: rx => { this.rx = rx; },
      cancel: () => { this.running = false; clearTimeout(this.timer); }
    });
    this.writable = new WritableStream({
      write: data => this.exchange(Array.from(data, byte => byte.toString(16).padStart(2, '0')).join(''))
    });
    this.schedule();
  }

  schedule() {
    if (!this.running) return;
    this.timer = setTimeout(async () => {
      try { await this.exchange(''); } catch { /* The read stream reports the same error. */ }
      this.schedule();
    }, this.pollInterval);
  }

  exchange(bytes) {
    const operation = this.tail.then(async () => {
      if (!this.running) {
        if (bytes) throw new Error('Сеанс UART закрыт.');
        return;
      }
      try {
        const data = await this.request(`io ${this.token}${bytes ? ' ' + bytes : ''}`);
        if (data.length > 256 || !/^(?:[0-9a-f]{2})*$/.test(data)) throw new Error('Неверный ответ UART.');
        if (this.running && data) this.rx.enqueue(Uint8Array.from(data.match(/../g), byte => parseInt(byte, 16)));
      } catch (error) {
        if (this.running) this.rx.error(error);
        this.running = false;
        throw error;
      }
    });
    this.tail = operation.catch(() => {});
    return operation;
  }

  // ISP changes baud between detection and writing. Keep ownership across that change.
  async close() {
    this.running = false;
    clearTimeout(this.timer);
    await this.tail;
    this.readable = this.writable = null;
  }
}
