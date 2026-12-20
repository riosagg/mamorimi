import assert from 'node:assert/strict';

export async function tuningSoundChecks(js, state, wait, clickSound) {
  for (const name of ['walk','motion','breath']) {
    assert.equal(await state(name+'SoundControls','hidden'),false);
    assert.equal(await state(name+'SoundEnabled','checked'),false);
    assert.equal(await state(name+'SoundInterval','value'),'5');
  }
  const waveform=JSON.parse(await js(`(async () => {
    const native=new OfflineAudioContext(1,48000,48000);
    soundContext={state:'running',currentTime:0,destination:native.destination,
      createGain:()=>native.createGain(),createOscillator:()=>native.createOscillator()};
    const scheduled=soundTone('walk');
    const data=(await native.startRendering()).getChannelData(0);
    let energy=0,peak=0,tail=0;
    for(let i=0;i<data.length;++i){energy+=data[i]*data[i];peak=Math.max(peak,Math.abs(data[i]));if(i>4800)tail=Math.max(tail,Math.abs(data[i]));}
    stopSoundVoices();soundContext=null;soundQueueEnd=0;
    return JSON.stringify({scheduled,energy,peak,tail});
  })()`));
  assert.equal(waveform.scheduled,true);
  assert(waveform.energy>0 && waveform.peak>0.15 && waveform.peak<=0.181);
  assert.equal(waveform.tail,0); // A real Web Audio oscillator/envelope renders a bounded short tone.
  // Exercise the real AudioContext from a trusted pointer gesture before stubbing it.
  await clickSound('walk', true);
  assert.equal(await state('walkSoundEnabled','checked'),true);
  assert.equal(await js('soundContext.state'),'running');
  assert.equal(await js('tuningSounds.walk.enabled'),true);
  assert(await js('soundContext.currentTime')>0);
  await clickSound('walk', false);
  assert.equal(await js('soundContext===null'),true);
  // Stub the audio device and clock, not the sound selection/threshold logic.
  await js(`(() => {
    reading = true;
    window.__soundTest = {now:10000, events:[], nodes:[], pending:[], hold:false, fail:false, broken:false,
      savedNow:performance.now, savedAudio:window.AudioContext, savedWebkit:window.webkitAudioContext,
      savedWake:Object.getOwnPropertyDescriptor(navigator,'wakeLock'),
      limits:Object.fromEntries(soundNames.map(name => [name,get(name+'Limit').value]))};
    Object.defineProperty(performance,'now',{configurable:true,value:()=>__soundTest.now});
    class TestAudio {
      constructor(){this.state='suspended';this.destination={};}
      get currentTime(){return __soundTest.now/1000;}
      resume(){
        if (__soundTest.fail) return Promise.reject(Error('blocked'));
        if (__soundTest.hold) return new Promise(resolve=>__soundTest.pending.push(()=>{if(this.state!=='closed')this.state='running';resolve();}));
        this.state='running';return Promise.resolve();
      }
      close(){this.state='closed';return Promise.resolve();}
      addEventListener(){}
      createGain(){return {gain:{setValueAtTime(){},linearRampToValueAtTime(){}},connect(){},disconnect(){}};}
      createOscillator(){
        if(__soundTest.broken) throw Error('device unavailable');
        const node={frequency:{value:0},connect(){},disconnect(){},
          start(at){this.event={frequency:this.frequency.value,at,cancelled:false};__soundTest.events.push(this.event);},
          stop(at){if(at==null){if(this.event)this.event.cancelled=true;queueMicrotask(()=>this.onended?.());}else this.end=at;}};
        __soundTest.nodes.push(node);return node;
      }
    }
    Object.defineProperty(navigator,'wakeLock',{configurable:true,value:undefined});
    window.AudioContext=TestAudio;
    window.__soundFrame={...last, wifi:true,pps:20,recovery:'ready',walk:125,motion:65,breath:1050,breathBlocked:true};
    window.__soundAdvance = ms => {
      __soundTest.now+=ms;
      for(const node of __soundTest.nodes)if(!node.ended && node.end<=__soundTest.now/1000){node.ended=true;node.onended?.();}
    };
  })()`);
  const count=()=>js('__soundTest.events.length');
  const change=async expression=>{await js(expression);await wait(10);};
  const tick=ms=>js(`__soundAdvance(${ms});render(__soundFrame)`);
  try {
    await change("get('walkLimit').value='200';get('walkSoundInterval').value='3';get('walkSoundEnabled').click()");
    assert.equal(await count(),1); // Explicit enable confirmation, even below the threshold.
    await js('render(__soundFrame)');
    assert.equal(await js('__soundTest.events[0].cancelled'),false); // Refresh below threshold must not cancel the confirmation.
    await tick(5000);assert.equal(await count(),1);
    await change("get('walkLimit').value='100';get('walkLimit').dispatchEvent(new Event('input'))");
    assert.equal(await count(),2); // Unsaved candidate applies immediately.
    await tick(2999);assert.equal(await count(),2);
    await tick(1);assert.equal(await count(),3);
    await tick(3000);assert.equal(await count(),4); // Sustained exceedance respects the cooldown.
    await change("get('walkSoundInterval').value='5';get('walkSoundInterval').dispatchEvent(new Event('change'))");
    await tick(4999);assert.equal(await count(),4);
    await tick(1);assert.equal(await count(),5);
    await change("get('walkLimit').value='';get('walkLimit').dispatchEvent(new Event('input'))");
    await tick(5000);assert.equal(await count(),5);
    assert.match(await state('walkSoundStatus','textContent'),/基準を確認/);
    await change("get('walkLimit').value='100';get('walkLimit').dispatchEvent(new Event('input'))");
    assert.equal(await count(),6);
    await change("get('walkSoundEnabled').click()");
    await tick(5000);assert.equal(await count(),6);

    await change("get('motionSoundEnabled').click();get('breathSoundEnabled').click()");
    assert.equal(await count(),8);
    assert.deepEqual(JSON.parse(await js('JSON.stringify(__soundTest.events.slice(-2).map(event=>event.frequency))')),[1320,1760]);
    await tick(5000);assert.equal(await count(),9); // Breath is blocked, motion is not.
    await js('__soundFrame.motion=null;__soundFrame.breathBlocked=false;render(__soundFrame)');
    assert.equal(await count(),9); // The queued confirmation starts 160 ms later.
    await tick(160);assert.equal(await count(),10);
    for (const patch of ['{pps:0}','{wifi:false}','{recovery:"csi"}','{breathing:null}']) {
      await js(`__soundAdvance(5000);render({...__soundFrame,...${patch}})`);
      assert.equal(await count(),10);
    }
    await change("get('motionSoundEnabled').click();get('breathSoundEnabled').click();get('walkSoundEnabled').click()");
    await js('render(__soundFrame)');
    const beforeStale=await count();
    await change("__soundAdvance(5000);get('walkLimit').dispatchEvent(new Event('input'))");
    assert.equal(await count(),beforeStale);
    assert.match(await state('walkSoundStatus','textContent'),/データ待ち/);

    await change(`Object.defineProperty(document,'visibilityState',{configurable:true,get:()=> 'hidden'});document.dispatchEvent(new Event('visibilitychange'))`);
    for (const name of ['walk','motion','breath']) assert.equal(await state(name+'SoundEnabled','checked'),false);
    await js("delete document.visibilityState;render(__soundFrame)");
    assert.equal(await count(),beforeStale); // Returning to the tab never rearms sound.

    await change("get('walkSoundEnabled').click();render(__soundFrame)");
    await js('__soundTest.broken=true');
    await tick(5000);
    assert.equal(await state('walkSoundEnabled','checked'),false);
    assert.match(await state('walkSoundStatus','textContent'),/再生を停止/);
    assert.match(await state('walkScore','textContent'),/125/); // Audio failure never turns a successful data refresh into a connection error.
    await js('__soundTest.broken=false');
    const beforeUnlock=await count();
    await change("__soundTest.hold=true;get('walkSoundEnabled').click()");
    assert.match(await state('walkSoundStatus','textContent'),/準備中/);
    await change("get('walkSoundEnabled').click();__soundTest.pending.splice(0).forEach(resolve=>resolve());__soundTest.hold=false");
    assert.equal(await state('walkSoundEnabled','checked'),false);
    assert.equal(await count(),beforeUnlock); // A late resume cannot re-enable a muted checkbox.
    await change("__soundTest.fail=true;get('motionSoundEnabled').click()");
    assert.equal(await state('motionSoundEnabled','checked'),false);
    assert.match(await state('motionSoundStatus','textContent'),/開始できません/);
    await tuningWakeChecks(js,state,wait);
    await change("__soundTest.fail=false;get('walkSoundEnabled').click();window.dispatchEvent(new Event('pagehide'))");
    assert.equal(await state('walkSoundEnabled','checked'),false);
    await change("get('walkSoundEnabled').click();document.getElementById('settingsToggle').click()");
    assert.equal(await state('walkSoundEnabled','checked'),false);
    assert.equal(await state('walkSoundControls','hidden'),true);
  } finally {
    await js(`resetTuningSounds();Object.defineProperty(performance,'now',{configurable:true,value:__soundTest.savedNow});
      window.AudioContext=__soundTest.savedAudio;window.webkitAudioContext=__soundTest.savedWebkit;
      if(__soundTest.savedWake)Object.defineProperty(navigator,'wakeLock',__soundTest.savedWake);else delete navigator.wakeLock;
      delete document.visibilityState;reading=false;`);
    await js("document.getElementById('settingsToggle').click()");await wait(550);
    await js("for(const name of soundNames)get(name+'Limit').value=__soundTest.limits[name]");
  }
  console.log('Tuning sound verified: native gesture unlock and waveform, opt-in, preview thresholds, independent pitches, 3s/5s cooldowns, blocked/missing/stale data, invalid inputs, mute, background/page close, failed and late audio unlock.');
}


async function tuningWakeChecks(js, state, wait) {
  await js(`(() => {
    resetTuningSounds(); __soundTest.fail=false;
    window.__wakeTest={requests:[],locks:[],pending:[],hold:false,fail:false,syncFail:false};
    class TestLock extends EventTarget {
      constructor(){super();this.released=false;}
      release(){if(!this.released){this.released=true;this.dispatchEvent(new Event('release'));}return Promise.resolve();}
    }
    window.__testWake={request(type){
      __wakeTest.requests.push(type);
      if(__wakeTest.syncFail)throw Error('unavailable');
      if(__wakeTest.fail)return Promise.reject(Error('denied'));
      const lock=new TestLock();__wakeTest.locks.push(lock);
      return __wakeTest.hold?new Promise(resolve=>__wakeTest.pending.push(()=>resolve(lock))):Promise.resolve(lock);
    }};
    Object.defineProperty(navigator,'wakeLock',{configurable:true,value:__testWake});
  })()`);
  const change=async expression=>{await js(expression);await wait(15);};
  const click=name=>change(`get('${name}SoundEnabled').click()`);
  await click('walk');
  assert.equal(await js('screenWake!==null'),true);
  assert.match(await state('screenAwakeStatus','textContent'),/点灯を維持/);
  await click('motion'); await click('walk');
  assert.equal(await js('__wakeTest.requests.length'),1); // Shared across the three sound sources.
  assert.equal(await js('__wakeTest.locks[0].released'),false);
  await click('motion');
  assert.equal(await js('__wakeTest.locks[0].released'),true);
  assert.equal(await state('screenAwakeStatus','textContent'),'');

  for(const mode of ['unsupported','denied','synchronous']) {
    await js(`Object.defineProperty(navigator,'wakeLock',{configurable:true,value:${mode==='unsupported'?'undefined':'__testWake'}});
      __wakeTest.fail=${mode==='denied'};__wakeTest.syncFail=${mode==='synchronous'};`);
    await click('walk');
    assert.equal(await js('tuningSounds.walk.enabled'),true); // Wake-lock failure never prevents sound.
    assert.match(await state('screenAwakeStatus','textContent'),/自動消灯を防げません/);
    await click('walk');
  }
  await js("__wakeTest.fail=__wakeTest.syncFail=false;Object.defineProperty(navigator,'wakeLock',{configurable:true,value:__testWake})");
  await click('walk');
  await change('__wakeTest.locks.at(-1).release()');
  assert.equal(await js('screenWake===null'),true);
  assert.match(await state('screenAwakeStatus','textContent'),/解除されました/);
  assert.equal(await js('tuningSounds.walk.enabled'),true);
  await click('walk'); await click('walk');
  const beforeHide=await js('__wakeTest.requests.length');
  await change("Object.defineProperty(document,'visibilityState',{configurable:true,get:()=> 'hidden'});document.dispatchEvent(new Event('visibilitychange'))");
  assert.equal(await js('__wakeTest.locks.at(-1).released'),true);
  assert.equal(await state('walkSoundEnabled','checked'),false);
  await change("delete document.visibilityState;document.dispatchEvent(new Event('visibilitychange'))");
  assert.equal(await js('__wakeTest.requests.length'),beforeHide); // Returning does not re-enable sound or screen hold.

  await js('__wakeTest.hold=true');
  await click('walk'); await click('walk'); await click('motion');
  await change('__wakeTest.pending.shift()()');
  assert.equal(await js('__wakeTest.locks.at(-2).released'),true); // Late permission for an old selection is released.
  assert.equal(await js('screenWake===null'),true);
  assert.equal(await js('screenWakePending>0'),true);
  await change('__wakeTest.pending.shift()()');
  assert.equal(await js('screenWake===__wakeTest.locks.at(-1)'),true);
  await click('motion');
  assert.equal(await js('__wakeTest.locks.at(-1).released'),true);
  await js('__wakeTest.hold=false');
  await click('walk');
  await change("get('settingsToggle').click()");
  assert.equal(await js('__wakeTest.locks.at(-1).released'),true);
  assert.equal(await state('walkSoundEnabled','checked'),false);
  await change("get('settingsToggle').click()");await wait(550);
  await js("Object.defineProperty(navigator,'wakeLock',{configurable:true,value:undefined})");
  console.log('Screen wake verified: shared sound scope, release on last mute/settings close/hide, unsupported or denied without losing audio, system release, late grant cleanup, no automatic restart.');
}
