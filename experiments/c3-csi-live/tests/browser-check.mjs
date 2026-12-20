import { spawn } from 'node:child_process';
import { setTimeout as wait } from 'node:timers/promises';
import { readFileSync, writeFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { createServer } from 'node:https';
import { gzipSync } from 'node:zlib';
import assert from 'node:assert/strict';
import { tuningSoundChecks } from './tuning-sound-check.mjs';
import { setupNetworkChecks } from './setup-network-check.mjs';

const dir = process.argv[2];
const usbDashboard = process.env.MAMORIMI_USB_DASHBOARD;
const htmlPath = usbDashboard || fileURLToPath(new URL('../main/index.html', import.meta.url));
const dashboard = readFileSync(htmlPath);
const setupHtml = gzipSync(dashboard);
const html = dashboard.toString('utf8');
const catalogFiles = {en:'locale_en.json', 'zh-Hans':'locale_zh_hans.json', es:'locale_es.json'};
const catalogs = new Map(Object.entries(catalogFiles).map(([lang, file]) =>
  [lang, gzipSync(readFileSync(new URL('../main/' + file, import.meta.url)))]));
const fixturePassword = 'FixtureViewer2026';
const replacementPassword = 'あ'.repeat(24); // Exactly 72 UTF-8 bytes.
let waiting = true, token = 0;
let recovery = "clock", stableSeconds = 0, recoveryNotice = "waiting";
let measurement = {};
let calibration = {id:0,phase:'idle'};
let logSession = 0, logMinutes = 0, lowMemory = false;
let logPrivate = 0, logShared = false;
const logState = () => ({logSession, logMinutes, logPrivate, logShared});
const debugCsv = 'start_jst,uptime_s,walk_events\r\n,123,1\r\n';
let setup = true, configured = false, savedPassword = '', pendingWrites = 0;
const setupCsrf='aabbccddeeff00112233445566778899';
let networkConfigured=false,networkStarts=0,networkSaves=0,networkNext='ready',networkDropStart=false,networkSaveFail=false,networkDropFinish=false;
let networkJob={state:'idle',reason:'',mode:'home',operationId:'',revision:1,ssid:'',savedSsid:'',useSaved:false,saved:false};
let directViewer=false;
const directWiFi={ssid:'mamorimi-direct-abcdef',password:'0132456789abcdef'};
const directURL='https://192.168.8.250/';
const directHostURL='https://192.168.8.1/';
let directViewerURL='';
const networkStatus=()=>({...networkJob,networkConfigured,wifiSaved:networkConfigured,passwordConfigured:configured,
  remainingSeconds:networkJob.state==='expired'?0:600,dashboardUrl:'https://mamorimi-012345abcdef.local/',
  ipUrl:networkJob.state==='ready'?(networkJob.mode==='direct-host'?directHostURL:
    networkJob.mode==='direct-sensor'?directURL:'https://192.168.1.123/'):'',tlsSha256:'ab'.repeat(32)});
const resetSetupNetwork=()=>{networkJob={...networkJob,state:'idle',reason:'',operationId:'',saved:false};networkNext='ready';};
const networkFixture=action=>{
  if(action==='hold'||action==='ready'||action==='authentication')networkNext=action;
  if(action==='drop-start')networkDropStart=true;
  if(action==='save-fail')networkSaveFail=true;
  if(action==='drop-finish')networkDropFinish=true;
  if(action==='complete')networkJob={...networkJob,state:'ready',reason:''};
  if(action==='expire')networkJob={...networkJob,state:'expired'};
  if(action==='reset')resetSetupNetwork();
  return {starts:networkStarts,saves:networkSaves,configured:networkConfigured};
};
let thresholdRev = 1, walkLimit = 90, breathLimit = 900, motionLimit = 40, configFailure = false;
let firmwareVersion = '', firmwareUploads = 0;
const firmwareFixture = 'dummy firmware file';
// Deliberately not a real Bot API token; the local fixture treats it as opaque.
const fakeToken = '1234:fixture_token';
const code = '09090909090909090909090909090909';
let telegram = {language:'ja',configured:false, savedBot:'', savedKind:'', phase:'idle', busy:false, status:'ready'};
let finishTelegram, candidateKind = 'private', busyOnce = true;
let remoteReads=0, remoteWrites=0, remoteMenus=0, remoteDisplayWrites=0, remoteDisplayFail=false;
let remote={enabled:false,paired:true,statusBrief:true,state:'starting',users:['999'],candidate:'',name:''};
let notificationReads = 0, notificationWrites = 0, travelWrites = 0;
let rules = {v:4,rev:1,repeat:0,enabled:0,summary:0,sumStart:0,sumEnd:0,legacy:0,hit:0,hitMask:3,hitStart:360,hitEnd:720,
             hitFrom:0,hitTo:0,idle:0,idleMask:3,idleStart:0,idleEnd:0,idleFrom:0,idleTo:0,walk:1,motion:1,breath:1,streak:1440,motionNow:0,
             clock:true, active:false, paired:true, walkNow:0, breathNow:0, quietNow:0, streakNow:0, delivery:'none', travelUntil:0, travelAnnounce:false};
const queueTelegram = (change) => {
  telegram = {...telegram, busy:true, status:'working'};
  clearTimeout(finishTelegram);
  finishTelegram = setTimeout(() => { telegram = {...telegram, busy:false, ...change}; }, 500);
};
const server = createServer({
  cert: readFileSync(dir + '/cert.pem'),
  key: readFileSync(dir + '/key.pem'),
}, async (req, res) => {
  assert.equal(req.headers['x-csi-key'], undefined);
  const setupReader=setup && (req.headers.cookie || '').split('; ').includes('mimamori_setup=fixture');
  const setupWriter=setupReader && req.headers['x-csi-action']==='setup' && req.headers['x-csi-csrf']===setupCsrf;
  const viewer = !setup && (req.headers.cookie || '').split('; ').includes('mimamori_view=fixture' + token);
  const json = (value) => {
    res.setHeader('Content-Type', 'application/json');
    res.end(JSON.stringify(value));
  };
  const end = (code) => { res.statusCode = code; res.end(); };
  const body = [];
  for await (const chunk of req) body.push(chunk);
  const payload = Buffer.concat(body).toString();
  const url = new URL(req.url, 'https://fixture.invalid');
  switch (url.pathname) {
    case '/locale': {
      const catalog = catalogs.get(url.searchParams.get('lang'));
      if (!catalog) return end(404);
      res.setHeader('Content-Type', 'application/json; charset=utf-8');
      res.setHeader('Content-Encoding', 'gzip');
      res.end(catalog);
      break;
    }
    case '/':
      res.setHeader('Content-Type', 'text/html; charset=utf-8');
      // Same headers as the production index_handler in main.c, so the browser
      // regression test exercises the page under the real CSP.
      res.setHeader('Content-Security-Policy', "default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; img-src data:; connect-src 'self'; frame-ancestors 'none'; form-action 'none'; base-uri 'none'");
      res.setHeader('Cache-Control', 'no-store');
      if (setup) {
        res.setHeader('Set-Cookie','mimamori_setup=fixture; Path=/; HttpOnly; SameSite=Strict');
        res.setHeader('Content-Encoding', 'gzip');
        res.end(setupHtml);
        break;
      }
      const mode = !configured ? 'unconfigured' : viewer ? 'viewer' : 'login';
      res.end(html.replace('<html lang="ja">', '<html lang="ja"><meta name="mimamori-entry" content="' + mode + '"><meta name="mimamori-csrf" content=""><meta name="mimamori-direct" content="'+(directViewer?'direct':'')+'">'));
      break;
    case '/api/session':
      json({setup, configured, viewer, networkConfigured, csrf:setup?setupCsrf:''});
      break;
    case '/api/config':
      if (!setup && !viewer) return end(403);
      await wait(300);
      if (configFailure) return end(500);
      json({configured, canTune:true, thresholdRev, walkLimit, breathLimit,motionLimit,deviceId:"012345abcdef",dashboardUrl:"https://mamorimi-012345abcdef.local/",ipUrl:directViewer?directViewerURL:"https://192.168.1.123/",tlsSha256:"ab".repeat(32),mdns:"published",wifiSaved:true,firmwareVersion});
      break;
    case '/api/firmware/update':
      if (!viewer || req.headers['x-csi-action'] !== 'viewer') return end(403);
      assert.equal(req.headers['content-type'], 'application/octet-stream');
      assert.equal(req.headers.origin, `https://${req.headers.host}`);
      assert.equal(req.method, 'POST');
      firmwareUploads++;
      if (payload !== firmwareFixture) {
        res.statusCode = 422;
        return json({error:'file'});
      }
      firmwareVersion = 'ota-20261210-02';
      token++;
      return end(202);
    case '/api/setup/password':
      if (setup ? !setupWriter : !viewer || req.headers['x-csi-action'] !== 'viewer') return end(403);
      await wait(500);
      savedPassword = payload;
      configured = true;
      if (!setup) {
        token++;
        res.setHeader('Set-Cookie', 'mimamori_view=; Path=/; Secure; HttpOnly; Max-Age=0');
      }
      end(204);
      break;
    case '/api/setup/network': {
      if(req.method==='GET') {if(!setupReader)return end(403);json(networkStatus());break;}
      if(!setupWriter)return end(403);
      if(!configured)return end(409);
      if(networkJob.state==='connecting')return end(409);
      const input=JSON.parse(payload);assert(!('operationId' in input));
      networkStarts++;
      const id=networkStarts.toString(16).padStart(32,'0');
      if(input.direct)assert.deepEqual(input,{...directWiFi,direct:true});
      networkJob={...networkJob,state:'connecting',reason:'',mode:input.direct?'direct-sensor':'home',operationId:id,revision:networkJob.revision+1,
        ssid:input.useSaved?networkJob.savedSsid:input.ssid,useSaved:!!input.useSaved,saved:false};
      const result=networkNext;
      if(result!=='hold')setTimeout(()=>{
        if(networkJob.operationId===id && networkJob.state==='connecting')networkJob={...networkJob,state:result==='ready'?'ready':'failed',reason:result==='ready'?'':result};
      },350);
      if(networkDropStart){networkDropStart=false;res.destroy();break;}
      res.statusCode=202;json(networkStatus());break;
    }
    case '/api/setup/network/cancel': {
      if(!setupWriter)return end(403);
      const input=JSON.parse(payload);if(input.operationId!==networkJob.operationId)return end(409);
      networkJob={...networkJob,state:'cancelled'};json(networkStatus());break;
    }
    case '/api/setup/direct':
      if(req.method==='GET') {
        if(!setupReader)return end(403);
        json({...directWiFi,dashboardUrl:networkStatus().dashboardUrl,ipUrl:directHostURL,tlsSha256:networkStatus().tlsSha256});break;
      }
      if(!setupWriter || payload)return end(403);
      if(!configured)return end(409);
      networkJob={...networkJob,mode:'direct-host',state:'ready',operationId:'',saved:true};
      directViewer=true;directViewerURL=directHostURL;
      json(networkStatus());setup=false;break;
    case '/api/setup/finish': {
      if(!setupWriter || !configured)return end(403);
      const input=JSON.parse(payload);
      if(networkJob.state!=='ready' || input.operationId!==networkJob.operationId || input.revision!==networkJob.revision)return end(409);
      if(networkSaveFail){networkSaveFail=false;return end(500);}
      // A truncated reply must not be mistaken for either success or a
      // known failure. End the response so the browser cannot retry the POST.
      if(networkDropFinish){networkDropFinish=false;res.end('{"saved":');break;}
      if(!networkJob.saved)networkSaves++;
      directViewer=networkJob.mode==='direct-sensor';
      directViewerURL=directViewer?directURL:'';
      if(!directViewer)networkConfigured=true;
      networkJob={...networkJob,saved:true,savedSsid:directViewer?networkJob.savedSsid:networkJob.ssid};
      json(networkStatus());setup=false;break;
    }
    case '/api/viewer/login':
      if (setup || !configured || req.headers['x-csi-action'] !== 'viewer' || payload !== savedPassword) return end(403);
      res.setHeader('Set-Cookie', 'mimamori_view=fixture' + token + '; Path=/; Secure; HttpOnly; SameSite=Strict');
      end(204);
      break;
    case '/api/viewer/logout':
      res.setHeader('Set-Cookie', 'mimamori_view=; Path=/; Secure; HttpOnly; Max-Age=0');
      end(204);
      break;
    case '/api/debug-log':
      if (!viewer || req.headers['x-csi-action'] !== 'viewer') return end(403);
      assert.equal(req.method, 'POST');
      if (payload === 'start') {
        if (lowMemory) return end(503);
        logSession ||= 4294967295;
      } else if (payload === 'stop ' + logSession) {
        logSession = logMinutes = 0;
        logShared = false;
      } else if (logSession && logPrivate && payload === 'share ' + logSession + ' ' + logPrivate) {
        logShared = true;
      } else if (logSession && payload === 'unshare ' + logSession) {
        logShared = false;
      } else return end(409);
      json(logState());
      break;
    case '/api/diagnostics.csv':
      if (!viewer || req.headers['x-csi-action'] !== 'viewer') return end(403);
      assert.equal(req.method, 'GET');
      if (!logMinutes) return end(409);
      res.setHeader('Content-Type', 'text/csv; charset=utf-8');
      res.write(debugCsv.split('\r\n')[0] + '\r\n');
      res.end(debugCsv.split('\r\n')[1] + '\r\n');
      break;
    case '/api/status':
      if (!viewer) return end(403);
      const trial = !['idle','failed','result'].includes(calibration.phase);
      json({...measurement, calibration, ...logState(), target: 'esp32s3', wifi: true, walk: waiting ? null : 125, breath: waiting ? null : 1050, pps: 20,
        heap: 250000, minHeap: 190000, motion:waiting ? null : 65, motionDetected:trial ? null : true, motionLimit, moving: trial ? null : true, breathBlocked: true, walkLimit, breathLimit, telegramConfigured: telegram.configured, travelUntil:rules.travelUntil, recovery, stableSeconds, recoveryNotice});
      break;
    case '/api/notification/rules':
      if (!viewer || req.headers['x-csi-action'] !== 'viewer') return end(403);
      if (req.method === 'POST') {
        notificationWrites++;
        const next = JSON.parse(payload);
        if(next.rev !== rules.rev) return end(409);
        assert.equal(next.confirm,rules.legacy);
        assert.deepEqual(next,{v:4,rev:rules.rev,repeat:notificationWrites===1?7:15,confirm:rules.legacy,hit:1,hitMask:2,hitStart:1320,hitEnd:420,
          hitFrom:0,hitTo:0,idle:1,idleMask:3,idleStart:0,idleEnd:0,idleFrom:120,idleTo:180,walk:1,motion:2,breath:1,
          streak:notificationWrites===1?1440:4320,summary:1,sumStart:0,sumEnd:0});
        rules = {...rules, ...next, legacy:0, rev:rules.rev+1, enabled:1,active:3, motionNow:2, streakNow:next.streak*60};
      } else notificationReads++;
      json(rules);
      break;
    case '/api/notification/travel': {
      if (!viewer || req.headers['x-csi-action'] !== 'viewer') return end(403);
      const next = JSON.parse(payload);
      assert(Number.isInteger(next.until));
      assert.equal(typeof next.announce, 'boolean');
      await wait(500);
      if (next.until && !rules.clock) { res.statusCode=409; return json({error:'clock'}); }
      if (next.rev !== rules.rev) { res.statusCode=409; return json({error:'changed'}); }
      if (next.until && next.until <= Date.now() / 1000) return end(400);
      travelWrites++;
      rules = {...rules, rev:rules.rev+1, travelUntil:next.until, travelAnnounce:next.until ? next.announce : false};
      json(rules);
      break;
    }
    case '/api/telegram/remote':
      if (!viewer || req.headers['x-csi-action'] !== 'viewer') return end(403);
      if(req.method==='POST') {
        if (payload !== 'menu' && !payload.startsWith('display ')) remoteWrites++;
        await wait(350);
        if(payload==='display brief' || payload==='display detail') {
          if(remoteDisplayFail)return end(500);
          remoteDisplayWrites++;
          remote.statusBrief=payload==='display brief';
        }
        else if(payload==='menu' && remote.paired) remoteMenus++;
        else if(payload==='enable') remote.enabled=true;
        else if(payload==='disable') remote.enabled=false;
        else if(payload==='approve '+remote.candidate && remote.candidate) {remote.users.push(remote.candidate);remote.candidate='';remote.name='';}
        else if(payload.startsWith('remove ')) remote.users=remote.users.filter(id=>id!==payload.slice(7));
        else return end(400);
      } else remoteReads++;
      json({...remote, group:telegram.savedKind==='group'});break;
    case '/api/telegram':
      if (!viewer || req.headers['x-csi-action'] !== 'viewer') return end(403);
      if (req.method === 'POST') {
        if(payload.startsWith('begin ') && busyOnce) {busyOnce=false;res.statusCode=409;json({error:'state'});break;}
        if (payload === 'begin ' + fakeToken || payload === 'begin') {
          queueTelegram({phase:'waiting', status:'pair', bot:'MimamoriFixtureBot', nonce:code});
        } else if (payload === 'lookup') {
          queueTelegram({phase:'review', status:'sent', kind:candidateKind});
        } else if (payload === 'confirm') {
          assert.equal(telegram.phase, 'review');
          telegram = {...telegram, configured:true, savedBot:'MimamoriFixtureBot', savedKind:candidateKind, phase:'idle', status:'saved',
            changeNotice:'completed', change:{event:'completed',result:'ok',oldChat:'0',newChat:'42',utc:1800000000,count:1}};
        } else if (payload === 'language es') {
          await wait(250);
          telegram = {...telegram, language:'es'};
        } else if (payload === 'test') {
          queueTelegram({status:'sent'});
        } else if (payload === 'cancel') {
          telegram = {...telegram, phase:'idle', status:'ready'};
        } else {
          return end(400);
        }
      }
      json(telegram);
      break;
    case '/api/calibration':
      if (!viewer || req.headers['x-csi-action'] !== 'viewer') return end(403);
      assert.equal(req.method,'POST');
      if (payload === 'start' && calibration.phase==='idle')
        calibration = {id:55,phase:'exit',remaining:30,elapsed:0,peer:'router',rest:false};
      else if (['walk 55','walk-rest 55'].includes(payload) && calibration.phase==='wait')
        calibration = {...calibration,phase:'prepMove',remaining:10,rest:payload==='walk-rest 55'};
      else if (payload === 'skip 55' && calibration.phase==='rest')
        calibration = {...calibration,phase:'result',rest:false,breath:0,remaining:720};
      else if (/^apply 55 [1-7]$/.test(payload) && calibration.phase==='result') {
        const mask=Number(payload.slice(-1));
        assert.equal(mask & ~calibration.detected,0);
        if (mask & 1) walkLimit=calibration.walk;
        if (mask & 2) motionLimit=calibration.motion;
        if (mask & 4) breathLimit=calibration.breath;
        calibration = {id:0,phase:'idle'};
        return json({walkLimit, breathLimit, motionLimit, thresholdRev:++thresholdRev});
      } else if (payload === 'cancel 55') calibration = {id:0,phase:'idle'};
      else return end(409);
      end(204);
      break;
    case '/api/thresholds':
      if (!viewer || req.headers['x-csi-action'] !== 'viewer') return end(403);
      await wait(500);
      if (Number(payload.split(',')[3]) !== thresholdRev) {
        res.statusCode=409;
        return json({error:'changed'});
      }
      pendingWrites++;
      assert.equal(payload, '100,1100,55,' + thresholdRev);
      [walkLimit, breathLimit, motionLimit] = payload.split(',').map(Number);
      json({walkLimit,breathLimit,motionLimit,thresholdRev:++thresholdRev});
      break;
    default:
      end(404);
  }
});
await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
const url = 'https://127.0.0.1:' + server.address().port + '/';
writeFileSync(dir + '/profile/user.js', 'user_pref("intl.accept_languages", "ja");\n');
const ff=spawn(process.env.FIREFOX_BIN || 'firefox',['--headless','--no-remote','--profile',dir + '/profile','--remote-debugging-port','0','about:blank'], {stdio:['ignore','ignore','pipe']});
const pending=new Map();
let serial=0, ws;
const cmd=(method,params={})=>new Promise((ok,err)=>{
  const id=++serial;
  const timer=setTimeout(()=>err(Error(method+' timeout')),9000);
  pending.set(id,{ok,err,timer});ws.send(JSON.stringify({id,method,params}));
});
try {
  const endpoint=await new Promise((ok,err)=>{
    const timeout = setTimeout(() => err(Error('Firefox startup timed out')), 30000);
    ff.stderr.on('data',b=>{const m=String(b).match(/WebDriver BiDi listening on (ws:\/\/[^\s]+)/);if(m){clearTimeout(timeout);ok(m[1]);}});
    ff.once('exit',()=>{clearTimeout(timeout);err(Error('Firefox exited'));});
    ff.once('error',error=>{clearTimeout(timeout);err(error);});
  });
  ws=new WebSocket(endpoint+'/session');
  await new Promise((ok,err)=>{ws.addEventListener('open',ok,{once:true});ws.addEventListener('error',err,{once:true});});
  ws.addEventListener('message',e=>{const msg=JSON.parse(e.data), waiter=pending.get(msg.id);
    if(!waiter)return;pending.delete(msg.id);clearTimeout(waiter.timer);if(msg.type==='error')waiter.err(Error(msg.message));else waiter.ok(msg.result);
  });
  await cmd('session.new',{capabilities:{alwaysMatch:{acceptInsecureCerts:true}}});
  let context=(await cmd('browsingContext.getTree')).contexts[0].context;
  const js=async expression=>{const r=await cmd('script.evaluate',{context,target:{context},expression,awaitPromise:true});if(r.type==='exception')throw Error('Page script error '+JSON.stringify(r.exceptionDetails));return r.result.value;};

  // Keep the clock in Node because the audio tests control the page's clock.
  // Only observe state here. Do not retry a click, submit or other side effect.
  const waitFor = async (condition, timeout = 2000) => {
    const deadline = performance.now() + timeout;
    while (!await js(condition)) {
      if (performance.now() >= deadline) assert.fail('Timed out waiting for ' + condition);
      await wait(40);
    }
  };
  const waitEnabled = id => waitFor(`!get(${JSON.stringify(id)}).disabled`);
  const openDetails = async (id, control) => {
    // The toggle event starts the request on the next task. Waiting only for
    // an enabled control could otherwise accept data from the previous open.
    await js(`new Promise(resolve => {
      const details = get(${JSON.stringify(id)});
      if (details.open) throw Error('Section already open');
      details.addEventListener('toggle', () => resolve(true), {once:true});
      details.open = true;
    })`);
    await waitEnabled(control);
  };
  const page = async (address = url) => {
    await cmd('browsingContext.navigate', {context, url:address, wait:'complete'});
    await waitFor("!get('login').hidden || (setupActive && !!networkState && !networkReading) || (signedIn && !!last && !reading)");
  };
  const switchLanguage = async language => {
    await js(`get('pageLanguage').value=${JSON.stringify(language)};get('pageLanguage').dispatchEvent(new Event('change'))`);
    await waitFor(`!get('pageLanguage').disabled && document.documentElement.lang === ${JSON.stringify(language)}`, 1500);
  };
  const openSettings = async () => {
    await js("get('settingsToggle').click()");
    await waitFor("!get('settingsToggle').disabled && !get('settings').hidden");
  };
  const refreshStatus = async () => {
    await waitFor("!reading && !calBusy && !debugBusy && !get('settingsToggle').disabled");
    await js('poll()');
    await waitFor('!reading');
  };
  const capture = async (name, id) => {
    if (!process.env.MIMAMORI_SCREENSHOT_DIR) return;
    await js('document.getElementById(' + JSON.stringify(id) + ').scrollIntoView()');
    const shot = {context, origin:'viewport'};
    if (id === 'calibrationPanel') {
      shot.origin = 'document';
      shot.clip = JSON.parse(await js(`(() => {
        const r = get('calibrationPanel').getBoundingClientRect();
        return JSON.stringify({type:'box', x:r.left + scrollX, y:r.top + scrollY, width:r.width, height:r.height});
      })()`));
    }
    const result = await cmd('browsingContext.captureScreenshot', shot);
    writeFileSync(process.env.MIMAMORI_SCREENSHOT_DIR + '/' + name + '.png', Buffer.from(result.data,'base64'));
  };
  const state = (id, prop) => js('document.getElementById(' + JSON.stringify(id) + ').' + prop);
  const clickSound = async (name, enable) => {
    const id = name + 'SoundEnabled';
    const position = JSON.parse(await js(`(() => {
      const input=document.getElementById(${JSON.stringify(id)}); input.scrollIntoView({block:'center'});
      const rect=input.getBoundingClientRect();return JSON.stringify({x:Math.round(rect.x+rect.width/2),y:Math.round(rect.y+rect.height/2)});
    })()`));
    await cmd('input.performActions',{context,actions:[{type:'pointer',id:'sound-pointer',parameters:{pointerType:'mouse'},actions:[
      {type:'pointerMove',origin:'viewport',...position},{type:'pointerDown',button:0},{type:'pointerUp',button:0}]}]});
    await cmd('input.releaseActions',{context});
    // The UI allows up to three seconds for the native audio device to start.
    if (enable) await waitFor(`tuningSounds.${name}.enabled && soundContext?.state === 'running' && soundContext.currentTime > 0`, 3000);
  };
  const submit = (id, field, value) => js(`document.querySelector(${JSON.stringify(field)}).value=${JSON.stringify(value)};document.getElementById(${JSON.stringify(id)}).requestSubmit()`);
  const login = async password => {
    await submit('login', '#password', password);
    await waitFor("!get('dashboard').hidden && !!last && !reading");
  };
  await cmd('browsingContext.setViewport', {context, viewport: {width: 390, height: 840}});
  const {script: legacyApis} = await cmd('script.addPreloadScript', {
    contexts: [context],
    functionDeclaration: '() => { Object.hasOwn = undefined; AbortSignal.timeout = undefined; }',
  });
  await page();
  assert.equal(await state('setup', 'hidden'), false, 'Compressed setup opens without newer browser APIs');
  assert.ok(await js('document.querySelector("header h1 img").naturalWidth > 0'), 'Embedded logo loads under the dashboard CSP');
  assert.ok(await js(`document.querySelector('link[rel="icon"]').href.startsWith('data:image/svg+xml;base64,')`));
  await cmd('script.removePreloadScript', {script: legacyApis});
  assert.equal(await js('document.querySelectorAll("#admin, #thresholdAdmin, #key").length'), 0);
  assert.equal(await state('setupChoices', 'hidden'), false);
  assert.equal(await state('setupPanel', 'hidden'), true);
  assert.match(await state('chooseHome', 'textContent'), /家庭のWi-Fi（通常）/);
  assert.match(await state('chooseDirect', 'textContent'), /スマホと直結（実験用）[\s\S]*1〜2台/);
  assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'), true);
  await capture('setup-modes', 'setup');
  await js("get('chooseDirect').click()");
  assert.equal(await state('setupPasswordDetails', 'open'), true);
  assert.equal(await state('savePassword','innerText'),'パスワードを保存');
  assert.equal(await state('chooseSensor', 'hidden'), false);
  await capture('setup-direct', 'setup');
  await js("get('chooseSensor').click()");
  assert.equal(await state('setupPanel', 'hidden'), false);
  assert.equal(await state('setupNetwork', 'hidden'), true);
  await js("get('setupBack').click();get('setupBack').click();get('chooseHome').click()");
  assert.equal(await state('setupPanel', 'hidden'), false);
  assert.equal(await state('savePassword','innerText'),'① パスワードを保存');
  assert.match(await state('setupIntro','innerText'),/④.*スマホ.*ESP32の設定用Wi-Fi/);
  assert.equal(await state('finish', 'disabled'), true);
  await js("get('newPassword').value='UnsavedFixture123'");
  await switchLanguage('zh-Hans');
  assert.equal(await state('newPassword', 'value'), 'UnsavedFixture123');
  assert.match(await state('setup', 'textContent'), /初始设置/);
  assert.match(await state('setupPasswordLabel', 'textContent'), /仪表板密码/);
  await capture('setup-zh-hans', 'setup');
  await page();
  assert.equal(await js('document.documentElement.lang'), 'zh-Hans');
  assert.match(await state('chooseDirect', 'textContent'), /手机直连（实验用）/);
  await switchLanguage('ja');
  await js("get('chooseHome').click()");
  for (const [password, message] of [
    ['あ'.repeat(11), /12文字/],
    ['😀'.repeat(6), /12文字/],
    ['a'.repeat(73), /72バイト/],
    ['あ'.repeat(24) + 'x', /72バイト/],
    ['a'.repeat(12) + '\u0000', /使えない文字/],
    ['a'.repeat(12) + '\ud800', /使えない文字/],
  ]) {
    await submit('passwordSetup', '#newPassword', password);
    assert.match(await state('passwordStatus', 'textContent'), message);
    assert.equal(await state('setupPanel', 'disabled'), false);
    assert.equal(savedPassword, '');
  }
  await submit('passwordSetup', '#newPassword', fixturePassword);
  assert.equal(await state('passwordStatus', 'textContent'), 'パスワードを保存中…');
  assert.equal(await state('setupPanel', 'disabled'), true);
  await waitFor("!get('setupPanel').disabled && !networkReading");
  assert.equal(await state('passwordStatus', 'textContent'), 'パスワードを保存しました');
  assert.equal(await state('finish', 'disabled'), true);
  const address = new URL(await setupNetworkChecks(js,state,wait,page,capture,networkFixture));
  await switchLanguage('en');
  assert.match(await state('handoffNext','innerText'),/step 4.*?Wi-Fi.*?verification QR.*?new tab/s);
  assert.equal(await state('setupDashboard','textContent'),address.origin+'/?lang=en');
  await switchLanguage('ja');
  assert.equal(address.origin, 'https://192.168.1.123');
  const portal = context;
  context = (await cmd('browsingContext.create', {type:'tab'})).context;
  await cmd('browsingContext.close', {context:portal});
  await cmd('browsingContext.setViewport', {context, viewport:{width:390,height:840}});
  // The fixture serves both device addresses on loopback. Preserve the copied path and language.
  await page(new URL(address.pathname + address.search, url).href);
  assert.equal(await state('login','hidden'),false);
  await switchLanguage('en');
  assert.equal(await state('login', 'hidden'), false);
  assert.match(await state('login', 'textContent'), /Log in/);
  await submit('login', '#password', 'InvalidFixturePassword');
  await waitFor("!get('password').readOnly");
  assert.match(await state('loginStatus', 'textContent'), /password doesn't match/);
  await switchLanguage('ja');
  assert.equal(await state('loginStatus', 'textContent'), 'パスワードが一致しません。');
  await page();
  assert.equal(await js('document.documentElement.lang'), 'ja');
  await login(fixturePassword);
  assert.equal(await state('dashboard', 'hidden'), false);
  assert.equal(await state('walkScore', 'textContent'), '強さ —');
  assert.equal(await state('walkApplied', 'textContent'), '基準 90');
  assert.equal(await state('breathApplied', 'textContent'), '基準 900');
  assert.equal(await state('settingsToggle', 'textContent'), '⚙️ 設定');
  assert.equal(await state('monitor', 'textContent'), '時刻合わせ中');
  measurement = {measurementReady:false, measurementSeconds:29};
  waiting = false;
  // Verify the real periodic refresh at both ends. For intermediate fixtures
  // run the same request and render path without waiting for the next tick.
  await wait(1150);
  assert.equal(await state('monitor','textContent'), '計測準備 29/30秒');
  measurement = {measurementReady:false, measurementSeconds:9, measurementRequired:10};
  await refreshStatus();
  assert.equal(await state('monitor','textContent'), '計測準備 9/10秒');
  await switchLanguage('en');
  assert.equal(await state('monitor','textContent'), 'Preparing monitoring (9/10 s)');
  await switchLanguage('ja');
  measurement = {measurementReady:true, measurementSeconds:10, measurementRequired:30};
  await refreshStatus();
  assert.equal(await state('monitor','textContent'), '🟢 計測中');
  assert.equal(await state('recoveryNotice','textContent'), '時刻合わせ中');
  measurement = {measurementReady:true, measurementSeconds:30};
  await refreshStatus();
  assert.equal(await state('monitor','textContent'), '🟢 計測中');
  assert.equal(await state('recoveryNotice','textContent'), '時刻合わせ中');
  recovery = 'csi'; stableSeconds = 12;
  await refreshStatus();
  assert.equal(await state('monitor','textContent'), '🟢 計測中');
  assert.equal(await state('recoveryNotice','textContent'), '通知の準備中');
  measurement = {};
  waiting = true;
  await refreshStatus();
  assert.equal(await state('monitor', 'textContent'), '計測準備 12/30秒');
  assert.equal(await state('recoveryNotice','textContent'), '計測待ち');
  recoveryNotice = 'retry';
  await refreshStatus();
  assert.equal(await state('recoveryNotice','textContent'), '再接続後に送信');
  recovery = 'ready'; recoveryNotice = 'accepted';
  waiting = false;
  await wait(1100);
  assert.equal(await state('monitor','textContent'), '🟢 計測中');
  assert.equal(await state('recoveryNotice','textContent'), '✅ Telegram受付済み');
  assert.equal(await state('quality', 'textContent'), '受信中 · 20件/秒');
  assert.equal(await state('walkState', 'textContent'), '🟢 反応あり');
  assert.equal(await state('breathState', 'textContent'), '動きの影響あり');
  assert.equal(await state('settings', 'hidden'), true);
  assert.equal(await state('graphHelp','open'),false);
  assert.equal(await state('diagnostics','open'),false);
  await capture('overview','dashboard');
  const openDebugSettings = async () => {
    assert.equal(await state('debugSettings','hidden'),true);
    await openSettings();
    assert.equal(await state('debugSettings','hidden'),false);
    await js("get('debugLog').open=true");
  };
  const pressDebug = async id => {
    assert.equal(await js("!get('" + id + "').disabled && !!get('" + id + "').getClientRects().length"), true, id);
    await js("get('" + id + "').click()");
    await waitFor('!debugBusy');
  };
  assert.equal(await state('debugBadge', 'textContent'), 'オフ');
  await openDebugSettings();
  lowMemory = true;
  await pressDebug('debugStart');
  assert.match(await state('debugStatus', 'textContent'), /メモリが不足/);
  assert.equal(logSession, 0);
  lowMemory = false;
  await pressDebug('debugStart');
  assert.equal(logSession, 4294967295);
  assert.equal(await state('debugDownload', 'disabled'), true);
  assert.equal(await state('debugTelegram','hidden'),true);
  assert.equal(await state('debugShareUnavailable','hidden'),false);
  await js("get('settingsToggle').click()");
  assert.equal(await state('debugSettings','hidden'),true);
  assert.equal(await state('debugLog','open'),false);
  assert.equal(logSession,4294967295);
  logPrivate = 77;
  logMinutes = 720;
  await page();
  assert.match(await state('debugBadge', 'textContent'), /記録中 · 720\/720/);
  await openDebugSettings();
  await switchLanguage('en');
  assert.equal(await state('debugDownload','textContent'), 'Save CSV');
  assert.match(await state('debugShareHelp','textContent'), /Menu → Settings → Get debug log/);
  assert.equal(await state('debugShare','checked'),false);
  await pressDebug('debugShare');
  assert.equal(logShared,true);
  await page();
  await openDebugSettings();
  assert.equal(await state('debugShare','checked'),true);
  await pressDebug('debugShare');
  assert.equal(logShared,false);
  // A stale tab may not grant a replacement recipient access.
  await js("debugPrivate = 76; get('debugShare').click()");
  await waitFor('!debugBusy');
  assert.equal(logShared,false);
  assert.equal(await state('debugShare','checked'),false);
  await wait(1200);
  await pressDebug('debugShare');
  assert.equal(logShared,true);
  await switchLanguage('ja');
  // Inspect the actual Blob and download attribute without saving a file on the test host.
  await js("window.savedClick=HTMLAnchorElement.prototype.click; window.savedURL=URL.createObjectURL; " +
           "URL.createObjectURL=b=>{window.savedCsv=b;return savedURL(b)}; " +
           "HTMLAnchorElement.prototype.click=function(){window.savedName=this.download}");
  await pressDebug('debugDownload');
  assert.equal(await js('savedCsv.text()'), debugCsv);
  assert.match(await js('savedName'), /^mamorimi-.*\.csv$/);
  await js('HTMLAnchorElement.prototype.click=savedClick;URL.createObjectURL=savedURL');
  assert.equal(logMinutes, 720);
  await pressDebug('debugStop');
  assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'),true);
  await capture('debug-log','debugLog');
  await pressDebug('debugCancel');
  assert.equal(await state('debugConfirm','hidden'),true);
  assert.equal(logMinutes,720);
  await pressDebug('debugStop');
  logShared = false;
  logSession = 123; // Another viewer restarted recording at the confirmation prompt.
  await wait(1200);
  assert.equal(await state('debugConfirm','hidden'),true);
  assert.equal(await state('debugShare','checked'),false);
  await pressDebug('debugStop');
  await pressDebug('debugErase');
  assert.equal(logSession,0);
  assert.equal(await state('debugBadge','textContent'),'オフ');
  await js("get('settingsToggle').click()");
  assert.equal(await state('debugSettings','hidden'),true);
  console.log('Debug log verified: low memory, reload, CSV, Telegram opt-in and changed recipient, confirmation, stale session, stop and delete.');
  // The ESP owns the job. Closing settings or reconnecting cannot restart the clock.
  const expectPhase = phase => waitFor(`!calBusy && !get('calControls').disabled && last?.calibration.phase === ${JSON.stringify(phase)}`, 3000);
  const calPress = async (id, phase) => {
    assert.ok(await js("!get('" + id + "').disabled && !!get('" + id + "').getClientRects().length"), id);
    await js("get('" + id + "').click()");
    await expectPhase(phase);
  };
  const calPhase = async (phase,remaining,extras={}) => {
    calibration = {...calibration,phase,remaining,...extras};
    await js('poll()');
    await expectPhase(phase);
    assert.ok(await js('document.documentElement.scrollWidth <= innerWidth'),phase);
  };
  assert.equal(await state('calibrationPanel','hidden'),true);
  await openSettings();
  await js("get('calibration').open=true");
  assert.equal(await state('calGuide','open'),false);
  assert.match(await state('calControls','innerText'),/30秒以内/);
  assert.match(await state('calControls','innerText'),/検知と集計を休止.*ゼロから/);
  assert.doesNotMatch(await state('calControls','innerText'),/扉や家電/);
  await capture('cal-intro','calibrationPanel');
  await js("get('calGuide').open=true");
  assert.match(await state('calControls','innerText'),/本体とルーターの間も空けて/);
  assert.match(await state('calControls','innerText'),/スマホがルーター/);
  await capture('cal-guide','calibrationPanel');
  await calPress('calStart','exit');
  assert.equal(await state('calManual','hidden'),true);
  assert.match(await state('calHelp','textContent'),/\d\d:\d\d:\d\d/);
  assert.equal(await state('calGuide','open'),false);
  assert.doesNotMatch(await state('calControls','innerText'),/準備と手順|検知と集計/);
  await capture('cal-exit','calibrationPanel');
  await calPhase('warmup',25,{elapsed:35});
  assert.match(await state('calTimer','textContent'),/戻る目安 \d\d:\d\d:\d\d/);
  assert.match(await state('calHelp','textContent'),/同じWi-Fi/);
  assert.equal(await state('calBar','hidden'),true);
  await capture('cal-empty','calibrationPanel');
  await js("get('settingsToggle').click()");
  assert.equal(await state('calibrationPanel','hidden'),false);
  await calPhase('quiet',29,{elapsed:91,peer:'phone'});
  assert.match(await state('calPeer','textContent'),/置いたまま/);
  assert.doesNotMatch(await state('calControls','innerText'),/手元に|ルーター/);
  await calPhase('confirm',37,{elapsed:128,streak:8});
  assert.match(await state('calTimer','textContent'),/戻る目安/);
  assert.doesNotMatch(await state('calControls','innerText'),/残り|連続/);
  await js("render(null)");
  assert.ok(await state('calControls','disabled'));
  assert.match(await state('calTimer','textContent'),/再接続中/);
  calibration.phase='wait';
  calibration.remaining=540;
  await page();
  await expectPhase('wait');
  assert.equal(await state('calibration','open'),true);
  assert.equal(await state('settings','hidden'),true);
  assert.equal(await state('calibrationPanel','hidden'),false);
  assert.match(await state('calTimer','textContent'),/開始期限まで 9:00/);
  assert.equal(await state('calRest','checked'),false);
  assert.equal(await state('calCues','textContent'),'');
  await capture('cal-wait','calibrationPanel');
  for (const lang of ['en','zh-Hans','es']) {
    await switchLanguage(lang);
    assert.doesNotMatch(await state('calControls','innerText'),/[ぁ-んァ-ン]/);
    assert.ok(await js('document.documentElement.scrollWidth <= innerWidth'));
  }
  await switchLanguage('ja');
  await clickSound('cal', true);
  assert.equal(await js('tuningSounds.cal.enabled'),true);
  assert.match(await state('calCues','textContent'),/1音.*2音.*4音/);
  assert.doesNotMatch(await state('calCues','textContent'),/3音/);
  await js("get('calRest').click()");
  assert.match(await state('calCues','textContent'),/3音で着席/);
  await capture('cal-sound','calibrationPanel');
  await calPress('calWalk','prepMove');
  assert.equal(calibration.rest,true);
  await js(`window.cueCount=0; window.originalTone=soundTone;
    soundTone=(name,confirmation)=>{
      const played=originalTone(name,confirmation);
      if (played && name==='cal') ++cueCount;
      return played;
    }`);
  await calPhase('move',45,{moveParts:1});
  assert.equal(await js('cueCount'),1);
  await js('poll()');
  assert.equal(await js('cueCount'),1);
  assert.match(await state('calProgress','textContent'),/1\/3/);
  assert.match(await state('calControls','innerText'),/普段どおり.*歩いて/);
  assert.doesNotMatch(await state('calControls','innerText'),/Wi-Fi|テザリング|1音|休止|確認音/);
  await capture('cal-move','calibrationPanel');
  await calPhase('prepCross',10,{moveParts:3});
  assert.equal(await js('cueCount'),3);
  assert.match(await state('calHelp','textContent'),/本体とスマホ/);
  await calPhase('cross',29,{crossParts:2});
  assert.match(await state('calTitle','textContent'),/本体とスマホの間を何度か横切ります/);
  await capture('cal-cross','calibrationPanel');
  await calPhase('rest',110,{crossParts:3,restValid:0});
  assert.match(await state('calHelp','textContent'),/最初の1分/);
  assert.equal(await js('cueCount'),6);
  await calPhase('rest',42,{restValid:16});
  await capture('cal-rest','calibrationPanel');
  const trial = {id:55,valid:179,missing:1,eligible:7,moveParts:3,crossParts:2,restValid:58,
    restHits:44,walk:72,motion:52,breath:430,detected:7};
  await calPhase('result',851,trial);
  assert.equal(await js('cueCount'),10);
  await js('soundTone=originalTone');
  await wait(950);
  assert.equal(await js('soundContext===null'),true);
  assert.equal(await js('calSelection()'),7);
  assert.match(await state('calTimer','textContent'),/14:11/);
  assert.match(await state('calWalkValues','textContent'),/90.*72/);
  assert.equal(await state('calDetails','open'),false);
  assert.doesNotMatch(await state('calControls','innerText'),/受信は良好|現在 90/);
  assert.match(await state('calWalkVerdict','textContent'),/感度を上げる/);
  assert.match(await state('calMotionVerdict','textContent'),/感度を下げる/);
  await capture('cal-result','calibrationPanel');
  await js("get('calDetails').open=true");
  await cmd('browsingContext.setViewport',{context,viewport:{width:360,height:720}});
  assert.match(await state('calControls','innerText'),/受信は良好.*179\/180/);
  await capture('cal-details','calibrationPanel');
  for (const lang of ['en','zh-Hans','es']) {
    await switchLanguage(lang);
    assert.doesNotMatch(await state('calResults','innerText'),/[ぁ-んァ-ン]/);
    assert.ok(await js('document.documentElement.scrollWidth <= innerWidth'));
  }
  await switchLanguage('ja');
  await js("get('calUseMotion').click()");
  await js('poll()');
  assert.equal(await js('calSelection()'),5);
  await calPress('calApply','idle');
  assert.deepEqual([walkLimit,motionLimit,breathLimit],[72,40,430]);
  assert.match(await state('calFeedback','textContent'),/保存/);
  assert.equal(await state('calManual','hidden'),false);
  walkLimit=90;breathLimit=900;
  // A short check on home Wi-Fi needs no sound or stillness instructions.
  await calPhase('wait',540,{id:55,peer:'router'});
  assert.equal(await state('calSoundEnabled','checked'),false);
  await capture('cal-home-wait','calibrationPanel');
  await calPress('calWalk','prepMove');
  await calPhase('move',45,{moveParts:1});
  assert.equal(await state('calCues','textContent'),'');
  await capture('cal-home-move','calibrationPanel');
  await calPhase('cross',29,{crossParts:2});
  assert.match(await state('calTitle','textContent'),/本体とルーターの間を何度か横切ります/);
  assert.doesNotMatch(await state('calControls','innerText'),/スマホ|呼吸|着席/);
  await capture('cal-home-cross','calibrationPanel');
  for (const lang of ['en','zh-Hans','es']) {
    await switchLanguage(lang);
    assert.doesNotMatch(await state('calControls','innerText'),/[ぁ-んァ-ン]|\{path\}/);
    assert.ok(await js('document.documentElement.scrollWidth <= innerWidth'));
  }
  await switchLanguage('ja');
  await calPhase('result',830,{...trial,rest:false,breath:0,detected:3});
  assert.equal(await js('calSelection()'),3);
  await capture('cal-home-result','calibrationPanel');
  await calPress('calCancel','idle');
  await calPhase('wait',520,{id:55,peer:'sensor'});
  assert.match(await state('calPeer','textContent'),/2台/);
  await capture('cal-wait-basic','calibrationPanel');
  await calPress('calWalk','prepMove');
  assert.equal(calibration.rest,false);
  await calPhase('result',740,{...trial,rest:false,motion:0,breath:0,moveParts:1,detected:1});
  assert.equal(await state('calUseMotion','disabled'),true);
  assert.equal(await state('calUseBreath','disabled'),true);
  assert.equal(await js('calSelection()'),1);
  assert.doesNotMatch(await state('calControls','innerText'),/呼吸の候補/);
  await capture('cal-basic','calibrationPanel');
  await js("get('calUseWalk').click()");
  assert.ok(await state('calApply','disabled'));
  await calPress('calCancel','idle');
  assert.match(await state('calFeedback','textContent'),/変更せず/);
  assert.equal(walkLimit,90);
  await calPhase('rest',92,{...trial,rest:true,detected:3});
  await calPress('calSkip','result');
  assert.equal(await js('calSelection()'),3);
  await calPress('calCancel','idle');
  await calPhase('result',602,{...trial,detected:0,walk:0,motion:0,breath:0,rest:true,eligible:2});
  assert.ok(await state('calApply','hidden'));
  assert.match(await state('calWalkVerdict','textContent'),/変動/);
  assert.match(await state('calMotionVerdict','textContent'),/反応が少ない/);
  assert.match(await state('calBreathVerdict','textContent'),/比較/);
  await capture('cal-retry','calibrationPanel');
  await calPhase('failed',0,{id:55,reason:'link'});
  assert.match(await state('calHelp','textContent'),/本体の通信/);
  await calPress('calCancel','idle');
  await cmd('browsingContext.setViewport',{context,viewport:{width:390,height:840}});
  await page();
  console.log('Calibration verified: offline return, activity, crossing, optional rest, audio, partial save and retry.');
  // Raw graph levels and confirmed states can differ in either direction.
  const confirmed = await js(`(() => {
    const before=last;
    render({...before, walk:75, moving:true, motion:120, motionDetected:null,
      breath:800, breathing:false, breathBlocked:false});
    const result=['walkState','motionState','breathState','motionScore'].map(id=>get(id).textContent);
    render({...before,breath:800,breathing:null,breathBlocked:false});
    result.push(get('breathState').textContent);
    render(before);
    return JSON.stringify(result);
  })()`);
  assert.deepEqual(JSON.parse(confirmed),['🟢 反応あり','確認待ち','⚪ 反応なし','強さ 120','確認待ち']);
  await js(`(async () => {
    for(let i=0;reading && i<200;i++)await new Promise(resolve=>setTimeout(resolve,10));
    if(reading)throw Error('status request did not finish');
    window.__savedStatusFetch=window.fetch;
    window.fetch=(path,init)=>path==='/api/status'
      ? new Promise(resolve=>{window.__replyOldStatus=()=>resolve(new Response('',{status:403}));})
      : __savedStatusFetch(path,init);
    poll();
  })()`);
  await js("get('logout').click()"); await waitFor("!get('login').hidden");
  assert.equal(await state('login','hidden'),false);
  // This login deliberately has an outstanding status request from the old session.
  await submit('login','#password',fixturePassword);
  await waitFor("!get('dashboard').hidden");
  assert.equal(await state('dashboard','hidden'),false);
  await js('window.fetch=__savedStatusFetch;__replyOldStatus()'); await waitFor('!reading');
  assert.equal(await state('dashboard','hidden'),false,'A delayed status reply from the old session must not log out the new session.');
  await wait(1100);
  console.log('Delayed status reply verified across logout and login.');
  configFailure = true;
  await js("document.getElementById('settingsToggle').click()");
  assert.equal(await state('settingsToggle','textContent'), '開いています…');
  assert.equal(await state('settingsToggle','disabled'), true);
  assert.equal(await state('settingsState','textContent'), '読み込み中…');
  await waitEnabled('settingsToggle');
  assert.equal(await state('settings','hidden'), true);
  assert.match(await state('settingsState','textContent'), /もう一度/);
  assert.equal(await state('settingsToggle','disabled'), false);
  configFailure = false;
  await openSettings();
  assert.equal(await state('settings','hidden'), false);
  assert.equal(await state('accessLinks','hidden'),false);
  assert.equal(await state('dashboardLink','href'),'https://192.168.1.123/');
  assert.equal(await state('backupAddress','textContent'),'https://mamorimi-012345abcdef.local/');
  assert.equal(await state('tlsFingerprint','textContent'),'ab'.repeat(32));
  assert.equal(await state('settingsState','dataset.pending'), 'false');
  await capture('graphs','walkState');
  assert.equal(await state('walkTuning', 'hidden'), false);
  assert.equal(await state('breathTuning', 'hidden'), false);
  assert.equal(await state('soundHelp','open'),false);
  assert.equal(await js("document.getElementById('thresholdSave').getClientRects().length>0"),true);
  assert.equal(await state('dashboardPassword', 'hidden'), false);
  await tuningSoundChecks(js,state,wait,clickSound);
  await capture('sound-controls','motionSoundControls');
  await capture('threshold-save','thresholdSave');
  const renderedPreview = await js(`(() => {
    const canvas = document.getElementById('walkChart');
    const before = canvas.toDataURL();
    const walk = document.getElementById('walkLimit');
    walk.value = '1e2';
    walk.dispatchEvent(new Event('input'));
    document.getElementById('breathLimit').value = '1100';
    document.getElementById('motionLimit').value = '55';
    return before !== canvas.toDataURL();
  })()`);
  assert.equal(renderedPreview, true);
  await js("document.getElementById('settings').requestSubmit()");
  assert.equal(await state('thresholdStatus', 'textContent'), '保存中…');
  assert.equal(await state('thresholdSave', 'disabled'), true);
  await waitEnabled('settingsToggle');
  assert.equal(pendingWrites, 1);
  assert.equal(await state('thresholdStatus', 'textContent'), '✅ 基準を保存しました');
  assert.equal(await state('walkApplied', 'textContent'), '基準 100');
  assert.equal(await state('breathApplied', 'textContent'), '基準 1100');
  // A Telegram save updates the graph, but must not rebase a stale form.
  ++thresholdRev;
  walkLimit=101;
  await refreshStatus();
  await js("get('settings').requestSubmit()"); await waitEnabled('settingsToggle');
  assert.equal(pendingWrites, 1);
  assert.match(await state('thresholdStatus','textContent'), /別の画面/);
  assert.equal(await state('thresholdSave','disabled'),true);
  assert.equal(await state('walkLimit','value'),'100');
  await js("get('thresholdReload').click()"); await waitEnabled('settingsToggle');
  assert.equal(await state('walkLimit','value'),'101');
  assert.equal(await state('thresholdSave','disabled'),false);
  await js("get('walkLimit').value=100; get('settings').requestSubmit()"); await waitEnabled('settingsToggle');
  assert.equal(pendingWrites, 2);
  assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'), true);

  assert.equal(await state('notificationSettings','hidden'), false);
  assert.equal(notificationReads, 0);
  const set = (id, attr, value) => js(`document.getElementById(${JSON.stringify(id)})[${JSON.stringify(attr)}]=${JSON.stringify(value)}`);
  await openDetails('ruleDetails', 'ruleFields');
  assert.equal(notificationReads, 1);
  const submitRules = async () => {
    await js("get('rulesForm').requestSubmit()");
    await waitEnabled('ruleFields');
  };
  assert.equal(await state('hitEnabled','checked'),false);
  assert.equal(await state('idleEnabled','checked'),false);
  assert.equal(await state('ruleState','textContent'),'自動通知：オフ');
  for(const id of ['hitEnabled','idleEnabled','ruleSummary','idleExclude']) await set(id,'checked',true);
  for(const id of ['hitSignal0','hitSignal1']) await set(id,'checked',false);
  await submitRules();
  assert.equal(notificationWrites,0);
  assert.match(await state('hitError','textContent'),/1つ以上/);
  await js("document.getElementById('hitSignal1').click()");
  assert.equal(await state('need0','disabled'),true);
  assert.equal(await state('need1','disabled'),false);
  for (const [id,value] of Object.entries({hitPeriod:'custom',hitStart:'22:00',hitEnd:'07:00',need1:'2',idlePeriod:'morning'}))
    await set(id,'value',value);
  await submitRules();
  assert.equal(notificationWrites,0);
  assert.match(await state('idleError','textContent'),/終日/);
  await set('idlePeriod','value','all');
  assert.equal(await state('hitRepeat','value'),'0');
  await set('hitEdit','open',true);
  await set('hitRepeat','value','custom');
  for(const value of ['','0','1.5','4321']) {
    await set('repeatMinutes','value',value);
    await submitRules();
    assert.equal(notificationWrites,0);
    assert.match(await state('hitError','textContent'),/4320/);
  }
  await set('repeatMinutes','value','7');
  await submitRules();
  assert.equal(notificationWrites,1);
  assert.equal(await state('ruleStatus','textContent'),'✅ 通知設定を保存しました。');
  assert.match(await state('ruleTotals','textContent'),/動き 2回/);
  await set('ruleDetails','open',false);
  await openDetails('ruleDetails', 'ruleFields');
  assert.equal(notificationReads,2);
  assert.equal(await state('hitStart','value'),'22:00');
  assert.equal(await state('hitEnd','value'),'07:00');
  assert.equal(await state('hitSignal0','checked'),false);
  assert.equal(await state('idleSignal0','checked'),true);
  assert.match(await state('hitPreview','textContent'),/動き 2回/);
  assert.match(await state('hitPreview','textContent'),/7分後/);
  assert.equal(await state('hitRepeat','value'),'custom');
  assert.equal(await state('repeatMinutes','value'),'7');
  assert.match(await state('idleExample','textContent'),/明日 08:30/);
  await capture('selection','ruleDetails');
  for(const lang of ['en','zh-Hans','es','ja']) {
    await switchLanguage(lang);
    assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'),true);
    assert.match(await state('idleExample','textContent'),/08:30/);
    if(lang !== 'ja') assert.doesNotMatch(await state('rulesForm','textContent'),/[ぁ-んァ-ン]/);
  }
  await set('idleEdit','open',true);
  await set('idleDuration','value','custom');
  await set('hitRepeat','value','15');
  await set('idleHours','value','72');
  await set('idleMinutes','value','1');
  await submitRules();
  assert.equal(notificationWrites,1);
  assert.match(await state('idleError','textContent'),/72時間/);
  await set('idleMinutes','value','0');
  await submitRules();
  assert.equal(notificationWrites,2);
  assert.equal(await state('idleDuration','value'),'4320');
  assert.equal(await state('hitRepeat','value'),'15');
  assert.equal(await state('repeatCustom','hidden'),true);
  assert.match(await state('ruleTotals','textContent'),/連続 72時間/);
  rules.rev++;
  rules.legacy=1;
  Object.assign(rules,{oldMask:3,oldCounts:2,quiet:90,oldStreak:0,all:0});
  await submitRules();
  assert.equal(await state('ruleReload','hidden'),false);
  await js("document.getElementById('ruleReload').click()");
  await waitEnabled('ruleFields');
  assert.match(await state('previousRules','textContent'),/合計90分/);
  await submitRules();
  assert.equal(notificationWrites,3);
  assert.match(await state('ruleStatus','textContent'),/違い/);
  await set('ruleMigrate','checked',true);
  await submitRules();
  assert.equal(notificationWrites,4);
  assert.equal(await state('ruleLegacy','hidden'),true);
  await set('idleEdit','open',false);
  // A subsequent Telegram save should be reflected in the next GET.
  Object.assign(rules,{rev:rules.rev+1,hitMask:1,hitStart:360,hitEnd:720,streak:95,idleFrom:1380,idleTo:60});
  await set('ruleDetails','open',false);
  await openDetails('ruleDetails', 'ruleFields');
  assert.equal(await state('hitPeriod','value'),'morning');
  assert.equal(await state('idleDuration','value'),'custom');
  assert.equal(await state('idleHours','value'),'1');
  assert.equal(await state('idleMinutes','value'),'35');
  assert.match(await state('idlePreview','textContent'),/23:00〜翌日01:00/);
  assert.equal(await state('motionTuning','hidden'),false);
  assert.match(await state('motionState','textContent'),/反応あり/);
  assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'), true);
  assert.equal(await state('travelFields','disabled'), true);
  await openDetails('travelDetails', 'travelRefresh');
  assert.equal(await state('travelFields','disabled'), false);
  assert.equal(await state('travelAnnounce','checked'), false);
  assert.equal(await state('travelState','textContent'), '旅行モード：オフ');
  assert.equal(await state('travelEnd','hidden'), true);
  await js("document.getElementById('travelForm').requestSubmit()");
  await wait(200);
  assert.equal(travelWrites, 0);
  await set('travelWhen','value','2020-01-01T12:00');
  await js("document.getElementById('travelForm').requestSubmit()");
  assert.equal(await state('travelStatus','textContent'), '保存中…');
  assert.equal(await state('travelFields','disabled'), true);
  await waitEnabled('travelRefresh');
  assert.equal(travelWrites, 0);
  assert.match(await state('travelStatus','textContent'), /現在より後/);
  assert.equal(await state('travelFields','disabled'), false);

  const until = Math.floor(Date.now() / 60000) * 60 + 3600;
  const japaneseDate = new Date((until + 9*3600)*1000).toISOString().slice(0,16);
  await set('travelWhen','value',japaneseDate);
  rules.clock = false;
  await js("document.getElementById('travelForm').requestSubmit()");
  await waitEnabled('travelRefresh');
  assert.match(await state('travelStatus','textContent'), /時刻を同期中/);
  rules.clock = true;
  await js("document.getElementById('travelForm').requestSubmit()");
  await waitEnabled('travelRefresh');
  assert.equal(travelWrites, 1);
  assert.equal(rules.travelUntil, until);
  assert.equal(rules.travelAnnounce, false);
  assert.match(await state('travelIndicator','textContent'), /旅行モード：オン/);
  assert.equal(await state('travelSave','textContent'), '再開日時を保存');
  assert.equal(await state('travelEnd','hidden'), false);
  assert.equal(await state('travelWhen','value'), japaneseDate);
  assert.equal(await state('travelStatus','textContent'), '✅ 旅行モードを保存しました。');
  assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'), true);
  await js("document.getElementById('settingsToggle').click()");
  await openSettings();
  await openDetails('travelDetails', 'travelRefresh');
  assert.equal(await state('travelWhen','value'), japaneseDate);
  assert.equal(await state('travelFields','disabled'), false);
  ++rules.rev;
  rules.travelUntil=until+3600;
  await refreshStatus();
  await js("get('travelEnd').click()"); await waitEnabled('travelRefresh');
  assert.equal(travelWrites,1);
  assert.equal(rules.travelUntil,until+3600);
  assert.match(await state('travelStatus','textContent'),/別の画面/);
  assert.equal(await state('travelFields','disabled'),true);
  await js("get('travelRefresh').click()"); await waitEnabled('travelRefresh');
  assert.equal(await state('travelWhen','value'), await js("travelDate("+(until+3600)+")"));
  await set('travelWhen','value',japaneseDate);
  await set('travelAnnounce','checked',true);
  await js("document.getElementById('travelForm').requestSubmit()"); await waitEnabled('travelRefresh');
  assert.equal(travelWrites, 2);
  assert.equal(rules.travelAnnounce, true);
  await js("document.getElementById('travelEnd').click()"); await waitEnabled('travelRefresh');
  assert.equal(travelWrites, 3);
  assert.equal(rules.travelUntil, 0);
  assert.equal(await state('travelState','textContent'), '旅行モード：オフ');
  assert.equal(await state('travelIndicator','textContent'), '旅行モード：オフ');
  assert.equal(await state('travelStatus','textContent'), '動きなしの計時を再開しました。');
  assert.equal(await state('travelEnd','hidden'), true);
  rules.travelUntil = until;
  await wait(1200);
  assert.match(await state('travelState','textContent'), /旅行モード：オン/);
  rules.travelUntil = 0;
  await wait(1200);
  assert.equal(await state('travelState','textContent'), '旅行モード：オフ');
  console.log('Travel UI verified at 390 px: single-password access, date validation, clock wait, JST conversion, saving feedback, persisted reopening, manual resume and live status.');
  await js("document.getElementById('settingsToggle').click()");
  assert.equal(await state('notificationSettings','hidden'), true);

  await openSettings();
  await waitEnabled('tgControls');
  await submit('tgTokenForm', '#tgToken', fakeToken); await waitEnabled('tgControls');
  assert.equal(await state('tgInvite','hidden'), false);
  assert.equal(await state('tgPrivateLink','href'),'https://t.me/MimamoriFixtureBot?start='+code);
  assert.equal(await state('tgGroupChoice','hidden'),true);
  assert.equal(await js("get('tgGroupLink').hasAttribute('href')"),false);
  assert.match(await state('tgVerifiedBot','textContent'),/@MimamoriFixtureBot/);
  await js('document.querySelector("[data-tg-command=lookup]").click()'); await waitEnabled('tgControls');
  assert.equal(await state('tgReview','hidden'), false);
  await js("document.getElementById('tgConfirm').click()"); await waitEnabled('tgControls');
  assert.equal(telegram.configured, true);
  assert.match(await state('tgStatus','textContent'), /登録したTelegramのチャットを開き/);
  assert.equal(await state('tgSavedActions','hidden'), false);
  assert.match(await state('tgChange','textContent'), /通知先を変更/);
  assert.equal(await js('document.querySelectorAll("#tgChange script").length'),0);
  await js("get('walkLimit').value='93'");
  await switchLanguage('es');
  assert.equal(await state('walkLimit', 'value'), '93');
  assert.equal(await state('walkApplied', 'textContent'), 'Umbral ' + walkLimit);
  assert.match(await state('tgRegistered','textContent'), /Chat privado/);
  assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'),true);
  await capture('dashboard-es','walkState');
  await submit('tgLanguageForm', '#tgLanguage', 'es');
  await waitEnabled('tgLanguageFields');
  assert.equal(telegram.language, 'es');
  assert.match(await state('tgLanguageStatus','textContent'), /notificaciones y respuestas de Telegram/);
  await switchLanguage('ja');
  assert.equal(await state('tgLanguage', 'value'), 'es');
  assert.equal(telegram.language, 'es');
  console.log('Localized setup, login, dashboard and independently saved Telegram language verified at 390 px.');
  console.log('Telegram registration verified with the same login session and without a management key.');
  assert.equal(remoteReads,0);
  await openDetails('remoteDetails', 'remoteRefresh');
  assert.equal(remoteReads,1);
  assert.equal(await state('remoteEnabled','checked'),false);
  assert.equal(await state('remoteFamily','hidden'),true);
  assert.equal(await state('remoteMenu','disabled'),false);
  await js("document.getElementById('remoteMenu').click()"); await waitEnabled('remoteRefresh');
  assert.equal(remoteMenus,1);assert.equal(remoteWrites,0);
  await set('remoteEnabled','checked',true);
  await js("document.getElementById('remoteForm').requestSubmit()");
  assert.equal(await state('remoteFields','disabled'),true);
  assert.equal(await state('remoteStatus','textContent'),'遠隔設定を保存中…');
  await waitEnabled('remoteRefresh');
  assert.equal(remoteWrites,1);assert.equal(remote.enabled,true);
  assert.equal(await state('remoteMenu','disabled'),false);
  await js("document.getElementById('remoteMenu').click()");
  assert.equal(await state('remoteMenu','disabled'),true);
  await waitEnabled('remoteRefresh');
  assert.equal(remoteMenus,2);assert.equal(remoteWrites,1);
  assert.equal(await state('remoteFamily','hidden'),true);
  assert.match(await state('remoteStatus','textContent'),/操作ボタンの送信を受け付けました/);
  assert.equal(await state('remoteMenu','disabled'),false);

  candidateKind='group';
  await js("document.querySelector('[data-tg-command=begin]').click()"); await waitEnabled('tgControls');
  assert.equal(await state('tgGroupChoice','hidden'),false);
  assert.equal(await state('tgGroupLink','href'),'https://t.me/MimamoriFixtureBot?startgroup='+code);
  await js("document.querySelector('[data-tg-command=lookup]').click()"); await waitEnabled('tgControls');
  assert.equal(telegram.savedKind,'private');
  assert.equal(await state('tgConfirm','textContent'),'非公開と受信を確認して登録');
  await js("get('tgConfirm').click()"); await waitEnabled('tgControls');
  assert.equal(telegram.savedKind,'group');
  remote.state='ready';remote.candidate='1234';remote.name='<script>family</script>';
  await js("document.getElementById('remoteRefresh').click()"); await waitEnabled('remoteRefresh');
  assert.equal(await state('remoteFamily','hidden'),false);
  assert.match(await state('remoteCandidate','textContent'), /<script>family<\/script>/);
  assert.equal(await js('document.querySelectorAll("#remoteCandidate script").length'),0);
  await js("document.getElementById('remoteApprove').click()"); await waitEnabled('remoteRefresh');
  assert.equal(remoteWrites,2);assert.deepEqual(remote.users,['999','1234']);
  assert.equal(await js('document.querySelectorAll("#remoteUsers li").length'),2);
  await js("document.querySelectorAll('[data-remove-user]')[1].click()"); await waitEnabled('remoteRefresh');
  assert.equal(remoteWrites,3);assert.deepEqual(remote.users,['999']);
  await set('remoteEnabled','checked',false);
  await js("document.getElementById('remoteForm').requestSubmit()"); await waitEnabled('remoteRefresh');
  assert.equal(remoteWrites,4);assert.equal(remote.enabled,false);
  assert.equal(await state('remoteMenu','disabled'),false);
  assert.equal(await state('remoteFamily','hidden'),true);
  assert.match(await state('remoteStatus','textContent'),/設定変更はオフ/);
  assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'),true);
  console.log('Remote UI verified at 390 px: lazy loading, disabled defaults, enabling, safe family request display, approval, revocation and disabling.');

  assert.equal(await state('remoteDisplay','value'),'brief');
  assert.equal(await js("Array.from(get('remoteDisplay').options, option => option.value).join(',')"), 'brief,detail');
  assert.match(await state('remoteDisplay','textContent'), /詳細（計測状況と検知の記録）/);
  assert.match(await state('remoteDisplayForm','textContent'), /どちらも通知設定.*通知対象外も含む全3項目.*直近6時間、除外時間を含む/);
  assert.equal(await state('remoteDisplayFields','disabled'),false);
  await set('remoteDisplay','value','detail');
  await js("document.getElementById('remoteDisplayForm').requestSubmit()");
  assert.equal(await state('remoteDisplayFields','disabled'),true);
  assert.equal(await state('remoteStatus','textContent'),'表示を保存中…');
  await waitEnabled('remoteRefresh');
  assert.equal(remoteDisplayWrites,1);assert.equal(remote.statusBrief,false);
  assert.equal(remoteWrites,4);assert.equal(remote.enabled,false); // Display changes never enable remote access.
  assert.match(await state('remoteStatus','textContent'),/表示を保存しました/);
  await set('remoteDetails','open',false);
  await openDetails('remoteDetails', 'remoteRefresh');
  assert.equal(await state('remoteDisplay','value'),'detail');
  await capture('status-display','remoteDisplayForm');
  remoteDisplayFail=true;await set('remoteDisplay','value','brief');
  await js("document.getElementById('remoteDisplayForm').requestSubmit()"); await waitEnabled('remoteRefresh');
  assert.equal(remote.statusBrief,false);assert.equal(remoteDisplayWrites,1);
  assert.match(await state('remoteStatus','textContent'),/保存または取得ができません/);
  remoteDisplayFail=false;await js("document.getElementById('remoteRefresh').click()"); await waitEnabled('remoteRefresh');
  assert.equal(await state('remoteDisplay','value'),'detail');
  await set('remoteDisplay','value','brief');
  await js("document.getElementById('remoteDisplayForm').requestSubmit()"); await waitEnabled('remoteRefresh');
  assert.equal(remoteDisplayWrites,2);assert.equal(remote.statusBrief,true);
  assert.equal(remoteWrites,4);assert.equal(remote.enabled,false);
  assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'),true);
  console.log('Status display UI verified: brief default, brief/detailed saves, readback, failed-save recovery and unchanged remote permissions.');


  // Existing password continues to work, and changing it revokes the old cookie.
  const oldCookie = await js('fetch("/api/status").then(r => r.status)');
  assert.equal(oldCookie, 200);
  await submit('passwordSetup', '#newPassword', '1234567890😀');
  assert.match(await state('passwordStatus', 'textContent'), /12文字/);
  assert.equal(await state('passwordFields', 'disabled'), false);
  assert.equal(savedPassword, fixturePassword);
  await submit('passwordSetup', '#newPassword', replacementPassword);
  assert.equal(await state('passwordFields','disabled'), true);
  await waitEnabled('passwordFields');
  assert.equal(savedPassword, replacementPassword);
  assert.equal(await state('dashboard','hidden'), true);
  assert.match(await state('entryStatus','textContent'), /パスワードを変更しました/);
  assert.equal(await js('fetch("/api/config").then(r => r.status)'), 403);
  await submit('login', '#password', fixturePassword); await waitFor("!get('password').readOnly");
  assert.equal(await state('loginStatus','textContent'), 'パスワードが一致しません。');
  assert.equal(await state('dashboard','hidden'), true);
  await login(replacementPassword);
  assert.equal(await state('dashboard','hidden'), false);
  await page();
  assert.equal(await state('dashboard','hidden'), false);
  await openSettings();
  assert.equal(await state('notificationSettings','hidden'), false);

  // Simulate session expiration between polling and opening settings.
  await js("document.getElementById('settingsToggle').click()");
  token++;
  await js("get('settingsToggle').click()");
  await waitFor("get('dashboard').hidden");
  assert.match(await state('entryStatus','textContent'), /再ログイン/);

  // A physical recovery starts the setup-only mode with an existing password.
  setup = true;resetSetupNetwork();
  await page();
  await js("get('chooseHome').click()");
  assert.equal(await state('setup','hidden'), false);
  assert.equal(await state('finish','disabled'), true);
  assert.equal(await state('setupPasswordDetails','open'),false);
  assert.equal(await js('document.querySelectorAll("#admin, #thresholdAdmin, #key").length'), 0);
  const recoveredPassword='123456789éあ😀'; // Exactly 12 Unicode code points.
  await submit('passwordSetup', '#newPassword', recoveredPassword);
  await waitFor("!get('setupPanel').disabled && !networkReading");
  assert.equal(savedPassword, recoveredPassword);
  assert.equal(await state('networkUseSaved','innerText'),'② 保存済みWi-Fiで接続を確認');
  assert.equal(await state('networkAlternative','hidden'),false);
  await js("document.getElementById('networkUseSaved').click()");await wait(550);
  await js('loadNetwork()');await wait(100);
  assert.equal(await state('finish','disabled'),true);
  await js("Object.defineProperty(navigator,'clipboard',{value:{writeText:async()=>{}},configurable:true}); get('copyHandoff').click()");
  assert.equal(await state('finish','disabled'),false);
  await js("document.getElementById('finish').click()"); await wait(350);
  assert.match(await state('handoffNext','innerText'),/保存しました.*?手順4.*?ルーターのWi-Fi.*?確認用QR/s);
  await page();
  await login(recoveredPassword);
  assert.equal(await state('dashboard','hidden'), false);
  assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'), true);
  await js("get('logout').click()"); await waitFor("!get('login').hidden");
  assert.equal(await state('dashboard','hidden'), true);
  console.log('Single-password flow verified at 390 px: first setup, immediate settings, loading/error feedback, threshold/rule/travel saves, password change, revocation, expiry, recovery and logout.');

  // One device starts direct monitoring and hands off to its own dashboard.
  setup=true;configured=false;resetSetupNetwork();await page();
  await js("get('chooseDirect').click()");await wait(200);
  assert.equal(await state('setupPanel','hidden'),false);
  assert.equal(await state('directStart','disabled'),true);
  assert.equal(await state('directHost','hidden'),true);
  await submit('passwordSetup','#newPassword',fixturePassword);
  await waitFor("!get('setupPanel').disabled && !networkReading");
  await waitEnabled('directStart');
  assert.equal(await state('directSsid','textContent'),directWiFi.ssid);
  assert.equal(await state('directStart','disabled'),false);
  assert.equal(await state('networkHandoff','hidden'),false);
  assert.equal(await state('setupDashboard','textContent'),directHostURL+'?lang=ja');
  await js("get('directStart').click()");await wait(200);
  assert.match(await state('directStatus','textContent'),/開始しました/);
  assert.equal(await state('directCredentials','hidden'),false);
  assert.equal(await state('setupDashboard','textContent'),directHostURL+'?lang=ja');
  assert.equal(await js("get('setupDashboard').hasAttribute('href')"),false);
  assert.match(await state('handoffNext','innerText'),/手順4.*?インターネット.*?直結する前.*?確認用QR/s);
  assert.equal(await js("fetch('/api/setup/direct').then(r=>r.status)"),403);
  await page();
  await login(fixturePassword);
  await openSettings();
  assert.equal(await state('dashboardLink','href'),directHostURL);
  assert.equal(await state('telegramSettings','hidden'),true);
  // The device skips the home warm-up in direct mode, even with live scores.
  await js("reading=true;get('walkLimit').value='90'");
  await clickSound('walk', true);
  assert.equal(await js('tuningSounds.walk.enabled'), true);
  await js(`tuningSounds.walk.lastAt=-Infinity;
    render({...last, wifi:true, pps:10, measurementReady:false, recovery:'wifi', walk:null})`);
  assert.match(await state('walkSoundStatus','textContent'), /データ待ち/);
  assert.equal(await js('Number.isFinite(tuningSounds.walk.lastAt)'), false);
  await js('render({...last,walk:125})');
  assert.match(await state('walkSoundStatus','textContent'), /基準以上/);
  assert.equal(await js('Number.isFinite(tuningSounds.walk.lastAt)'), true);
  await js("get('walkSoundEnabled').click();reading=false");
  await js("get('logout').click()"); await waitFor("!get('login').hidden");

  // An optional device tests, saves and hands off to its own address.
  setup=true;configured=false;resetSetupNetwork();await page();
  await js("get('chooseDirect').click();get('chooseSensor').click()");
  await submit('passwordSetup','#newPassword',fixturePassword);
  await waitFor("!get('setupPanel').disabled && !networkReading");
  assert.equal(await state('networkUseSaved','hidden'),true);
  await js("get('networkSsid').value='HomeNetwork';get('networkPassword').value='FixturePassword';get('networkForm').requestSubmit()");
  assert.match(await state('networkStatus','textContent'),/1台目/);
  await js("get('networkSsid').value="+JSON.stringify(directWiFi.ssid)+";get('networkPassword').value="+JSON.stringify(directWiFi.password)+";get('networkForm').requestSubmit()");
  await wait(550);await page();
  assert.equal(await state('networkSsid','value'),directWiFi.ssid);
  assert.equal(await state('networkPassword','value'),'');
  assert.equal(await state('finish','disabled'),false);
  await js("get('finish').click()");await wait(200);
  assert.equal(await state('setupDashboard','textContent'),directURL+'?lang=ja');
  assert.equal(await js("get('setupDashboard').hasAttribute('href')"),false);
  assert.match(await state('handoffNext','innerText'),/手順4.*?インターネット.*?直結する前.*?確認用QR/s);
  assert.doesNotMatch(await state('networkHandoff','textContent'),/Telegram|SHA-256|(?:ab){32}/);
  assert.equal(networkConfigured,true);
  await page();
  await login(fixturePassword);
  await openSettings();
  assert.equal(await state('dashboard','hidden'),false);
  assert.equal(await state('telegramSettings','hidden'),true);
  assert.equal(await state('notificationSettings','hidden'),true);
  assert.equal(await state('dashboardLink','href'),directURL);
  assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'),true);
  console.log('Setup mode chooser verified: stand-alone and optional device, separate offline dashboards, reload, hidden online controls, phone-width layout and Chinese labels.');

  if (usbDashboard) {
    // An old or incorrect config response must not restore the upload controls.
    firmwareVersion = 'ota-20261210-01';
    directViewer = false;
    await page(url + '?lang=ja');
    await openSettings();
    assert.equal(await state('settings','hidden'), false);
    assert.equal(await state('telegramSettings','hidden'), false);
    assert.equal(await js("document.querySelector('#firmwareUpdate, #firmwareForm, input[type=file]') === null"), true);
    assert.equal(firmwareUploads, 0);
    console.log('USB-only dashboard verified: settings and Telegram available, no firmware upload UI.');
  } else {
    assert.equal(await state('firmwareUpdate','hidden'), true);
    firmwareVersion = 'ota-20261210-01';
    directViewer = false;
    await page(url + '?lang=ja');
    await openSettings();
    assert.equal(await state('firmwareUpdate','hidden'), false);
    assert.equal(await state('firmwareVersion','textContent'), firmwareVersion);
    const upload = contents => js(`(() => {
      const files = new DataTransfer();
      files.items.add(new File([${JSON.stringify(contents)}], 'fixture.bin'));
      get('firmwareFile').files = files.files;
      get('firmwareForm').requestSubmit();
    })()`);
    await upload('different dummy file');
    await wait(400);
    assert.match(await state('firmwareStatus','textContent'), /基板に合う公式の更新ファイル/);
    assert.equal(await state('firmwareFields','disabled'), false);
    await upload(firmwareFixture);
    await wait(400);
    assert.match(await state('firmwareStatus','textContent'), /再起動/);
    assert.equal(await state('firmwareFields','disabled'), true);
    assert.equal(firmwareUploads, 2);
    assert.equal(await js('document.documentElement.scrollWidth <= innerWidth'),true);
    await page(url + '?lang=ja');
    await login(fixturePassword);
    await openSettings();
    assert.equal(await state('firmwareVersion','textContent'), 'ota-20261210-02');
    console.log('Phone dashboard update UI verified: version display, same-origin binary upload, wrong file, restart and new version.');
  }

} finally {
  ws?.close();
  ff.kill();
  server.closeAllConnections();
  server.close();
}
