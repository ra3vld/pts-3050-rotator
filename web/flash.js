'use strict';

function setupFirmwareUpdater(onBusyChanged) {
  const form = document.getElementById('firmware-form');
  const file = document.getElementById('firmware-file');
  const release = document.getElementById('firmware-release');
  const selectRelease = document.getElementById('firmware-select-release');
  const download = document.getElementById('firmware-download');
  const choice = document.getElementById('firmware-choice');
  const info = document.getElementById('firmware-info');
  const hardware = document.getElementById('firmware-hardware');
  const eeprom = document.getElementById('firmware-eeprom');
  const start = document.getElementById('firmware-start');
  const cancel = document.getElementById('firmware-cancel');
  const status = document.getElementById('firmware-status');
  const progress = document.getElementById('firmware-progress');
  const counters = document.getElementById('firmware-counts');
  const supported = window.isSecureContext && Boolean(navigator.serial) && Boolean(window.crypto?.subtle);
  let ready = false;
  let image = null;
  let fileVersion = 0;
  let controller = null;
  let startedErasing = false;
  release.hidden = !choice.options[0].dataset.sha256;
  if (location.hash === '#firmware') form.closest('details').open = true;

  function notify(text, error = false) {
    status.textContent = text;
    status.dataset.error = String(error);
  }

  function render(available = ready) {
    ready = available;
    file.disabled = hardware.disabled = eeprom.disabled = Boolean(controller) || !supported;
    selectRelease.disabled = file.disabled;
    choice.disabled = file.disabled;
    start.disabled = !supported || !ready || Boolean(controller) || !image || !hardware.checked;
    start.title = ready ? '' : 'Сначала отключите UART в панели.';
    cancel.disabled = !controller || startedErasing;
    cancel.hidden = !controller || startedErasing;
  }

  function showStage(stage) {
    if (stage === 'erase') startedErasing = true;
    const labels = {
      power: 'Подайте питание на PD-3050. Адаптер USB–UART оставьте подключённым.',
      calibrate: 'Найден STC8G2K64S4. Настройка загрузчика на 24 МГц…',
      erase: 'Стирание Flash. Оставьте питание включённым.',
      write: 'Запись Flash. Оставьте питание включённым.',
      finish: 'Загрузчик завершает запись и сохраняет настройки…'
    };
    notify(labels[stage]);
    render();
  }

  async function loadImage(name, readBytes, expectedHash) {
    const version = ++fileVersion;
    image = null;
    info.textContent = '';
    progress.hidden = counters.hidden = true;
    render();
    if (!readBytes) {
      notify('');
      return;
    }
    notify('Проверка Intel HEX…');
    try {
      const bytes = await readBytes();
      if (bytes.byteLength > 1048576) throw new Error('Файл Intel HEX превышает 1 МиБ.');
      const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
      const hash = Array.from(digest, byte => byte.toString(16).padStart(2, '0')).join('');
      if (expectedHash && hash !== expectedHash) throw new Error('SHA-256 образа с сайта не совпадает. Обновите страницу и повторите выбор.');
      const parsed = parseFirmware(new TextDecoder('utf-8', { fatal: true }).decode(bytes));
      if (fileVersion !== version) return;
      image = parsed;
      info.textContent = `${name} · ${image.length} байт кода · SHA-256 HEX ${hash}`;
      notify('Образ проверен.');
    } catch (error) {
      if (fileVersion === version) notify(error.message, true);
    } finally {
      render();
    }
  }

  file.addEventListener('change', () => {
    const selected = file.files[0];
    loadImage(selected?.name, selected && (() => {
      if (selected.size > 1048576) throw new Error('Файл Intel HEX превышает 1 МиБ.');
      return selected.arrayBuffer();
    }));
  });

  selectRelease.addEventListener('click', () => {
    file.value = '';
    const selected = choice.selectedOptions[0];
    loadImage(selected.value, async () => {
      const response = await fetch(download.href);
      if (!response.ok) throw new Error(`Не удалось загрузить HEX с сайта (${response.status}).`);
      return response.arrayBuffer();
    }, selected.dataset.sha256);
  });
  choice.addEventListener('change', () => {
    ++fileVersion;
    image = null;
    file.value = '';
    info.textContent = '';
    notify('');
    progress.hidden = counters.hidden = true;
    download.href = './firmware/' + choice.value;
    render();
  });

  function warnBeforeUnload(event) {
    event.preventDefault();
    event.returnValue = '';
  }

  form.addEventListener('submit', async event => {
    event.preventDefault();
    if (start.disabled) return;
    const active = new AbortController();
    const firmwareImage = image;
    const allowEepromErase = eeprom.checked;
    controller = active;
    startedErasing = false;
    progress.hidden = counters.hidden = true;
    onBusyChanged();
    render();
    try {
      notify('Выберите адаптер USB–UART, подключённый к J6.');
      const port = await navigator.serial.requestPort();
      window.addEventListener('beforeunload', warnBeforeUnload);
      const result = await flashStc8g(port, firmwareImage, {
        signal: active.signal,
        allowEepromErase,
        onStage: showStage,
        onProgress(written, total) {
          progress.max = total;
          progress.value = written;
          counters.textContent = `${written} из ${total} блоков`;
          progress.hidden = counters.hidden = false;
        }
      });
      notify(`Загрузчик подтвердил ${result.blocks} блоков. Команда перезапуска отправлена. UID ${result.uid}.`);
    } catch (error) {
      if (active.signal.aborted || error.name === 'NotFoundError') {
        notify('Прошивка отменена до стирания.');
      } else {
        const retry = startedErasing ? ' Переведите плату обратно в ISP и повторите запись.' : '';
        notify(error.message + retry, true);
      }
    } finally {
      window.removeEventListener('beforeunload', warnBeforeUnload);
      controller = null;
      startedErasing = false;
      onBusyChanged();
      render();
    }
  });

  cancel.addEventListener('click', () => {
    if (!startedErasing) controller?.abort();
  });
  hardware.addEventListener('change', () => render());
  if (!supported) notify('Для прошивки откройте панель в настольном браузере с Web Serial.', true);
  render();
  return { get busy() { return Boolean(controller); }, render };
}
