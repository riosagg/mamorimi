// ESP-IDF load_ram image. Validate every segment before sending the first one.
export function ramSegments(bytes, chipId) {
  const invalid = () => { throw new Error('Invalid storage check image'); };
  if (bytes.length < 24 || bytes[0] !== 0xe9 || !bytes[1] || bytes[1] > 16) invalid();
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if ((chipId !== 5 && chipId !== 9) || view.getUint16(12, true) !== chipId) invalid();
  const entry = view.getUint32(4, true);
  // IDF 5.5.7 places .rtc.force_slow in the 8 KiB RTC region on both chips.
  // S3 also has a separate RTC FAST region used by the IDF 5.4.1 probe.
  const ranges = [[0x3fc80000, 0x3fd00000], [0x40370000, 0x40400000], [0x50000000, 0x50002000]];
  if (chipId === 9) ranges.push([0x600fe000, 0x60100000]);
  const segments = [];
  let at = 24;
  for (let i = 0; i < bytes[1]; ++i) {
    if (at + 8 > bytes.length) invalid();
    const address = view.getUint32(at, true), size = view.getUint32(at + 4, true);
    at += 8;
    if (!size || at + size > bytes.length || !ranges.some(([lo, hi]) => address >= lo && address + size <= hi)) invalid();
    segments.push({address, data:bytes.subarray(at, at + size)});
    at += size;
  }
  if (entry < 0x40370000 || entry >= 0x40400000 ||
      !segments.some(({address, data}) => entry >= address && entry < address + data.length)) invalid();
  return {entry, segments};
}

export async function runStorageCheck(loader, transport, image, chipId) {
  const {segments, entry} = ramSegments(image, chipId);
  const block = 0x400;
  for (const {address, data} of segments) {
    const count = Math.ceil(data.length / block);
    await loader.memBegin(data.length, count, block, address);
    for (let i = 0; i < count; ++i) await loader.memBlock(data.subarray(i * block, (i + 1) * block), i);
  }
  transport.flushInput();
  await loader.memFinish(entry);
  const end = performance.now() + 12000;
  const decoder = new TextDecoder();
  let pending = '';
  while (performance.now() < end) {
    const bytes = transport.peek();
    transport.flushInput();
    if (bytes.length) {
      const lines = (pending + decoder.decode(bytes, {stream:true})).split('\n');
      pending = lines.pop().slice(-128);
      for (const line of lines) {
        const match = /^MAMORIMI_PREFLIGHT 1 (activation|reuse|ready|key|occupied|unreadable)$/.exec(line.trim());
        if (match) return match[1];
      }
    }
    await new Promise(resolve => setTimeout(resolve, 25));
  }
  throw new Error('Storage compatibility check timed out');
}
