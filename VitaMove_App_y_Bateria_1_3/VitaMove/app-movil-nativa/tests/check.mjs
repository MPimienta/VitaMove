import assert from 'node:assert/strict';
import fs from 'node:fs';
import vm from 'node:vm';
import {createHash} from 'node:crypto';
import {execFileSync} from 'node:child_process';
for(const [name,hash] of Object.entries(JSON.parse(fs.readFileSync('tests/web-stable-sha256.json','utf8')))){assert.equal(createHash('sha256').update(fs.readFileSync('web-stable/'+name)).digest('hex'),hash);}
for(const [name,hash] of Object.entries(JSON.parse(fs.readFileSync('tests/native-core-sha256.json','utf8')))){assert.equal(createHash('sha256').update(fs.readFileSync(name)).digest('hex'),hash);}
const base=fs.readFileSync('web-stable/index.html','utf8');
const web=fs.readFileSync('www/index.html','utf8');
assert.equal(web.slice(web.indexOf('function mapUrl()'),web.indexOf('function locationPage()')),base.slice(base.indexOf('function mapUrl()'),base.indexOf('function locationPage()')));
for(const match of web.matchAll(/<script(?:\s[^>]*)?>([\s\S]*?)<\/script>/g))new vm.Script(match[1]);
new vm.Script(fs.readFileSync('www/native-ui.js','utf8'));
assert(!fs.readFileSync('capacitor.config.json','utf8').includes('server'));
// Test the actual adapter with a mocked native bridge, not a real GPS.
let source=fs.readFileSync('src/native-ui.js','utf8').replace(/^import .*;\n/,'');
source+='\nglobalThis.testAPI={start,stop,poll};';
let calls=[], result={running:false,pending:0,message:'Detenido'}, timers=[];
const ctx={Capacitor:{isNativePlatform:()=>true},registerPlugin:()=>({
 start:async x=>{calls.push(['start',x]);result.running=true;},
 stop:async()=>{calls.push(['stop']);result.running=false;},
 status:async()=>({...result})
}),page:'Inicio',view:{},locBusy:false,liveEnabled:false,realPosition:null,
 document:{hidden:false,addEventListener(){}},
 tb:{host:'https://eu.thingsboard.cloud',device:'a58f0c10-e8eb-11f1-bf0c-b971e756f4e3',auth:'Bearer test-only'},
 setInterval:fn=>timers.push(fn),toast:()=>{},confirm:()=>true,
 render:()=>{},getLocation:()=>calls.push(['manual']),saveTb:()=>calls.push(['save']),clearTb:()=>calls.push(['clear']),forgetLocation:()=>{},stopLive:()=>{},
 Number,Date,console};
ctx.window=ctx;vm.createContext(ctx);vm.runInContext(source,ctx);
await new Promise(r=>setImmediate(r));
await ctx.testAPI.start();assert.equal(calls.filter(x=>x[0]==='start').length,1);
await ctx.testAPI.start();assert.equal(calls.filter(x=>x[0]==='start').length,1);
ctx.getLocation();assert(!calls.some(x=>x[0]==='manual'));
ctx.saveTb();assert(!calls.some(x=>x[0]==='save'));
result.location={latitude:40.4,longitude:-3.7,accuracy:12,ts:123456};
await ctx.testAPI.poll();assert.equal(ctx.realPosition.latitude,40.4);
result.location={latitude:0,longitude:0,accuracy:12,ts:123455};
await ctx.testAPI.poll();assert.equal(ctx.realPosition.latitude,40.4);
await ctx.testAPI.stop();ctx.getLocation();ctx.saveTb();
assert(calls.some(x=>x[0]==='stop'));assert(calls.some(x=>x[0]==='manual'));assert(calls.some(x=>x[0]==='save'));
ctx.tb.auth='';await ctx.testAPI.start();assert.equal(calls.filter(x=>x[0]==='start').length,1);
const android=fs.readFileSync('android/app/src/main/AndroidManifest.xml','utf8');
assert(android.includes('foregroundServiceType="location"'));assert(android.includes('FOREGROUND_SERVICE_LOCATION'));
assert(!android.includes('ACCESS_BACKGROUND_LOCATION')); // Visible user-started foreground service.
const ios=fs.readFileSync('ios/App/App/Info.plist','utf8');assert(ios.includes('UIBackgroundModes'));assert(ios.includes('<string>location</string>'));
console.log('PASS: web intacta, JS, puente simulado, inicio único, guardas, coordenadas ordenadas, permisos declarados');
