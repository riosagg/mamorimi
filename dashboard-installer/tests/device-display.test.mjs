import assert from 'node:assert/strict';
import {test} from 'node:test';
import {mkdtemp, readFile, writeFile, mkdir, copyFile, rm} from 'node:fs/promises';
import {tmpdir} from 'node:os';
import {join, resolve, sep} from 'node:path';
import {pathToFileURL} from 'node:url';

const dist = pathToFileURL(resolve(process.env.MAMORIMI_INSTALLER_DIR ?? 'build/public-preview/writer') + sep);

test('USB actions display only QR codes belonging to the verified board and certificate', async t => {
  const tmp = await mkdtemp(join(tmpdir(),'mamorimi-display-'));
  t.after(()=>rm(tmp,{recursive:true,force:true}));
  await mkdir(join(tmp,'vendor'));
  await writeFile(join(tmp,'package.json'),'{"type":"module"}');
  for (const name of ['ui.js', 'certificate.js', 'phone.js']) await copyFile(new URL('assets/'+name,dist),join(tmp,name));
  await writeFile(join(tmp,'device.js'), 'export const {DeviceError,loadManifest,readBoard,writeFirmware}=globalThis.usbDisplay;');
  await writeFile(join(tmp,'vendor/qrcode.js'),'export default () => ({addData(text){globalThis.usbDisplay.qr=text;}, make(){}, getModuleCount(){return 1}, isDark(){return true}});');
  const nodes = new Map();
  const node = id => {
    if (!nodes.has(id)) nodes.set(id, {id, dataset:{}, listeners:{}, hidden:false,
      addEventListener(name,cb){this.listeners[name]=cb;}, click(){return this.listeners.click();},
      querySelector(selector){return node(id+selector);}, getContext(){return {fillRect(){}};},
      removeAttribute(key){delete this[key];}, setAttribute(key,value){this[key]=value;},focus(){},
      showModal(){this.open=true;}, close(value){if(value!==undefined)this.returnValue=value;this.open=false;this.listeners.close();},
      parentElement:{querySelector(){return {href:id==='setup-url'?'http://192.168.4.1/':'https://192.168.8.1/'};}},
    });
    return nodes.get(id);
  };
  const masking = new Set();
  const choices = {board:'esp32s3', mode:'home', 'check-on':'phone'};
  globalThis.document = {getElementById:node, documentElement:{}, querySelectorAll:()=>[],
    body:{classList:{add:k=>masking.add(k), remove:k=>masking.delete(k)}},
    querySelector:selector=>selector.includes(':checked')
      ? {value:choices[selector.match(/name="([^"]+)"/)[1]]} : node(selector)};
  globalThis.window = {isSecureContext:true,addEventListener(){},confirm:()=>false};
  globalThis.localStorage = {getItem:()=>'ja'};
  let choose = async()=>({}), read, flash = async()=>{};
  Object.defineProperty(navigator,'serial',{configurable:true,value:{requestPort:()=>choose()}});
  t.after(()=>{delete globalThis.document;delete globalThis.window;delete globalThis.localStorage;
    delete navigator.serial;delete globalThis.usbDisplay;});
  const manifest = JSON.parse(await readFile(new URL('firmware/manifest.json',dist)));
  globalThis.usbDisplay = {DeviceError:Error,loadManifest:async()=>manifest,readBoard:(...args)=>read(...args),writeFirmware:(...args)=>flash(...args)};
  await import(pathToFileURL(join(tmp,'ui.js')));
  await new Promise(resolve=>setImmediate(resolve));
  assert.equal(node('release-label').textContent,manifest.firmwareVersion);
  for (const target of ['esp32c3', 'esp32s3']) {
    const link = node(target + '-update');
    assert.equal(link.href, manifest.localUpdate ? `firmware/${target}/mamorimi.bin` : undefined);
    if (manifest.localUpdate) assert.equal(link.download, `mamorimi-${target}-${manifest.firmwareVersion}.bin`);
  }
  const board = {deviceId:'012345abcdef',tlsSha256:'ab'.repeat(32),dashboardUrl:'https://mamorimi-012345abcdef.local/',
    ipUrl:'https://192.168.1.12/',setupSsid:'mamorimi-ABCDEF',setupPassword:'10'.repeat(16),directSsid:'mamorimi-direct-abcdef',directPassword:'11'.repeat(8)};
  const publicInfo = {deviceId:board.deviceId,tlsSha256:board.tlsSha256,dashboardUrl:board.dashboardUrl,ipUrl:board.ipUrl,wifiSaved:true};
  const privateVisible = ()=>!node('setup-wificanvas').hidden;
  const readA = async()=>{read=async()=>board;await node('already-button').click();assert.ok(privateVisible());};
  await t.test('certificate check requires USB and an exact browser fingerprint, never a stale paste', async t => {
    let reads = 0;
    let clipboard = '';
    Object.defineProperty(navigator, 'clipboard', {configurable:true, value:{
      readText:async () => { reads++; return clipboard; },
    }});
    t.after(() => {delete navigator.clipboard;});
    const paste = () => node('tls-paste').click();
    const result = node('tls-result');
    const manual = node('tls-input');
    await paste();
    assert.equal(reads, 0);
    await readA();
    assert.equal(node('tls-ready').hidden, false);
    assert.equal(reads, 0);
    for (const value of [board.tlsSha256, Array(32).fill('AB').join(':'), ' ABABABAB-'.repeat(7) + '\nabababab ']) {
      clipboard = value;
      await paste();
      assert.equal(result.dataset.state, 'tlsMatch');
      assert.match(result.textContent, /確認OK/);
    }
    clipboard = board.tlsSha256.slice(0, 63) + '0';
    await paste();
    assert.equal(result.dataset.state, 'tlsMismatch');
    for (const value of ['private pasted text', board.tlsSha256.slice(1), board.tlsSha256 + 'f',
                         'SHA-256 ' + board.tlsSha256, board.tlsSha256.repeat(2)]) {
      clipboard = value;
      await paste();
      assert.equal(result.dataset.state, 'tlsInvalid');
      assert.ok(!result.textContent.includes(value));
    }
    navigator.clipboard.readText = async () => {throw Error('denied');};
    await paste();
    assert.equal(node('tls-manual').hidden, false);
    assert.equal(result.dataset.state, 'tlsFallback');
    manual.value = board.tlsSha256;
    await manual.listeners.input({target:manual});
    assert.equal(manual.value, '');
    assert.equal(result.dataset.state, 'tlsMatch');
    node('connection-picker').listeners.change();
    assert.equal(result.textContent, '');
    assert.equal(node('tls-manual').hidden, true);
    let finish;
    navigator.clipboard.readText = () => new Promise(resolve => {finish = resolve;});
    const pending = paste();
    const next = {...publicInfo, tlsSha256:'cd'.repeat(32)};
    read = async () => next;
    await node('ip-button').click();
    finish(next.tlsSha256);
    await pending;
    assert.equal(result.textContent, '');
    navigator.clipboard.readText = async () => next.tlsSha256;
    await paste();
    assert.equal(result.dataset.state, 'tlsMatch');
    read = async () => {throw new Error('disconnected');};
    await node('ip-button').click();
    assert.equal(node('tls-ready').hidden, true);
    assert.equal(result.textContent, '');
  });
  await t.test('step 4 QR is derived from this board and never includes access details', async () => {
    assert.ok(node('check-picker').hidden); // No HTTPS installer in a local preview.
    window.location = new URL('https://example.org/writer/?secret=not-for-the-phone#connect');
    const {parseReference} = await import(pathToFileURL(join(tmp,'certificate.js')));
    await readA();
    const home = new URL(usbDisplay.qr);
    assert.equal(home.origin + home.pathname, 'https://example.org/writer/check.html');
    assert.equal(home.search, '');
    for (const value of Object.values(board)) assert.ok(!home.href.includes(value));
    assert.equal(parseReference(home.hash).mode, 'home');
    assert.ok(await parseReference(home.hash).matches(board.tlsSha256));
    assert.equal(await parseReference(home.hash).matches('cc'.repeat(32)), false);
    assert.equal(node('check-phone').hidden,false);
    assert.equal(node('check-computer').hidden,true);
    choices.mode='direct';
    node('connection-picker').listeners.change();
    assert.equal(parseReference(new URL(usbDisplay.qr).hash).mode,'direct');
    assert.equal(node('direct-codes').hidden,false);
    choices['check-on']='computer';
    node('check-picker').listeners.change();
    assert.equal(node('check-computer').hidden,false);
    assert.equal(node('check-phone').hidden,true);
    assert.equal(node('direct-codes').open,true);
    choices.mode='home';
    choices['check-on']='phone';
    await readA();
    assert.notEqual(usbDisplay.qr,home.href);
    read = async()=>({...publicInfo,tlsSha256:'cd'.repeat(32)});
    await node('ip-button').click();
    assert.equal(await parseReference(new URL(usbDisplay.qr).hash).matches(board.tlsSha256),false);
    read = async()=>{throw Error('unplugged');};
    await node('ip-button').click();
    assert.ok(node('phone-qrcanvas').hidden);
    assert.ok(node('tls-ready').hidden);
    window.location = undefined;
  });
  await readA();
  choose=async()=>{throw new DOMException('dismissed','NotFoundError');};
  await node('already-button').click(); assert.ok(privateVisible()); // No new port was selected.
  choose=async()=>({});
  read=async()=>{assert.ok(masking.has('checking-device'));return publicInfo;};
  await node('ip-button').click();assert.ok(privateVisible());assert.equal(masking.size,0);
  read=async()=>({...publicInfo,tlsSha256:'cd'.repeat(32)});
  await node('ip-button').click();assert.ok(!privateVisible());
  await readA();
  read=async()=>{assert.ok(!privateVisible());throw Object.assign(new Error(),{reason:'storageDeferred'});};
  await node('already-button').click();
  assert.ok(!privateVisible());assert.equal(node('device-id-value').textContent,'');assert.ok(!node('home-link').href);
  await readA();
  read=async()=>{assert.ok(masking.has('checking-device'));throw new Error('unplugged');};
  await node('ip-button').click();assert.ok(!privateVisible());assert.equal(masking.size,0);
  await readA();
  read=async()=>({...publicInfo,deviceId:'001122334455',tlsSha256:'ef'.repeat(32)});
  await node('ip-button').click();assert.ok(!privateVisible());assert.equal(node('device-id-value').textContent,'001122334455');
  const html=await readFile(new URL('index.html',dist),'utf8');
  const css=await readFile(new URL('assets/site.css',dist),'utf8');
  assert.ok(html.includes('data-board-result'));assert.match(css,/\.checking-device\s+\[data-board-result\]/);
  await t.test('setup uses one QR first and address lookup only offers a current home IP',async()=>{
    const backup = html.match(/(<details\b[^>]*id="setup-backup"[^>]*>)([\s\S]*?)<\/details>/);
    assert.ok(backup);
    assert.doesNotMatch(backup[1], /\bopen\b/);
    assert.match(backup[2], /id="setup-url"/);
    assert.doesNotMatch(backup[2], /id="(?:setup-wifi|direct-url)"/);
    assert.match(html, /href="#dashboard-address"/);
    for (const [fields,expected] of [
      [{ipUrl:''},''],
      [{homeConnected:false},''],
      [{wifiSaved:false},''],
      [{ipUrl:'https://192.168.8.250/'},''],
      [{ipUrl:'https://192.168.8.1/',homeConnected:true},'https://192.168.8.1/'],
      [{},publicInfo.ipUrl],
    ]) {
      read=async(_port,includeSetup)=>{
        assert.equal(includeSetup,false);
        return {...publicInfo,...fields};
      };
      await node('ip-button').click();
      assert.equal(node('home-result').hidden,!expected);
      assert.equal(node('home-link').href || '',expected);
      assert.equal(node('home-urlcanvas').hidden,!expected);
    }
    choose=async()=>{throw new DOMException('dismissed','NotFoundError');};
    await node('ip-button').click();
    assert.ok(node('home-result').hidden);
    choose=async()=>({});
  });
  await t.test('USB updates skip QR setup when the board reports saved settings',async()=>{
    assert.match(html, /href="#usb-update"/);
    assert.match(html, /id="usb-update"/);
    if (!manifest.localUpdate) {
      assert.doesNotMatch(html, /update-downloads-link|esp32(?:c3|s3)-update|スマホ用の更新ファイル/);
      assert.doesNotMatch(await readFile(new URL('assets/ui.js',dist),'utf8'), /renderUpdateDownloads|Update files for phones/);
    }
    window.location = {hash:'#usb-update'};
    flash=async(_port,_model,_manifest,_report,_layout,_factory,options)=>assert.equal(options.updateOnly,true);
    read=async(_port,includeSetup,restarted,confirm)=>{
      assert.equal(includeSetup,false);
      assert.equal(restarted,true);
      assert.equal(confirm('activation_required'),false);
      return {...publicInfo,wifiSaved:true};
    };
    await node('install-button').click();
    assert.match(node('install-status').textContent,/USB更新が完了/);
    assert.equal(node('usb-version-value').textContent,manifest.firmwareVersion);
    assert.ok(!privateVisible());
    read=async()=>({...publicInfo,wifiSaved:true});
    await node('already-button').click();
    assert.match(node('install-status').textContent,/BOOT/);
    window.location.hash='#install';
    flash=async(_port,_model,_manifest,_report,_layout,_factory,options)=>assert.equal(options.updateOnly,false);
    read=async()=>board;
    await node('install-button').click();
    assert.match(node('install-status').textContent,/本体専用QR/);
    assert.ok(privateVisible());
  });
  await t.test('factory confirmation shows actual size and requires a fresh affirmative decision',async()=>{
    const dialog=node('factory-dialog');
    read=async()=>board;
    let expected, eraseKiB;
    flash=async(_port,_model,_manifest,_report,_confirmLayout,confirm)=>{
      const accepted=await confirm({kind:'factory',eraseKiB});
      assert.equal(accepted,expected);
      if (!accepted) throw Object.assign(new Error(),{reason:'cancelled'});
    };
    for (const [answer,size] of [['cancel',8],['replace',8],[undefined,4],['replace',0]]) {
      expected=answer==='replace'; eraseKiB=size;
      const pending=node('install-button').click();
      await new Promise(resolve=>setImmediate(resolve));
      assert.equal(dialog.open,true);
      const impact=node('factory-impact').textContent;
      const detail=node('factory-size');
      assert.equal(node('factory-details').open,false);
      if (size) {
        assert.ok(impact.includes(size+'\u00a0KB') && impact.includes('元に戻せません'));
        assert.ok(detail.textContent.includes('4\u00a0KB × '+(size/4)+'区画'));
      } else {
        assert.ok(impact.includes('領域は空') && !impact.includes('KB'));
        assert.equal(detail.textContent,'');
      }
      assert.equal(detail.hidden,!size);
      node('factory-details').open=true;
      assert.equal(node('factory-accept').textContent,size?'消去してmamorimiを書き込む':'mamorimiを書き込む');
      dialog.close(answer); await pending;
      assert.equal(privateVisible(),expected);
      if (!expected) assert.equal(node('install-status').textContent,'操作を取り消しました。');
    }
    assert.match(html,/<button[^>]*value="cancel"[^>]*autofocus/);
  });
  await t.test('the phone needs a QR from the computer and a separate browser fingerprint', async t => {
    const {phoneReference, phoneLink} = await import(pathToFileURL(join(tmp,'certificate.js')));
    const page = await readFile(new URL('check.html',dist),'utf8');
    assert.match(page, /connect-src 'none'/);
    assert.match(page, /id="phone-check" hidden/);
    const events = {};
    window.addEventListener=(name,cb)=>{events[name]=cb;};
    window.location = new URL('https://example.org/writer/');
    window.history = {replaceState(_state,_title,path){window.location = new URL(path, window.location);}};
    const reference = await phoneReference(board.tlsSha256);
    const url = phoneLink(reference,'en',true);
    let reads=0;
    Object.defineProperty(navigator,'clipboard',{configurable:true,value:{
      readText:async()=>{reads++;return board.tlsSha256;},
    }});
    t.after(()=>{delete navigator.clipboard;});
    window.location = new URL(url);
    await import(pathToFileURL(join(tmp,'phone.js')));
    assert.equal(window.location.hash,'');
    assert.equal(document.documentElement.lang,'en');
    assert.ok(node('phone-home').hidden);
    assert.ok(node('phone-steps').hidden);
    await node('tls-paste').click();
    assert.equal(reads,0);
    const confirm = () => {
      node('from-computer').checked=true;
      node('from-computer').listeners.change();
    };
    confirm();
    assert.equal(node('tls-result').textContent,'');
    assert.ok(node('tls-next').hidden);
    await node('tls-paste').click();
    assert.match(node('tls-result').textContent,/Check OK/);
    assert.equal(node('tls-next').hidden,false);
    events.pagehide();
    assert.ok(node('tls-next').hidden);
    let finish;
    navigator.clipboard.readText=()=>new Promise(resolve=>{finish=resolve;});
    const pending=node('tls-paste').click();
    window.location=new URL(phoneLink(reference,'ja',false));
    events.hashchange();
    finish(board.tlsSha256);
    await pending;
    assert.equal(node('tls-result').textContent,'');
    assert.equal(node('from-computer').checked,false);
    assert.ok(node('phone-direct').hidden);
    confirm();
    navigator.clipboard.readText=async()=>'a0'.repeat(32);
    await node('tls-paste').click();
    assert.equal(node('tls-result').dataset.state,'tlsMismatch');
    for(const bad of [url.split('#')[0],url.slice(0,-1),url+'?next=https://example.org',url.replace('https:', 'http:'),url.replace('.direct.', '.other.')]) {
      window.location = new URL(bad);
      events.hashchange();
      assert.ok(node('phone-check').hidden);
      assert.equal(node('phone-error').hidden,false);
      assert.ok(node('tls-next').hidden);
    }
  });
});
