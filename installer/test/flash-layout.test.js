import assert from "node:assert/strict";
import { execFileSync } from "node:child_process";
import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { test } from "node:test";
import { fileURLToPath } from "node:url";

import md5 from "js-md5";

import { APP_OFFSET, parsePartitionTable, planInstallation, SECTOR_SIZE, TABLE_OFFSET } from "../src/flash-layout.js";

function table(entries) {
  const bytes = new Uint8Array(SECTOR_SIZE).fill(0xff);
  const view = new DataView(bytes.buffer);
  entries.forEach(([name, type, subtype, address, size], index) => {
    const start = index * 32;
    bytes.fill(0, start, start + 32);
    view.setUint16(start, 0x50aa, true);
    view.setUint8(start + 2, type);
    view.setUint8(start + 3, subtype);
    view.setUint32(start + 4, address, true);
    view.setUint32(start + 8, size, true);
    bytes.set(new TextEncoder().encode(name), start + 12);
  });
  const end = entries.length * 32;
  view.setUint16(end, 0xebeb, true);
  bytes.set(md5.array(bytes.subarray(0, end)), end + 16);
  return bytes;
}

const base = [["nvs", 1, 2, 0x9000, 0x6000], ["phy_init", 1, 1, 0xf000, 0x1000]];
const wifi = ["wifi_cfg", 1, 2, 0x3fa000, 0x6000];
const factory = (size) => ["factory", 0, 0, APP_OFFSET, size];
const release = {
  bootloader: new Uint8Array(0x6000),
  table: table([...base, factory(0x3ea000), wifi]).subarray(0, 0xc00),
  application: new Uint8Array(0x101000),
};

test("blank board adds layout without writing settings sectors", () => {
  const plan = planInstallation(new Uint8Array(SECTOR_SIZE).fill(0xff), release);
  assert.deepEqual(plan.files.map(({ address }) => address), [0, TABLE_OFFSET, APP_OFFSET]);
  assert.deepEqual(plan.blankRanges.map(({ offset, size }) => [offset, size]), [[0x3fa000, 0x6000]]);
});

test("a compatible configured board gets only its application updated", () => {
  const original = table([...base, factory(0x200000), ["nvs_state", 1, 2, 0x218000, 0x3000], wifi]);
  const plan = planInstallation(original, release);
  assert.deepEqual(plan.files.map(({ address }) => address), [APP_OFFSET]);
  assert.deepEqual(plan.blankRanges, []);
  assert.equal(plan.wifi.offset, 0x3fa000);
});

test("factory growth and new Wi-Fi area require blank ranges and preserve existing data descriptors", () => {
  const original = table([...base, factory(0x100000), ["nvs_state", 1, 2, 0x218000, 0x3000]]);
  const plan = planInstallation(original, release);
  assert.deepEqual(plan.files.map(({ address }) => address), [TABLE_OFFSET, APP_OFFSET]);
  assert.deepEqual(plan.blankRanges.map(({ offset, size }) => [offset, size]), [[0x110000, 0x1000], [0x3fa000, 0x6000]]);
  const previous = parsePartitionTable(original).filter(({ type }) => type === 1);
  const after = parsePartitionTable(plan.files[0].data);
  assert.deepEqual(after.filter(({ type, name }) => type === 1 && name !== "wifi_cfg"), previous);
  assert.equal(after.find(({ type }) => type === 0).size, 0x101000);
});

test("corrupt, OTA, and overlapping layouts are rejected before writes", () => {
  const invalid = table([...base, factory(0x100000)]);
  invalid[5] ^= 1;
  assert.throws(() => planInstallation(invalid, release));
  const ota = table([...base, ["ota_0", 0, 0x10, APP_OFFSET, 0x200000], wifi]);
  assert.throws(() => planInstallation(ota, release));
  const overlap = table([...base, factory(0x100000), ["user_data", 1, 2, 0x110000, 0x1000]]);
  assert.throws(() => planInstallation(overlap, release));
  const occupied = table([...base, factory(0x200000), ["user_data", 1, 2, 0x3fa000, 0x6000]]);
  assert.throws(() => planInstallation(occupied, release));
});

test("the former full-flash G0 factory gives only its last six erased sectors to Wi-Fi", () => {
  const original = table([...base, factory(0x3f0000)]);
  const plan = planInstallation(original, release);
  assert.deepEqual(plan.files.map(({ address }) => address), [TABLE_OFFSET, APP_OFFSET]);
  assert.deepEqual(plan.blankRanges.map(({ offset, size }) => [offset, size]), [[0x3fa000, 0x6000]]);
  const updated = parsePartitionTable(plan.files[0].data);
  assert.deepEqual(updated, parsePartitionTable(release.table));
  assert.deepEqual(updated.slice(0, 2), parsePartitionTable(original).slice(0, 2));
  assert.throws(() => planInstallation(table([...base, factory(0x3ed000)]), release));
});

test("the packaged installer ships both esp-flasher-stub licenses and their notice", t => {
  const root = fileURLToPath(new URL("../", import.meta.url));
  const tmp = mkdtempSync(join(tmpdir(), "mamorimi-installer-"));
  t.after(() => rmSync(tmp, { recursive: true, force: true }));
  const out = join(tmp, "dist");
  // Exercise the real build in an empty directory without requiring ESP-IDF.
  function fixture(chip) {
    const dir = join(tmp, String(chip));
    mkdirSync(join(dir, "bootloader"), { recursive: true });
    mkdirSync(join(dir, "partition_table"));
    const image = Buffer.alloc(36);
    image[0] = 0xe9;
    image[1] = 1;
    image.writeUInt16LE(chip, 12);
    image.writeUInt32LE(0x40370000, 4); // Entry point in the single RAM segment.
    image.writeUInt32LE(0x40370000, 24);
    image.writeUInt32LE(4, 28);
    writeFileSync(join(dir, "bootloader/bootloader.bin"), image);
    writeFileSync(join(dir, "partition_table/partition-table.bin"), release.table);
    writeFileSync(join(dir, "mamorimi_g0.bin"), image);
    writeFileSync(join(dir, "mimamori_provisioner.bin"), image);
    return dir;
  }
  const c3 = fixture(5), s3 = fixture(9);
  execFileSync(process.execPath, ["build.mjs", c3, c3, s3, s3], {
    cwd: root, env: { ...process.env, MAMORIMI_INSTALLER_OUT: out },
  });

  const packaged = name => readFileSync(join(out, name));
  const lock = JSON.parse(packaged("installer-dependencies.json"));
  const stub = lock.packages["node_modules/esp-flasher-stub"];
  const section = packaged("THIRD_PARTY_NOTICES").toString().split("\n## G0/G2の書き込みページ\n")[1];
  assert.ok(section, "missing G0/G2 notices");
  for (const kind of ["APACHE", "MIT"]) {
    const file = `licenses/esp-flasher-stub-${kind}.txt`;
    const original = readFileSync(join(root, "node_modules/esp-flasher-stub", `LICENSE-${kind}`));
    assert.ok(original.length && packaged(file).equals(original), `not a verbatim copy: ${file}`);
    assert.ok(section.includes(file), `missing notice for ${file}`);
  }
  assert.ok(section.includes(`[esp-flasher-stub ${stub.version}]`), "wrong stub version");
  assert.ok(section.includes(stub.license), "wrong stub license expression");
  const mit = packaged("licenses/esp-flasher-stub-MIT.txt").toString();
  const copyright = mit.split(/\r?\n/).find(line => line.startsWith("Copyright "));
  assert.ok(copyright && section.includes(copyright), "missing stub copyright");
  assert.ok(section.includes(`https://github.com/espressif/esp-flasher-stub/tree/v${stub.version}`),
    "wrong stub source URL");
});
