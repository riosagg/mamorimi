import assert from 'node:assert/strict';
import {createHash} from 'node:crypto';
import {mkdtemp, readFile, writeFile, mkdir, rm, copyFile} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join, resolve, sep} from 'node:path';
import {pathToFileURL} from 'node:url';
import {after, test} from 'node:test';

const dist = pathToFileURL(resolve(process.env.MAMORIMI_INSTALLER_DIR ?? 'build/public-preview/writer') + sep);
const tmp = await mkdtemp(join(tmpdir(), 'mamorimi-usb-test-'));
after(() => rm(tmp, {recursive:true, force:true}));
await mkdir(join(tmp, 'vendor'));
await writeFile(join(tmp, 'package.json'), '{"type":"module"}');
for (const name of ['device.js','storage-check.js']) await copyFile(new URL('assets/'+name, dist), join(tmp, name));
await writeFile(join(tmp, 'vendor/esptool.js'), 'export const {ESPLoader, Transport} = globalThis.mockUSB;');
const manifest = JSON.parse(await readFile(new URL('firmware/manifest.json', dist)));
const localUpdate = manifest.localUpdate === true;
const md5 = data => createHash('md5').update(data).digest('hex');
const blank = size => Buffer.alloc(size, 255);
// Only the packaged bytes are shared. Each fetch gets a fresh body and the
// installer still checks its length and digest on every simulated board.
const images = new Map();
function packagedFile(file) {
  if (!images.has(file)) images.set(file, readFile(new URL('firmware/'+file, dist)));
  return images.get(file);
}
const table = await packagedFile('esp32c3/partition-table.bin');
const foreign = blank(4096); foreign[0] = 0x17;
// Rebuild the public layouts independently of the installer's fingerprints.
function makeTable(entries) {
  const result = blank(4096);
  let offset = 0;
  for (const [name,type,subtype,address,size] of entries) {
    const part = Buffer.alloc(32);
    part.writeUInt16LE(0x50aa); part[2]=type; part[3]=subtype;
    part.writeUInt32LE(address,4); part.writeUInt32LE(size,8); part.write(name,12,16,'ascii');
    part.copy(result,offset); offset+=32;
  }
  result.set([0xeb,0xeb], offset);
  result.set(createHash('md5').update(result.subarray(0,offset)).digest(),offset+16);
  return result;
}
const prefix = [['nvs',1,2,0x9000,0x6000],['phy_init',1,1,0xf000,0x1000]];
const factoryApp = ['factory',0,0,0x10000,0x200000];
const settings = [['nvs_secure',1,2,0x210000,0x8000],['nvs_state',1,2,0x218000,0x3000]];
const legacy = makeTable([...prefix,factoryApp]);
const protectedTable = makeTable([...prefix,factoryApp,...settings]);
const otaTable = makeTable([...prefix,['ota_0',0,16,0x10000,0x1e0000],...settings,
  ['otadata',1,0,0x21b000,0x2000],['ota_1',0,17,0x220000,0x1e0000]]);
const current = localUpdate ? otaTable : protectedTable;
assert.deepEqual(table, current.subarray(0,3072));
assert.equal(createHash('sha256').update(legacy.subarray(0,3072)).digest('hex'),
  '5e71c3c890e04714daa03b21a0d23953a2dadf9fdf15eec02b886f7b6e9f8c81');
const arduinoPrefix = [['nvs',1,2,0x9000,0x5000],['otadata',1,0,0xe000,0x2000]];
const core = ['coredump',1,3,0x3f0000,0x10000];
const factoryBoard = makeTable([...arduinoPrefix,['app0',0,16,0x10000,0x200000],['spiffs',1,0x82,0x210000,0x1e0000],core]);
const otherFactory = [
  makeTable([...arduinoPrefix,['app0',0,16,0x10000,0x140000],['app1',0,17,0x150000,0x140000],['spiffs',1,0x82,0x290000,0x160000],core]),
  makeTable([...arduinoPrefix,['app0',0,16,0x10000,0x300000],['spiffs',1,0x82,0x310000,0xe0000],core]),
  makeTable([['nvs',1,2,0x9000,0x6000],['phy_init',1,1,0xf000,0x1000],['factory',0,0,0x10000,0x100000]]),
  makeTable([['nvs',1,2,0x9000,0x4000],['otadata',1,0,0xd000,0x2000],['phy_init',1,1,0xf000,0x1000],
    ['factory',0,0,0x10000,0x100000],['ota_0',0,16,0x110000,0x100000],['ota_1',0,17,0x210000,0x100000]]),
];
const actualFetch = globalThis.fetch;
after(() => { globalThis.fetch = actualFetch; delete globalThis.mockUSB; });
globalThis.fetch = async url => {
  if (url.pathname.endsWith('/manifest.json')) return Response.json(manifest);
  const file = url.pathname.split('/').slice(-2).join('/');
  return new Response(await packagedFile(file));
};

let fixture;
class Transport {
  constructor(port) { this.port = port; this.bytes = new Uint8Array(); }
  peek() { return this.bytes; }
  flushInput() { this.bytes = new Uint8Array(); }
  async disconnect() { this.port.readable = null; }
  async setDTR(level) { this.port.reset.push(['DTR',level]); }
  async setRTS(level) { this.port.reset.push(['RTS',level]); this.port.rts = level; }
}
class ESPLoader {
  constructor({transport}) {
    this.transport = transport;
    this.f = fixture;
    this.chip = {CHIP_NAME:fixture.model === 'esp32s3' ? 'ESP32-S3':'ESP32-C3', EFUSE_BASE:0x60008800,
      readMac:async () => this.stub && (fixture.hotSwap || (fixture.swapDuringPrompt && fixture.approved)) ? 'aa:ab:ac:ad:ae:af' : '02:00:00:00:00:01'};
  }
  async detectChip() { this.transport.port.readable = {}; }
  async main() { this.IS_STUB = this.stub = true; this.ESP_ERASE_REGION=0xd1; this.transport.port.readable = {}; }
  async getSecurityInfo() {
    return {chipId:this.f.model === 'esp32c3'?5:9, flashCryptCnt:0, parsedFlags:{},
      keyPurposes:[0,0,0,0,0,this.f.purpose]};
  }
  async readReg(address) {
    const offset = address - this.chip.EFUSE_BASE;
    assert.ok([0x2c,0x30].includes(offset)); // never request a key word
    return offset === 0x30 ? this.f.rd : this.f.wr;
  }
  async memBegin(size, count, block, address) {
    assert.equal(this.stub, undefined);
    assert.equal(count,Math.ceil(size/block)); assert.ok(address >= 0x3fc80000);
  }
  async memBlock(bytes) { this.f.uploaded += bytes.length; }
  async memFinish(entry) {
    assert.ok(entry >= 0x40370000 && this.f.uploaded > 100000);
    ++this.f.probes;
    const verdict = this.f.probes > 1 && this.f.erased.length ? this.f.afterVerdict ?? 'activation' : this.f.verdict;
    this.transport.bytes = new TextEncoder().encode('MAMORIMI_PREFLIGHT 1 '+verdict+'\n');
  }
  async detectFlashSize() { return '4MB'; }
  flashSizeBytes() { return 4*1024*1024; }
  async flashMd5sum(address, size) {
    if (this.f.badHash) return '';
    if (address === 0x8000) {
      assert.ok(size === 0xc00 || size === 0x1000);
      return md5(this.f.table.subarray(0,size));
    }
    if (size === 4096 && address >= 0x9000 && address < 0xf000) {
      return this.f.sectors.includes(address) ? '0'.repeat(32) : md5(blank(size));
    }
    if (address === 0x9000 && size === 0x6000 && this.f.sectors.length) return '0'.repeat(32);
    assert.equal(new Map([[0x9000,0x6000],[0x210000,0x8000],[0x218000,0x3000],[0x21b000,0x2000]]).get(address),size);
    return this.f.used.includes(address) ? '0'.repeat(32) : md5(blank(size));
  }
  async checkCommand(_label, opcode, data) {
    const view = new DataView(data.buffer,data.byteOffset,data.byteLength);
    const address = view.getUint32(0,true);
    assert.equal(opcode,0xd1); assert.equal(data.length,8); assert.equal(view.getUint32(4,true),4096);
    assert.equal(this.f.approved,true); assert.ok(this.f.sectors.includes(address));
    if (this.f.failAt === address) throw new Error('dummy USB interruption');
    this.f.erased.push(address);
    if (!this.f.stuck) this.f.sectors = this.f.sectors.filter(n=>n!==address);
  }
  async readFlash(address, size) {
    assert.ok(this.f.writes, 'Preflight must not transfer flash contents to the PC');
    return this.f.files.get(address);
  }
  async writeFlash(options) {
    assert.equal(options.eraseAll,false);
    const addresses = [0,0x8000,0x10000];
    if (localUpdate) addresses.push(0x21b000);
    assert.deepEqual(options.fileArray.map(x => x.address), addresses);
    if (localUpdate) assert.deepEqual(Buffer.from(options.fileArray[3].data),blank(0x2000));
    options.fileArray.forEach((file, index) => options.reportProgress(index, file.data.length, file.data.length));
    this.f.files = new Map(options.fileArray.map(x => [x.address,x.data]));
    ++this.f.writes;
  }
}
globalThis.mockUSB = {ESPLoader,Transport};
const {loadManifest,readBoard,writeFirmware} = await import(pathToFileURL(join(tmp, 'device.js')));
test('address lookup waits for DHCP on the same port using only public board info', async () => {
  const info = {version:1, deviceId:'012345abcdef', dashboardUrl:'https://mamorimi-012345abcdef.local/',
    wifiSaved:true, tlsSha256:'ab'.repeat(32)};
  let replies, polls=0, opens=0, closes=0;
  const port = {
    async open() { opens++; }, async close() { closes++; },
    readable:new ReadableStream({start(controller) { replies=controller; }}),
    writable:new WritableStream({write(bytes) {
      assert.equal(new TextDecoder().decode(bytes).trim(),'qr-info');
      polls++;
      const data={...info,homeConnected:polls>1,ipUrl:polls>1?'https://192.0.2.24/':''};
      replies.enqueue(new TextEncoder().encode('MAMORIMI_QR '+JSON.stringify(data)+'\n'));
    }}),
  };
  const result=await readBoard(port,false,false,undefined,{waitForIp:true});
  assert.equal(result.ipUrl,'https://192.0.2.24/');
  assert.equal(result.homeConnected,true);
  assert.equal(polls,2);
  assert.equal(opens,1);
  assert.equal(closes,1);
});
test('the packaged manifest matches the release type and the firmware in both boards', async () => {
  assert.deepEqual(await loadManifest(), manifest);
  assert.equal(typeof manifest.localUpdate, 'boolean');
  const version = manifest.firmwareVersion;
  const other = localUpdate ? 'usb' : 'ota';
  try {
    manifest.firmwareVersion = other + '-20261211-01';
    await assert.rejects(loadManifest(), e=>e.reason === 'firmwareError');
  } finally {
    manifest.firmwareVersion = version;
  }
  for (const target of ['esp32c3','esp32s3']) {
    const image = await packagedFile(target+'/mamorimi.bin');
    assert.ok(image.includes(version));
    assert.ok(image.includes('/api/session'));
    for (const symbol of ['/api/firmware/update','id="firmwareForm"','id="firmwareFile"']) {
      assert.equal(image.includes(symbol),localUpdate,target+' '+symbol);
    }
  }
});
const locks = {purpose:8, rd:32, wr:(1<<13)|(1<<28)};
const cases = [
  ['new',{realReset:true}],
  ['USB update keeps saved settings', {...locks,updateOnly:true,verdict:'ready',table:current,used:[0x9000,0x210000,0x218000]}],
  ['update cannot activate a blank device',{updateOnly:true},'storageUpdateOnly'],
  ['update cannot reuse an erased device',{...locks,updateOnly:true,verdict:'reuse'},'storageUpdateOnly'],
  ['update cannot replace factory data',{updateOnly:true,verdict:'occupied',table:factoryBoard,sectors:[0x9000,0xd000]},'storageUpdateOnly'],
  ['update cannot replace foreign software',{updateOnly:true,table:foreign},'storageUpdateOnly'],
  ['known legacy settings',{table:legacy,used:[0x9000]}],
  ['protected after erase',{...locks,verdict:'reuse'}],
  ['protected update or interrupted migration',{...locks,verdict:'ready',table:current,used:[0x9000,0x210000,0x218000]}],
  ['existing activation prompt',{table:current,used:[0x218000]}],
  ['confirmed foreign layout with free regions',{table:foreign}],
  ['incompatible KEY5 purpose',{purpose:7},'storageKeyIncompatible'],
  ['nonempty unprotected USER key',{verdict:'key'},'storageKeyIncompatible'],
  ['unprotected HMAC',{purpose:8},'storageKeyIncompatible'],
  ['read-disable globally frozen',{wr:1},'storageKeyIncompatible'],
  ['unreadable key metadata',{wr:NaN},'storageCheckFailed'],
  ['occupied secure behind blank table',{used:[0x210000]},'storageOccupied'],
  ['occupied state behind foreign table',{table:foreign,used:[0x218000]},'storageOccupied'],
  ['foreign default settings',{table:foreign,used:[0x9000]},'storageOccupied'],
  ['inconsistent protected migration',{...locks,verdict:'occupied',table:current,used:[0x218000]},'storageOccupied'],
  ['current lacking state for secure data',{...locks,verdict:'reuse',table:current,used:[0x210000]},'storageOccupied'],
  ['unknown source for ready verdict',{...locks,verdict:'ready',used:[0x218000]},'storageOccupied'],
  ['RAM read failed',{verdict:'unreadable'},'storageCheckFailed'],
  ['failed blank check',{badHash:true},'storageCheckFailed'],
  ['swapped device',{hotSwap:true},'wrongDevice'],
  ['declined foreign layout',{table:foreign,consent:false},'cancelled'],
  ['factory C3 layout with two used sectors',{table:factoryBoard,verdict:'occupied',sectors:[0x9000,0xe000],expectErase:[0x9000,0xe000]}],
  ['factory contents look migratable but belong to other software',{table:factoryBoard,sectors:[0xd000],expectErase:[0xd000]}],
  ['factory layout with an empty settings range',{table:factoryBoard,expectErase:[]}],
  ['factory replacement declined',{table:factoryBoard,verdict:'occupied',sectors:[0x9000],consent:false},'cancelled'],
  ['old layout-only approval cannot erase factory data',{table:factoryBoard,sectors:[0x9000],oldClient:true},'storageOccupied'],
  ['scope changed during confirmation',{table:factoryBoard,sectors:[0x9000],extraSectorDuringPrompt:true,expectErase:[]},'storageCheckFailed'],
  ['board changed during confirmation',{table:factoryBoard,sectors:[0x9000],swapDuringPrompt:true,expectErase:[]},'wrongDevice'],
  ['factory layout but incompatible hardware key',{table:factoryBoard,verdict:'key',sectors:[0x9000]},'storageKeyIncompatible'],
  ['factory layout with protected key and existing data',{table:factoryBoard,...locks,verdict:'reuse',sectors:[0x9000]},'storageOccupied'],
  ['factory layout but secure area used',{table:factoryBoard,verdict:'occupied',sectors:[0x9000],used:[0x210000]},'storageOccupied'],
  ['factory layout but state area used',{table:factoryBoard,verdict:'occupied',sectors:[0x9000],used:[0x218000]},'storageOccupied'],
  ['unexplained occupied verdict on empty factory layout',{table:factoryBoard,verdict:'occupied'},'storageOccupied'],
  ['failed factory post-check',{table:factoryBoard,verdict:'occupied',sectors:[0x9000],afterVerdict:'unreadable',expectErase:[0x9000]},'factoryPrepareFailed'],
  ['sector did not clear',{table:factoryBoard,verdict:'occupied',sectors:[0xe000],stuck:true,expectErase:[0xe000]},'factoryPrepareFailed'],
  ['USB interrupted after first sector',{table:factoryBoard,verdict:'occupied',sectors:[0x9000,0xe000],failAt:0xe000,expectErase:[0x9000]},'factoryPrepareFailed'],
  ['retry with one sector left',{table:factoryBoard,verdict:'occupied',sectors:[0xe000],expectErase:[0xe000]}],
  ...otherFactory.map((table,i)=>['standard factory layout '+i,{table,sectors:[0x9000],expectErase:[0x9000]}]),
  ...(localUpdate ? [
    ['USB migration to OTA preserves earlier settings',{...locks,verdict:'ready',table:protectedTable,used:[0x210000,0x218000]}],
    ['unrecognized use of future OTA selector',{...locks,verdict:'ready',table:protectedTable,used:[0x218000,0x21b000]},'storageOccupied'],
    ['OTA reinstall can reset its own selector',{...locks,verdict:'ready',table:otaTable,used:[0x210000,0x218000,0x21b000]}],
  ] : [
    ['older release cannot replace OTA layout',{...locks,verdict:'ready',table:otaTable,used:[0x218000,0x21b000]},'storageDowngrade'],
  ]),
];
for (const model of ['esp32c3','esp32s3']) {
  for (const [title, changes, error] of cases) test(model+' '+title, async t => {
    fixture = {model, purpose:0, rd:0, wr:0, verdict:'activation', used:[], table:blank(4096),
      writes:0, uploaded:0, probes:0, consent:true, sectors:[], erased:[], ...changes};
    const reports = [], port = {readable:null, reset:[]};
    // Keep one real reset per chip. Only fast-forward the asserted RTS pulse
    // in the remaining cases. DHCP, preflight and test timeouts stay real.
    const timeout = globalThis.setTimeout;
    t.mock.method(globalThis, 'setTimeout', (callback, ms, ...args) => {
      if (port.rts && ms === 200) {
        port.reset.push(['wait',ms]);
        if (!fixture.realReset) return setImmediate(callback, ...args);
      }
      return timeout(callback, ms, ...args);
    });
    const decisions = [];
    const confirm = async plan=>{
      decisions.push(plan);
      if (plan.kind === 'factory') assert.equal(plan.eraseKiB,fixture.sectors.length*4);
      if (fixture.extraSectorDuringPrompt) fixture.sectors=[...fixture.sectors,0xe000];
      fixture.approved=fixture.consent;
      return fixture.consent;
    };
    const promise = writeFirmware(port, model, manifest, (name, progress)=>{
      if (progress !== undefined) assert.ok(Number.isFinite(progress));
      reports.push(name);
    }, confirm, changes.oldClient ? undefined : confirm, {updateOnly:fixture.updateOnly});
    if (error) {
      await assert.rejects(promise, e=>e.reason === error);
      assert.equal(fixture.writes,0); assert.ok(!reports.includes('writing'));
    } else { await promise; assert.equal(fixture.writes,1); assert.ok(reports.includes('verifying')); }
    assert.deepEqual(port.reset,[['DTR',false],['RTS',true],['wait',200],['RTS',false]]);
    assert.equal(port.readable,null);
    assert.deepEqual(fixture.erased,changes.expectErase ?? []);
    if (changes.expectErase) {
      assert.equal(decisions.length,1); assert.equal(decisions[0].kind,'factory');
      if (!error && fixture.erased.length) assert.equal(fixture.probes,2);
    } else if (error && error !== 'cancelled') assert.deepEqual(decisions,[]);
  });
}
