import { Capacitor, registerPlugin } from '@capacitor/core';
const native = Capacitor.isNativePlatform();
const tracker = registerPlugin('VitaTracking');
let state = { running:false, pending:0, message:'Preparado para iniciar' };
let requesting=false, polling=false;
const originalRender=window.render;
const originalGet=window.getLocation;

function card(){
 const d=document.createElement('section');d.id='native-tracking';d.className='card';
 d.innerHTML=`<p id="native-state" role="status" aria-live="polite"></p>
 <p id="native-detail" class="muted"></p>
 <button id="native-start" class="btn wide">Iniciar seguimiento y envío</button>
 <button id="native-stop" class="btn outline wide">Detener y borrar pendientes</button>`;
 d.querySelector('#native-start').onclick=start;
 d.querySelector('#native-stop').onclick=stop;
 return d;
}
function show(){
 if(!native||page!=='Ubicación')return;
 if(!document.getElementById('native-tracking')){const backButton=view.querySelector('.back');if(backButton)backButton.after(card());else view.prepend(card());}
 const label=document.getElementById('native-state');
 label.textContent=(state.running?'Sesión activa · ':'Detenido · ')+state.message;
 document.getElementById('native-detail').textContent=`Pendientes: ${state.pending||0} · Descartadas por cola llena: ${state.dropped||0} · Último envío confirmado: ${state.lastSent?new Date(state.lastSent).toLocaleString('es-ES'):'ninguno'}`;
 document.getElementById('native-start').disabled=requesting||state.running;
 document.getElementById('native-stop').disabled=requesting||!state.running;
}
window.render=function(){originalRender();show();};
async function start(){
 if(requesting||state.running)return;
 if(locBusy){toast('Espera a que termine la captura manual antes de iniciar');return;}
 if(!tb.auth){toast('Primero prepara la conexión a ThingsBoard en Ajustes');return;}
 if(!confirm('¿Iniciar el envío continuo de tu ubicación a '+tb.host+'? Continuará con la pantalla bloqueada hasta que lo detengas.'))return;
 requesting=true;show();
 try{
  if(liveEnabled)stopLive();
  await tracker.start({host:tb.host,device:tb.device,auth:tb.auth,watchId:tb.watchId||""});
  await poll();
 }catch(e){toast(e.message||'No se pudo iniciar');}
 finally{requesting=false;show();}
}
async function stop(){
 requesting=true;show();
 try{await tracker.stop();await poll();toast('Seguimiento detenido. Una petición ya recibida por el servidor no se puede retirar.');}
 catch(e){toast(e.message||'No se pudo detener');}
 finally{requesting=false;show();}
}
async function poll(){
 if(!native||polling||document.hidden)return;
 polling=true;
 try{
  state=await tracker.status();
  const p=state.location;
  if(p&&Number.isFinite(p.latitude)&&Number.isFinite(p.longitude)&&(!realPosition||p.ts>realPosition.ts)){
   realPosition={latitude:p.latitude,longitude:p.longitude,accuracy:p.accuracy,ts:p.ts};
   if(page==='Ubicación')window.render();
  }
  show();
 }catch(e){state.message=e.message||'No se pudo consultar el servicio';show();}
 finally{polling=false;}
}
// Manual geolocation remains untouched in web-stable; avoid two live producers in native sessions.
if(native){
 window.startLive=()=>start();
 window.livePanel=()=>'';
 const forget=window.forgetLocation;window.forgetLocation=function(){if(state.running){toast('Detén el seguimiento para borrar la ubicación');return;}forget();};
 if(originalGet)window.getLocation=function(){if(state.running){toast('El seguimiento nativo ya está obteniendo la ubicación');return;}originalGet();};
 for(const name of ['saveTb','clearTb']){
  const fn=window[name];window[name]=function(){if(state.running||requesting){toast('Detén el seguimiento antes de cambiar la conexión');return;}return fn();};
 }
 document.addEventListener('visibilitychange',()=>{if(!document.hidden)poll();});
 setInterval(poll,2000); // UI only; collection and uploads are implemented natively.
 window.render();poll();
}
