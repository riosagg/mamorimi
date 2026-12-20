import { runStorageCheck } from './storage-check.js';

const manifestUrl = new URL('../firmware/manifest.json', import.meta.url);
const models = { esp32c3: 'ESP32-C3', esp32s3: 'ESP32-S3' };
const firmwareRegions = [
  { name: 'bootloader.bin', address: 0, limit: 0x8000 },
  { name: 'partition-table.bin', address: 0x8000, limit: 0x1000 },
  { name: 'mamorimi.bin', address: 0x10000, limit: 0x200000 },
];
const localUpdateRegions = [
  ...firmwareRegions.slice(0, 2),
  { name: 'mamorimi.bin', address: 0x10000, limit: 0x1e0000 },
  { name: 'ota-data-initial.bin', address: 0x21b000, limit: 0x2000,
    digest: '7d2c7ac4888bfd75cd5f56e8d61f69595121183afc81556c876732fd3782c62f' },
];
const sha256Pattern = /^[0-9a-f]{64}$/;
const serialBaud = 115200;
const consolePrefix = 'MAMORIMI_QR ';
const storagePrefix = 'MAMORIMI_STORAGE ';
// Both targets use the same layouts. The blank digests are the ROM/stub MD5
// of erased bytes; the browser never receives configuration partition contents.
const legacyTableMd5 = 'd845cbc34f76d600bd979245058ddbe5';
const protectedTableMd5 = '7ee247624e64fe77e5f6695f102d563f';
const protectedTableDigest = '86e2fd84a49715c99b23c3a8a65078fac312ea1117755bac39c969b37f00974b';
const localUpdateTableMd5 = 'a93d54e4a0b575762206ba720827d751';
const localUpdateTableDigest = 'af9ac4e45130db8d08251ef0ef2a177291c3e9d281821a520f8346e4145ad254';
const otaDataRegion = [0x21b000, 0x2000, '84d04c9d6cc8ef35bf825d51a5277699'];
// Complete public partition tables, including their checksum and padding.
// Each uses only NVS / OTA selection data in the six sectors at 0x9000.
const factoryTableMd5 = new Set([
  '3b828ca8091e009505b92adc75ccfbbf', // Arduino-ESP32 no_ota (observed on C3)
  'a039c66cd3488176037b616b7595fe72', // Arduino-ESP32 default
  '70007348574201233bc0cb17155e9d12', // Arduino-ESP32 huge_app
  '5d61d196adc3dba01928f264eb169be7', // ESP-IDF single factory app
  '9f94bf1e89f37d80f4310d5af19a6e59', // ESP-IDF factory app and two OTA slots
]);
const sectorSize = 0x1000;
const blankSectorMd5 = '6ae59e64850377ee5470c854761551ea';
const storageRegions = {
  legacy: [0x9000, 0x6000, '5c65ae66b72ed07bba39174eb31762ed'],
  secure: [0x210000, 0x8000, '3df7b33399422731e8e5615785c0536d'],
  state:  [0x218000, 0x3000, 'c028e7e88424517078c6d51f4b382996'],
};
const pause = ms => new Promise(resolve => setTimeout(resolve, ms));

export class DeviceError extends Error {
  constructor(reason) {
    super(reason);
    this.reason = reason;
  }
}

export async function loadManifest() {
  const response = await fetch(manifestUrl, { cache: 'no-cache' });
  if (!response.ok) throw new DeviceError('firmwareError');
  const manifest = await response.json();
  const version = manifest.localUpdate ? /^ota-[0-9]{8}-[0-9]{2}$/ : /^usb-[0-9]{8}-[0-9]{2}$/;
  const identified = manifest.localUpdate === undefined
    ? /^[0-9a-f]{40}$/.test(manifest.sourceCommit)
    : typeof manifest.localUpdate === 'boolean' && sha256Pattern.test(manifest.sourceSha256) &&
      version.test(manifest.firmwareVersion);
  if (manifest.version !== 1 || !identified) {
    throw new DeviceError('firmwareError');
  }
  return manifest;
}

async function sha256(bytes) {
  const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
  return [...digest].map(value => value.toString(16).padStart(2, '0')).join('');
}

async function fetchPart(model, file) {
  const response = await fetch(new URL(model + '/' + file.name, manifestUrl));
  if (!response.ok) throw new DeviceError('firmwareError');
  const data = new Uint8Array(await response.arrayBuffer());
  if (data.length !== file.size || await sha256(data) !== file.sha256) throw new DeviceError('firmwareError');
  return data;
}

async function probeImage(model, manifest) {
  const file = manifest.targets?.[model]?.storageCheck;
  if (file?.name !== 'storage-check.bin' || !Number.isInteger(file.size) || file.size <= 0 ||
      file.size > 0x60000 || !sha256Pattern.test(file.sha256)) throw new DeviceError('firmwareError');
  return fetchPart(model, file);
}

async function firmwareFiles(model, manifest) {
  const files = manifest.targets?.[model]?.parts;
  const localUpdate = manifest.localUpdate === true;
  const regions = localUpdate ? localUpdateRegions : firmwareRegions;
  if (!models[model] || !Array.isArray(files) || files.length !== regions.length ||
      files[1]?.sha256 !== (localUpdate ? localUpdateTableDigest : protectedTableDigest)) {
    throw new DeviceError('firmwareError');
  }
  return Promise.all(regions.map(async (region, index) => {
    const file = files[index];
    if (file.name !== region.name || file.address !== region.address ||
        !Number.isInteger(file.size) || file.size <= 0 || file.size > region.limit ||
        (region.digest && (file.size !== region.limit || file.sha256 !== region.digest)) ||
        !sha256Pattern.test(file.sha256)) throw new DeviceError('firmwareError');

    return { data:await fetchPart(model, file), address:region.address, sha256:file.sha256 };
  }));
}

async function onBoardDigest(loader, address, size) {
  const digest = await loader.flashMd5sum(address, size);
  if (!/^[0-9a-f]{32}$/i.test(digest)) throw new DeviceError('storageCheckFailed');
  return digest.toLowerCase();
}

async function blankRegion(loader, [address, size, blankDigest]) {
  return await onBoardDigest(loader, address, size) === blankDigest;
}

async function protectedKey(loader, security) {
  const purpose = security.keyPurposes?.[5];
  if (purpose !== 0 && purpose !== 8) throw new DeviceError('storageKeyIncompatible');
  // BLK0 contains only the public protection bits here. Never read the key block.
  const base = loader.chip.EFUSE_BASE;
  if (!Number.isSafeInteger(base)) throw new DeviceError('storageCheckFailed');
  const write = await loader.readReg(base + 0x2c);
  const read = await loader.readReg(base + 0x30);
  if (!Number.isInteger(write) || !Number.isInteger(read)) throw new DeviceError('storageCheckFailed');
  const keyLocks = (1 << 13) | (1 << 28); // KEY_PURPOSE_5 and BLOCK_KEY5, C3/S3
  const readLocked = !!(read & (1 << 5));
  if (purpose === 8 && readLocked && (write & keyLocks) === keyLocks) return true;
  if (purpose === 0 && !readLocked && !(write & (keyLocks | 1))) return false;
  throw new DeviceError('storageKeyIncompatible');
}

async function storagePlan(loader, hasKey, verdict, targetDigest) {
  // Another firmware can store private data even at the usual partition-table address.
  const digest = await onBoardDigest(loader, 0x8000, 0xc00);
  const currentOta = digest === localUpdateTableMd5;
  const current = digest === protectedTableMd5 || currentOta;
  const targetOta = targetDigest === localUpdateTableDigest;
  if (!targetOta && (currentOta || targetDigest !== protectedTableDigest)) {
    throw new DeviceError(current ? 'storageDowngrade' : 'firmwareError');
  }
  // An existing OTA layout owns these sectors. Legacy layouts may only adopt
  // them if they are blank, so a partial or unrelated install cannot erase data.
  if (targetOta && !currentOta && !await blankRegion(loader, otaDataRegion)) {
    throw new DeviceError('storageOccupied');
  }
  const stateBlank = await blankRegion(loader, storageRegions.state);
  if (factoryTableMd5.has(digest) && !hasKey && ['activation','occupied'].includes(verdict)) {
    if (!stateBlank || !await blankRegion(loader, storageRegions.secure)) throw new DeviceError('storageOccupied');
    const [base, length] = storageRegions.legacy;
    const sectors = [];
    for (let address = base; address < base + length; address += sectorSize) {
      if (await onBoardDigest(loader, address, sectorSize) !== blankSectorMd5) sectors.push(address);
    }
    if (!sectors.length && verdict !== 'activation') throw new DeviceError('storageOccupied');
    return {kind:'factory', digest, sectors};
  }
  // Preserve valid READY and interrupted COPY/PURGE upgrades. The device
  // resumes its own migration; the PC does not interpret private settings.
  if (verdict === 'ready') {
    if (current && hasKey && !stateBlank) return;
    throw new DeviceError('storageOccupied');
  }
  if ((hasKey && verdict !== 'reuse') || (!hasKey && verdict !== 'activation')) throw new DeviceError('storageOccupied');
  if ((!current && !stateBlank) || !await blankRegion(loader, storageRegions.secure)) {
    throw new DeviceError('storageOccupied');
  }
  const legacy = digest === legacyTableMd5;
  if ((hasKey || (!current && !legacy)) && !await blankRegion(loader, storageRegions.legacy)) {
    throw new DeviceError('storageOccupied');
  }
  if (!current && !legacy && !await blankRegion(loader, [0x8000, sectorSize, blankSectorMd5])) return {kind:'replace'};
}

async function eraseFactorySectors(loader, sectors) {
  if (!loader.IS_STUB || loader.ESP_ERASE_REGION !== 0xd1) throw new DeviceError('factoryPrepareFailed');
  for (const address of sectors) {
    const data = new Uint8Array(8);
    const command = new DataView(data.buffer);
    command.setUint32(0, address, true);
    command.setUint32(4, sectorSize, true);
    await loader.checkCommand('erase selected sector', loader.ESP_ERASE_REGION, data);
  }
  if (!await blankRegion(loader, storageRegions.legacy)) throw new DeviceError('factoryPrepareFailed');
}

export async function writeFirmware(port, model, manifest, report, confirmLayout, confirmFactory, {updateOnly = false} = {}) {
  let files, image, loaderModule;
  try {
    [files, image, loaderModule] = await Promise.all([
      firmwareFiles(model, manifest), probeImage(model, manifest),
      import('./vendor/esptool.js'),
    ]);
  } catch {
    throw new DeviceError('firmwareError');
  }

  const { ESPLoader, Transport } = loaderModule;
  const terminal = { clean() {}, write() {}, writeLine() {} };
  let transport, loader;
  const connect = async rom => {
    transport = new Transport(port);
    loader = new ESPLoader({transport, baudrate:rom ? serialBaud : 460800, terminal});
    if (rom) await loader.detectChip('default_reset', 4);
    else await loader.main();
    if (loader.chip.CHIP_NAME !== models[model]) throw new DeviceError('wrongDevice');
    if (loader.secureDownloadMode || (rom && (loader.IS_STUB || loader.syncStubDetected))) throw new DeviceError('protectedDevice');
    const security = await loader.getSecurityInfo();
    const chipId = model === 'esp32c3' ? 5 : 9;
    const encrypted = security.flashCryptCnt.toString(2).replaceAll('0', '').length % 2;
    if (security.chipId !== chipId || encrypted || security.parsedFlags.SECURE_BOOT_EN ||
        security.parsedFlags.SECURE_DOWNLOAD_ENABLE) throw new DeviceError('protectedDevice');
    const mac = await loader.chip.readMac(loader);
    if (typeof mac !== 'string' || !/^(?:[0-9a-f]{2}:){5}[0-9a-f]{2}$/i.test(mac)) throw new DeviceError('storageCheckFailed');
    return {mac, chipId, hasKey:await protectedKey(loader, security)};
  };
  const inspect = async expected => {
    report('detecting');
    const first = await connect(true);
    if (expected && (first.mac !== expected.mac || first.hasKey !== expected.hasKey)) throw new DeviceError('wrongDevice');
    report('storageChecking');
    let verdict;
    try {
      verdict = await runStorageCheck(loader, transport, image, first.chipId);
    } catch { throw new DeviceError('storageCheckFailed'); }
    if (verdict === 'key') throw new DeviceError('storageKeyIncompatible');
    if (!['activation', 'reuse', 'ready', 'occupied'].includes(verdict)) throw new DeviceError('storageCheckFailed');
    // Keep the same selected USB port. Re-enter the ROM and verify its public identity.
    await transport.disconnect();
    const second = await connect(false);
    if (first.mac !== second.mac || first.hasKey !== second.hasKey) throw new DeviceError('wrongDevice');
    const capacity = await loader.detectFlashSize();
    if (!capacity || loader.flashSizeBytes(capacity) < 4 * 1024 * 1024) {
      throw new DeviceError('flashCapacity');
    }
    try {
      return {identity:second, verdict, plan:await storagePlan(loader, second.hasKey, verdict, files[1].sha256)};
    } catch (error) {
      if (error instanceof DeviceError) throw error;
      throw new DeviceError('storageCheckFailed');
    }
  };

  try {
    const {identity, plan, verdict} = await inspect();
    // The update entry point must never fall through to first-install erasure or activation.
    if (updateOnly && (plan || verdict !== 'ready')) throw new DeviceError('storageUpdateOnly');
    if (plan) {
      const sectors = plan.sectors ?? [];
      // Older installers only confirmed a firmware layout change. That consent
      // cannot authorize erasing factory settings.
      const confirm = plan.kind === 'factory' ? confirmFactory : confirmLayout;
      if (typeof confirm !== 'function') throw new DeviceError('storageOccupied');
      const accepted = await confirm({kind:plan.kind, eraseKiB:sectors.length * sectorSize / 1024});
      if (accepted !== true) throw new DeviceError('cancelled');
      if (await loader.chip.readMac(loader) !== identity.mac) throw new DeviceError('wrongDevice');
      if (plan.kind === 'factory') {
        // The user may have left the confirmation open. Recheck the exact
        // scope before erasing; consent applies only to that device and plan.
        const hasKey = await protectedKey(loader, await loader.getSecurityInfo());
        if (hasKey !== identity.hasKey) throw new DeviceError('storageKeyIncompatible');
        const fresh = await storagePlan(loader, hasKey, verdict, files[1].sha256);
        if (fresh?.digest !== plan.digest || fresh.sectors.length !== sectors.length ||
            !sectors.every((address, i) => fresh.sectors[i] === address)) throw new DeviceError('storageCheckFailed');
      }
      if (sectors.length) {
        report('factoryPreparing');
        try {
          await eraseFactorySectors(loader, sectors);
          await transport.disconnect();
          const after = await inspect(identity);
          if (after.verdict !== 'activation' || after.plan?.digest !== plan.digest || after.plan.sectors.length) {
            throw new DeviceError('factoryPrepareFailed');
          }
        } catch (error) {
          if (error.reason === 'wrongDevice') throw error;
          throw new DeviceError('factoryPrepareFailed');
        }
      }
    }

    report('writing', 0);
    const offsets = files.length === 4 ? [0, 4, 6, 70, 72] : [0, 4, 6, 72];
    await loader.writeFlash({
      fileArray: files,
      flashMode: 'keep',
      flashFreq: 'keep',
      flashSize: 'keep',
      eraseAll: false,
      compress: true,
      reportProgress: (index, written, length) => {
        report('writing', Math.round(offsets[index] + written / length * (offsets[index + 1] - offsets[index])));
      },
    });

    report('verifying', 72);
    const totalSize = files.reduce((size, file) => size + file.data.length, 0);
    let checked = 0;
    for (const file of files) {
      const contents = await loader.readFlash(file.address, file.data.length, (_packet, received) => {
        report('verifying', Math.min(99, 72 + Math.round(27 * (checked + received) / totalSize)));
      });
      if (await sha256(contents) !== file.sha256) throw new DeviceError('verificationError');
      checked += file.data.length;
    }
    report('restarting', 100);
    // A native USB port can disappear as the chip resets. The flash is verified by this point.
  } finally {
    if (port.readable) {
      try {
        // Release BOOT and pulse EN. esptool-js 0.7.1 only releases RTS on a hard reset.
        await transport.setDTR(false);
        await transport.setRTS(true);
        await pause(200);
      } catch {
        // Native USB can disconnect during reset.
      } finally {
        await transport.setRTS(false).catch(() => {});
        await transport.disconnect().catch(() => {});
      }
    }
  }
}

function parseBoardInfo(line, includeSetup) {
  if (!line.startsWith(consolePrefix)) return undefined;
  let data;
  try {
    data = JSON.parse(line.slice(consolePrefix.length));
  } catch {
    return undefined;
  }
  if (!data || data.version !== 1 || typeof data.deviceId !== 'string' ||
      !/^[0-9a-f]{12}$/.test(data.deviceId) || !sha256Pattern.test(data.tlsSha256)) return undefined;

  const dashboardUrl = 'https://mamorimi-' + data.deviceId + '.local/';
  if (data.dashboardUrl !== dashboardUrl) return undefined;
  const ip = typeof data.ipUrl === 'string' && /^https:\/\/((?:[0-9]{1,3}\.){3}[0-9]{1,3})\/$/.exec(data.ipUrl);
  const ipUrl = ip && ip[1].split('.').every(part => Number(part) <= 255 && String(Number(part)) === part) ? ip[0] : '';
  const info = { deviceId: data.deviceId, dashboardUrl, ipUrl, tlsSha256: data.tlsSha256, wifiSaved: data.wifiSaved === true };
  if (typeof data.homeConnected === 'boolean') info.homeConnected = data.homeConnected;
  if (includeSetup) {
    if (!/^mamorimi-[0-9A-F]{6}$/.test(data.setupSsid) || !/^[0-9a-f]{32}$/.test(data.setupPassword) ||
        data.directSsid !== 'mamorimi-direct-' + data.deviceId.slice(-6) ||
        !/^[0-9a-f]{16}$/.test(data.directPassword)) return undefined;
    info.setupSsid = data.setupSsid;
    info.setupPassword = data.setupPassword;
    info.directSsid = data.directSsid;
    info.directPassword = data.directPassword;
  }
  return info;
}

function parseStorageState(line) {
  if (!line.startsWith(storagePrefix)) return undefined;
  try {
    const data = JSON.parse(line.slice(storagePrefix.length));
    return data?.version === 1 ? data.state : undefined;
  } catch {
    return undefined;
  }
}

async function queryConsole(port, requestSetup, confirmStorage, waitForIp) {
  const reader = port.readable.getReader();
  const writer = port.writable.getWriter();
  const encoder = new TextEncoder();
  const decoder = new TextDecoder();
  let includeSetup = requestSetup;
  let sending = false;
  let activationSent = false;
  let waitingForAddress;

  const receive = async () => {
    let pending = '';
    while (true) {
      const { done, value } = await reader.read();
      if (done) throw new DeviceError('boardDisconnected');
      const lines = (pending + decoder.decode(value, { stream: true })).split('\n');
      pending = lines.pop();
      if (pending.length > 4096) pending = pending.slice(-4096);
      for (const rawLine of lines) {
        const line = rawLine.trim();
        const storage = parseStorageState(line);
        if (storage === 'recovery_required') throw new DeviceError('storageRecovery');
        if (!activationSent && (storage === 'activation_required' || storage === 'reuse_required')) {
          if (!confirmStorage(storage)) throw new DeviceError('storageDeferred');
          activationSent = true;
          resetTimeout(45000);
          const command = storage === 'reuse_required' ? 'nvs-reuse' : 'nvs-protect';
          await writer.write(encoder.encode('\n' + command + '\n'));
          continue;
        }
        if (line === 'MAMORIMI_QR_ERROR setup_required') {
          includeSetup = false;
          continue;
        }
        const info = parseBoardInfo(line, includeSetup);
        if (!info) continue;
        if (!waitForIp || !info.wifiSaved || info.ipUrl) return info;
        // Keep the same port open while the home router assigns an address after restart.
        if (!waitingForAddress) resetTimeout(15000);
        waitingForAddress = info;
      }
    }
  };

  let poll, timeout, resetTimeout;
  const response = new Promise((resolve, reject) => {
    const send = async () => {
      if (sending) return;
      sending = true;
      try {
        await writer.write(encoder.encode(includeSetup ? '\nqr-setup\n' : '\nqr-info\n'));
      } catch (error) {
        reject(error);
      } finally {
        sending = false;
      }
    };
    poll = setInterval(send, 700);
    resetTimeout = ms => {
      clearTimeout(timeout);
      timeout = setTimeout(() => {
        if (waitingForAddress) resolve(waitingForAddress);
        else reject(new DeviceError('boardTimeout'));
      }, ms);
    };
    resetTimeout(11000);
    void send();
  });

  try {
    return await Promise.race([receive(), response]);
  } finally {
    clearInterval(poll);
    clearTimeout(timeout);
    await reader.cancel().catch(() => {});
    reader.releaseLock();
    writer.releaseLock();
  }
}

export async function readBoard(port, includeSetup, justRestarted = false, confirmStorage = () => false, {waitForIp = false} = {}) {
  if (justRestarted) await pause(550);
  let opened = false;
  try {
    const attempts = justRestarted ? 5 : 1;
    for (let attempt = 0; attempt < attempts; attempt++) {
      try {
        await port.open({ baudRate: serialBaud, bufferSize: 8192 });
        opened = true;
        break;
      } catch (error) {
        if (attempt + 1 === attempts) throw error;
        await pause(600);
      }
    }
    return await queryConsole(port, includeSetup, confirmStorage, waitForIp && !includeSetup);
  } finally {
    if (opened) await port.close().catch(() => {});
  }
}
