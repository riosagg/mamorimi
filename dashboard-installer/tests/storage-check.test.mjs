import assert from 'node:assert/strict';
import {test} from 'node:test';
import {ramSegments, runStorageCheck} from '../site/assets/storage-check.js';

// A small IRAM entry followed by one RTC segment, as in the RAM-only probe.
function image(chip, address, size = 32) {
  const bytes = new Uint8Array(44 + size);
  const view = new DataView(bytes.buffer);
  bytes.set([0xe9, 2]);
  view.setUint32(4, 0x40374000, true);
  view.setUint16(12, chip, true);
  view.setUint32(24, 0x40374000, true);
  view.setUint32(28, 4, true);
  view.setUint32(36, address, true);
  view.setUint32(40, size, true);
  return bytes;
}

test('C3 and S3 accept the RTC segment in the IDF 5.5.7 probe and its upper boundary', () => {
  for (const chip of [5, 9]) {
    for (const address of [0x50000000, 0x50001fe0]) {
      const {segments} = ramSegments(image(chip, address), chip);
      assert.equal(segments[1].address, address);
      assert.equal(segments[1].data.length, 32);
    }
  }
});

test('the earlier RTC FAST probe remains valid on S3 only', () => {
  assert.equal(ramSegments(image(9, 0x600fe100, 28), 9).segments.length, 2);
  assert.throws(() => ramSegments(image(5, 0x600fe100, 28), 5));
  assert.throws(() => ramSegments(image(9, 0x50000000), 5));
  assert.throws(() => ramSegments(image(6, 0x50000000), 6));
});

test('a segment outside RTC RAM stops the upload before any USB transfer', async () => {
  let starts = 0;
  const loader = {memBegin() { ++starts; }};
  for (const chip of [5, 9]) {
    for (const address of [0x4ffffffc, 0x50001fe4, 0x50002000, 0x600ffffc]) {
      await assert.rejects(runStorageCheck(loader, {}, image(chip, address), chip),
        /Invalid storage check image/);
    }
  }
  assert.equal(starts, 0);
});
