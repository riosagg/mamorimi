import { ESPLoader, Transport } from "esptool-js";
import md5 from "js-md5";

import { blankDigest, FLASH_LIMIT, planInstallation, SECTOR_SIZE, TABLE_OFFSET } from "./flash-layout.js";
import { loadRelease, ramImage, TARGETS } from "./firmware.js";
import { authorizeLabel, InstallError, openLabel, parseProvisionerLine } from "./protocol.js";

const BAUDRATE = 115200;
const RAM_BLOCK = 0x400;
const TERMINAL = { clean() {}, write() {}, writeLine() {} };
const delay = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

class InstallerTransport extends Transport {
  write(data) {
    return writeBytes(this.device, this.slipWriter(data));
  }
}

async function waitForLine(session, parse, timeout, message) {
  const decoder = new TextDecoder();
  const until = performance.now() + timeout;
  let partial = "";
  do {
    const data = session.transport.peek();
    session.transport.flushInput();
    if (data.length) {
      const lines = (partial + decoder.decode(data, { stream: true })).split("\n");
      partial = lines.pop().slice(-1024);
      for (const line of lines) {
        const result = parse(line.trim());
        if (result) return result;
      }
    }
    if (!session.transport.device.readable) break;
    await delay(25);
  } while (performance.now() < until);
  throw new InstallError(message);
}

async function writeBytes(port, data) {
  if (!port.writable) throw new InstallError("USB 接続が切れました。基板をつなぎ直してください。");
  const writer = port.writable.getWriter();
  try {
    await writer.write(data);
  } finally {
    writer.releaseLock();
  }
}

async function runProvisioner(loader, release, target) {
  const { segments, entry } = ramImage(release.provisioner, target.id);
  for (const { data, address } of segments) {
    await loader.memBegin(data.length, Math.ceil(data.length / RAM_BLOCK), RAM_BLOCK, address);
    for (let i = 0; i * RAM_BLOCK < data.length; i++) {
      await loader.memBlock(data.subarray(i * RAM_BLOCK, (i + 1) * RAM_BLOCK), i);
    }
  }
  await loader.memFinish(entry);
}

async function assertBlank(loader, ranges) {
  for (const { offset, size } of ranges) {
    if (await loader.flashMd5sum(offset, size) !== blankDigest(size)) {
      throw new InstallError("新しく使う範囲に既存データがあります。この基板には書き込めません。");
    }
  }
}

async function resetToFirmware(session) {
  session.transport.flushInput();
  await session.transport.setDTR(false);
  await session.loader.after("hard_reset", false);
}

function firmwareStatus(line) {
  if (line.includes("Wi-Fi setup available on device AP at http://192.168.4.1/")) return "setup";
  if (line.includes("Wi-Fi settings restored from encrypted NVS")) return "configured";
  if (line.includes("Encrypted Wi-Fi storage unavailable")) {
    throw new InstallError("基板を起動しましたが、暗号化された Wi-Fi 設定領域を開けませんでした。");
  }
  return null;
}

export async function installBoard(port, { progress, confirm }) {
  let session;
  let finished = false;

  async function connect(stub, expected) {
    const transport = new InstallerTransport(port, false);
    const loader = new ESPLoader({ transport, baudrate: BAUDRATE, romBaudrate: BAUDRATE, terminal: TERMINAL });
    session = { loader, transport };
    try {
      await loader.detectChip("default_reset", 4);
    } catch {
      throw new InstallError("基板と通信できません。USB ケーブルを確認してください。必要に応じて BOOT を押しながら RESET を押し、接続し直してください。");
    }
    const model = loader.chip?.CHIP_NAME;
    const target = TARGETS[model];
    if (!target || loader.IS_STUB) throw new InstallError("対応する ESP32-C3 または ESP32-S3 を接続してください。");
    const security = await loader.getSecurityInfo();
    const flashEncrypted = security.flashCryptCnt.toString(2).replace(/0/g, "").length % 2 !== 0;
    if (security.chipId !== target.id || flashEncrypted || security.parsedFlags.SECURE_BOOT_EN ||
        security.parsedFlags.SECURE_DOWNLOAD_ENABLE) {
      throw new InstallError("この基板には既存のセキュリティ設定があります。対応する別の基板を使用してください。");
    }
    const mac = await loader.chip.readMac(loader);
    if (expected && (expected.model !== model || expected.mac !== mac)) {
      throw new InstallError("接続された基板が途中で変わりました。最初からやり直してください。");
    }
    if (stub) {
      await loader.chip.postConnect?.(loader);
      await loader.runStub();
      if (!loader.IS_STUB) throw new InstallError("この基板の書き込みモードを開始できません。");
    }
    return { model, target, mac, loader };
  }

  async function disconnect() {
    if (port.readable || port.writable) await session.transport.disconnect();
    session = null;
  }

  try {
    progress("基板を確認しています。");
    const board = await connect(true);
    const size = await board.loader.detectFlashSize();
    if (!size || board.loader.flashSizeBytes(size) < FLASH_LIMIT) {
      throw new InstallError("4 MB 以上のフラッシュを搭載した対応基板が必要です。");
    }
    const release = await loadRelease(board.target);
    const existing = await board.loader.readFlash(TABLE_OFFSET, SECTOR_SIZE);
    const plan = planInstallation(existing, release);
    await assertBlank(board.loader, plan.blankRanges);
    const wifiIsBlank = await board.loader.flashMd5sum(plan.wifi.offset, plan.wifi.size) === blankDigest(plan.wifi.size);
    await disconnect();

    progress("機器固有の設定を確認しています。");
    const ram = await connect(false, board);
    await runProvisioner(ram.loader, release, ram.target);
    const status = await waitForLine(session, (line) => {
      const result = parseProvisionerLine(line);
      return result?.ticket ? result : null;
    }, 12000, "基板の初回設定プログラムを開始できませんでした。");
    if (status.initialize && !wifiIsBlank) {
      throw new InstallError("Wi-Fi 設定の保存領域に既存データがあります。この基板に新しい鍵は設定できません。");
    }
    if (!(await confirm({ model: board.model, initialize: status.initialize, slot: status.slot }))) return null;

    progress("基板専用の QR と管理コードを準備しています。");
    const authorization = await authorizeLabel(status);
    await writeBytes(port, new TextEncoder().encode(authorization.command));
    const sealed = await waitForLine(session, (line) => parseProvisionerLine(line)?.envelope,
      15000, "基板専用の設定情報を受け取れませんでした。");
    const label = await openLabel(authorization.privateKey, sealed, status.ticket);
    await disconnect();

    progress("ファームウェアを書き込んでいます。");
    const writer = await connect(true, board);
    if (await writer.loader.flashMd5sum(TABLE_OFFSET, SECTOR_SIZE) !== md5(existing)) {
      throw new InstallError("基板の保存領域が途中で変わりました。最初から確認し直してください。");
    }
    await assertBlank(writer.loader, plan.blankRanges);
    await writer.loader.writeFlash({
      fileArray: plan.files,
      flashMode: "keep",
      flashFreq: "keep",
      flashSize: "keep",
      eraseAll: false,
      compress: true,
      calculateMD5Hash: (bytes) => md5(bytes),
      reportProgress: (index, written, total) => {
        const fraction = (index + written / total) / plan.files.length;
        progress("ファームウェアを書き込んでいます。", fraction);
      },
    });
    for (const file of plan.files) {
      if (await writer.loader.flashMd5sum(file.address, file.data.length) !== md5(file.data)) {
        throw new InstallError("書き込んだデータの照合に失敗しました。接続し直して再試行してください。");
      }
    }

    progress("基板を再起動して、設定画面の起動を確認しています。");
    await resetToFirmware(session);
    const boot = await waitForLine(session, firmwareStatus, 25000,
      "書き込みは照合できましたが、基板の起動を確認できませんでした。電源と USB 接続を確認して再試行してください。");
    finished = true;
    return { ...label, model: board.model, boot };
  } finally {
    if (session) {
      if (!finished && port.writable) await resetToFirmware(session).catch(() => {});
      await disconnect().catch(() => {});
    }
  }
}
