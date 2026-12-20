import { APP_OFFSET, SECTOR_SIZE } from "./flash-layout.js";
import { InstallError, toHex } from "./protocol.js";

export const TARGETS = Object.freeze({
  "ESP32-C3": { name: "esp32c3", id: 5 },
  "ESP32-S3": { name: "esp32s3", id: 9 },
});

const FILES = Object.freeze({
  bootloader: "bootloader.bin",
  table: "partition-table.bin",
  application: "application.bin",
  provisioner: "provisioner.bin",
});

async function get(url) {
  const response = await fetch(url, { mode: "same-origin", credentials: "omit", cache: "no-store", redirect: "error" });
  if (!response.ok) {
    throw new InstallError("書き込みデータを読み込めません。ページを再読み込みしてやり直してください。");
  }
  return response;
}

export async function loadRelease(target) {
  const prefix = `./firmware/${target.name}/`;
  const manifest = await (await get(prefix + "manifest.json")).json();
  if (manifest.protocol !== 1 || manifest.chip !== target.id) {
    throw new InstallError("この基板向けの書き込みデータが見つかりません。");
  }
  const parts = await Promise.all(Object.entries(FILES).map(async ([name, file]) => {
    const data = new Uint8Array(await (await get(prefix + file)).arrayBuffer());
    const digest = toHex(new Uint8Array(await crypto.subtle.digest("SHA-256", data)));
    if (!data.length || manifest.files?.[file] !== digest) {
      throw new InstallError("配布ファイルの照合に失敗しました。ページを再読み込みしてください。");
    }
    return [name, data];
  }));
  const release = Object.fromEntries(parts);
  if (release.table.length > SECTOR_SIZE || release.application.length > 0x400000 - APP_OFFSET ||
      [release.bootloader, release.application].some((bytes) =>
        bytes.length < 24 || bytes[0] !== 0xe9 || new DataView(bytes.buffer).getUint16(12, true) !== target.id)) {
    throw new InstallError("書き込みデータの形式が基板に合いません。");
  }
  return release;
}

export function ramImage(data, chip) {
  const damaged = new InstallError("初回設定プログラムの形式が正しくありません。");
  if (data.length < 24 || data[0] !== 0xe9 || data[1] < 1 || data[1] > 16) throw damaged;
  const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
  if (view.getUint16(12, true) !== chip) throw damaged;
  const entry = view.getUint32(4, true);
  const segments = [];
  const ranges = [[0x3fc80000, 0x3fd00000], [0x40370000, 0x40400000], [0x50000000, 0x50004000],
    [0x600fe000, 0x60100000]];
  let cursor = 24;
  for (let index = 0; index < data[1]; index++) {
    if (cursor + 8 > data.length) throw damaged;
    const address = view.getUint32(cursor, true);
    const length = view.getUint32(cursor + 4, true);
    cursor += 8;
    if (!length || cursor + length > data.length ||
        !ranges.some(([from, to]) => address >= from && address + length <= to)) throw damaged;
    segments.push({ address, data: data.subarray(cursor, cursor + length) });
    cursor += length;
  }
  if (entry < 0x40370000 || entry >= 0x40400000 ||
      !segments.some(({ address, data }) => entry >= address && entry < address + data.length)) throw damaged;
  return { entry, segments };
}
