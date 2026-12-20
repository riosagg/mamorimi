import md5 from "js-md5";
import { InstallError } from "./protocol.js";

export const TABLE_OFFSET = 0x8000;
export const SECTOR_SIZE = 0x1000;
export const APP_OFFSET = 0x10000;
export const FLASH_LIMIT = 4 * 1024 * 1024;

const TABLE_SIZE = 0xc00;
const ENTRY_SIZE = 32;
const MIN_WIFI_SIZE = 0x6000;
const INVALID_LAYOUT = "この基板の保存領域を安全に更新できません。対応する別の基板を使用してください。";

function view(data) {
  return new DataView(data.buffer, data.byteOffset, data.byteLength);
}

function requireLayout(valid) {
  if (!valid) throw new InstallError(INVALID_LAYOUT);
}

function noOverlap(entries) {
  const sorted = [...entries].sort((a, b) => a.offset - b.offset);
  return sorted.every((entry, i) => !i || sorted[i - 1].offset + sorted[i - 1].size <= entry.offset);
}

export function parsePartitionTable(bytes) {
  requireLayout(bytes.length >= TABLE_SIZE);
  const table = view(bytes);
  const entries = [];
  for (let start = 0; start + ENTRY_SIZE <= TABLE_SIZE; start += ENTRY_SIZE) {
    const magic = table.getUint16(start, true);
    if (magic === 0xebeb) {
      const stored = bytes.subarray(start + 16, start + 32);
      const calculated = md5.array(bytes.subarray(0, start));
      requireLayout(bytes.subarray(start + 2, start + 16).every((byte) => byte === 0xff) &&
        stored.every((byte, i) => byte === calculated[i]) && noOverlap(entries));
      return entries;
    }
    requireLayout(magic === 0x50aa);
    const name = String.fromCharCode(...bytes.subarray(start + 12, start + 28)).split("\0", 1)[0];
    const offset = table.getUint32(start + 4, true);
    const size = table.getUint32(start + 8, true);
    requireLayout(/^[\w.\-]{1,16}$/.test(name) && !entries.some((entry) => entry.name === name) &&
      offset >= TABLE_OFFSET + SECTOR_SIZE && offset % SECTOR_SIZE === 0 &&
      size > 0 && size % SECTOR_SIZE === 0 && offset + size <= FLASH_LIMIT);
    entries.push({
      name, offset, size, type: bytes[start + 2], subtype: bytes[start + 3],
      flags: table.getUint32(start + 28, true), raw: bytes.slice(start, start + ENTRY_SIZE),
    });
  }
  throw new InstallError(INVALID_LAYOUT);
}

function encodePartitionTable(entries) {
  requireLayout((entries.length + 1) * ENTRY_SIZE <= TABLE_SIZE && noOverlap(entries));
  const table = new Uint8Array(TABLE_SIZE).fill(0xff);
  for (const [i, entry] of entries.entries()) {
    const start = i * ENTRY_SIZE;
    table.set(entry.raw, start);
    view(table).setUint32(start + 8, entry.size, true);
  }
  const end = entries.length * ENTRY_SIZE;
  view(table).setUint16(end, 0xebeb, true);
  table.set(md5.array(table.subarray(0, end)), end + 16);
  return table;
}

function stationStore(entries) {
  const wifi = entries.find(({ name }) => name === "wifi_cfg");
  if (wifi) {
    requireLayout(wifi.type === 1 && wifi.subtype === 2 && wifi.flags === 0 && wifi.size >= MIN_WIFI_SIZE);
  }
  return wifi;
}

function factoryPartition(entries) {
  const apps = entries.filter(({ type }) => type === 0);
  requireLayout(apps.length === 1 && apps[0].subtype === 0 &&
    apps[0].offset === APP_OFFSET && apps[0].flags === 0 &&
    !entries.some(({ type, subtype }) => type === 1 && subtype === 0));
  return apps[0];
}

export function planInstallation(current, release) {
  requireLayout(current.length === SECTOR_SIZE);
  const packaged = parsePartitionTable(release.table);
  const wifi = stationStore(packaged);
  const packagedFactory = factoryPartition(packaged);
  const used = Math.ceil(release.application.length / SECTOR_SIZE) * SECTOR_SIZE;
  requireLayout(wifi && used > 0 && used <= packagedFactory.size &&
    release.bootloader.length > 0 && release.bootloader.length <= TABLE_OFFSET);
  const app = { address: APP_OFFSET, data: release.application };

  if (current.every((byte) => byte === 0xff)) {
    return {
      files: [{ address: 0, data: release.bootloader }, { address: TABLE_OFFSET, data: release.table }, app],
      wifi, blankRanges: [wifi],
    };
  }

  const existing = parsePartitionTable(current);
  const factory = factoryPartition(existing);
  const savedWifi = stationStore(existing);
  const blankRanges = [];
  if (used > factory.size) {
    blankRanges.push({ offset: factory.offset + factory.size, size: used - factory.size });
    factory.size = used;
    requireLayout(noOverlap(existing));
  }
  if (!savedWifi) {
    // The previous G0 table assigned the entire rest of the 4 MiB flash to factory.
    // Only its erased tail can become wifi_cfg; assertBlank checks this before use.
    if (factory.offset + factory.size === FLASH_LIMIT && wifi.offset + wifi.size === FLASH_LIMIT) {
      requireLayout(factory.offset + used <= wifi.offset);
      factory.size = wifi.offset - factory.offset;
    }
    existing.push(wifi);
    blankRanges.push(wifi);
  }
  const files = blankRanges.length ?
    [{ address: TABLE_OFFSET, data: encodePartitionTable(existing) }, app] : [app];
  return { files, wifi: savedWifi ?? wifi, blankRanges };
}

export function blankDigest(size) {
  return md5(new Uint8Array(size).fill(0xff));
}
