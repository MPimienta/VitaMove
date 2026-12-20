let batteryReading=null,batteryExample='',batteryError='',batteryBusy=false,batteryRequest=0,batteryAbort=null,batteryAuto=false;
const batteryExamples={normal:{pct:75,state:'discharging',minutes:240},usb:{pct:67,state:'external_power',minutes:null},invalid:{pct:null,state:'unknown',minutes:null,valid:false},charging:{pct:42,state:'charging',minutes:null},low:{pct:12,state:'discharging',minutes:35},full:{pct:100,state:'full',minutes:null},learning:{pct:73,state:'discharging',minutes:null},stale:{pct:61,state:'discharging',minutes:180}};
function resetBattery(){batteryRequest++;if(batteryAbort)batteryAbort.abort();batteryAbort=null;batteryReading=null;batteryBusy=false;batteryError='';batteryAuto=false;}
function setBatteryExample(value){resetBattery();batteryExample=value;batteryPaint();}
function batterySummary(){return {value:batteryReading&&batteryReading.pct!==null?Math.round(batteryReading.pct)+' %':'—',label:batteryReading&&batteryReading.pct===null?'El reloj no dispone de una lectura válida':batteryReading?(Date.now()-batteryReading.ts>600000?'Última lectura · desactualizada':'Última lectura de ThingsBoard'):'Pendiente de datos del reloj'};}
function batteryPanel(){
 const example=!!batteryExample,x=example?{...batteryExamples[batteryExample],ts:Date.now()-(batteryExample==='stale'?660000:0)}:batteryReading;
 const hasPct=x&&x.pct!==null;
 const stale=x&&Date.now()-x.ts>600000;
 const status=x?VitaBattery.states[x.state]:'Sin datos';
 const remaining=x&&x.pct===null?'Sin lectura válida':!x?'Pendiente de datos':stale?'Sin estimación actual':x.state==='external_power'?'No disponible con USB':x.state==='charging'?'Cargando':x.state==='full'?'Carga completa':x.state==='unknown'?'Estado no disponible':x.minutes===null?'Calculando autonomía…':'≈ '+VitaBattery.duration(x.minutes);
 return `<div class="card"><div class="section-head"><h3>Batería del reloj</h3><span class="badge">${example?'EJEMPLO FICTICIO':x?'ThingsBoard':'Sin telemetría'}</span></div><div class="battery-value">${hasPct?Math.round(x.pct)+' %':'—'}</div><div class="battery-bar" role="meter" aria-label="Batería del reloj" aria-valuemin="0" aria-valuemax="100" ${hasPct?`aria-valuenow="${x.pct}"`:'aria-valuetext="Sin datos"'}><div style="width:${hasPct?x.pct:0}%;background:${hasPct&&x.pct<=20?'#af651e':'#157768'}"></div></div>
 <div class="row"><span>Estado${stale?' en la última lectura':''}</span><b>${status}</b></div><div class="row"><span>Tiempo restante estimado</span><b>${remaining}</b></div><div class="row"><span>Última lectura</span><small>${x?new Date(x.ts).toLocaleString('es-ES'):'Todavía no recibida'}</small></div>
 ${x&&x.pct===null?'<div class="notice">El reloj informa de una lectura de batería no válida. No significa que esté al 0 %.</div>':''}
 ${stale?'<div class="notice">Sin datos recientes: esta lectura tiene más de 10 minutos. No confirma el estado actual del reloj.</div>':''}
 ${hasPct&&x.pct<=20&&x.state==='discharging'?'<div class="notice">Batería baja en la última lectura. Conecta el reloj al cargador.</div>':''}
 <p class="muted">La autonomía será la estimación enviada por el reloj, según su consumo reciente. Hasta recibirla se muestra «Calculando». No se deduce una duración fija del porcentaje.</p>
 <button class="btn outline wide" onclick="go('Ajustes')">Configurar ThingsBoard</button>
 <button class="btn wide" ${batteryBusy||example?'disabled':''} onclick="fetchBattery()">${batteryBusy?'Consultando…':'Consultar batería en ThingsBoard'}</button>
 ${batteryAuto&&!example?'<button class="btn outline wide" onclick="stopBatteryAuto()">Detener actualización automática</button>':''}
 <p class="muted">${example?'Prueba visual: no envía datos al servidor ni al reloj.':'Usa la conexión de Ajustes. Tras una consulta correcta, se actualiza cada 30 segundos mientras Mi reloj está visible.'}</p>
 ${batteryError?`<div class="notice" role="alert">${escapeHtml(batteryError)}</div>`:''}</div>
 <div class="card"><h3>Probar sin el reloj</h3><label for="battery-example">Fuente de datos</label><select id="battery-example" onchange="setBatteryExample(this.value)"><option value="" ${!example?'selected':''}>Datos reales de ThingsBoard</option>${Object.entries({normal:'Ejemplo: descargando',charging:'Ejemplo: cargando',usb:'Ejemplo: alimentación USB',invalid:'Ejemplo: lectura no válida',low:'Ejemplo: batería baja',full:'Ejemplo: carga completa',learning:'Ejemplo: calculando autonomía',stale:'Ejemplo: datos desactualizados'}).map(([v,t])=>`<option value="${v}" ${v===batteryExample?'selected':''}>${t}</option>`).join('')}</select></div>
 <div class="card"><h3>Vista propuesta para el reloj</h3><p class="muted">Previsualización. Aún no instalada en el reloj físico.</p><div class="battery-watch"><span>VitaMove · Batería</span><strong>${hasPct?Math.round(x.pct)+' %':'—'}</strong><span>${status}</span><b>${remaining}</b><small>${example?'SIMULACIÓN':'VISTA PREVIA'}</small></div></div>
 <details class="card"><summary>Código para el equipo</summary><p class="muted">La app consulta porcentaje, estado y autonomía enviados por el módulo AXP202. Tu compañero debe integrar el código y probarlo en el reloj.</p><a class="btn outline wide" href="/battery-integration.zip" download>Descargar integración de batería</a><p class="muted">Incluye parche para vuestro repositorio, instrucciones y pruebas. La autonomía necesita al menos 15 minutos y una caída de 2 puntos; hasta entonces aparece «Calculando».</p></details>`;
}
function batteryPage(){return back()+`<div class="top"><div><div class="eyebrow">LILYGO T-WATCH 2020 V3</div><h2>Mi reloj · Batería</h2></div></div><div id="battery-panel">${batteryPanel()}</div>`;}
function batteryPaint(){const el=document.getElementById('battery-panel');if(el)el.innerHTML=batteryPanel();}
function stopBatteryAuto(){batteryAuto=false;batteryRequest++;if(batteryAbort)batteryAbort.abort();batteryAbort=null;batteryBusy=false;batteryPaint();}
async function fetchBattery(){
 if(batteryBusy||batteryExample)return;
 if(!tb.host||!tb.device||!tb.auth){batteryAuto=false;batteryError='Configura servidor, UUID y autorización en Ajustes.';batteryPaint();return;}
 const request=++batteryRequest,controller=new AbortController();batteryAbort=controller;batteryBusy=true;batteryError='';batteryPaint();
 const timeout=setTimeout(()=>controller.abort(),12000);
 try{
  const response=await fetch(`${tb.host}/api/plugins/telemetry/DEVICE/${encodeURIComponent(tb.device)}/values/timeseries?keys=${VitaBattery.keys.join(',')}`,{headers:{'X-Authorization':tb.auth},signal:controller.signal,cache:'no-store'});
  if(!response.ok)throw Error(response.status===401||response.status===403?'Autorización rechazada. Revisa credenciales y permisos del dispositivo.':'ThingsBoard respondió HTTP '+response.status+'.');
  const data=await response.json();if(request!==batteryRequest)return;
  let x;try{x=VitaBattery.parse(data);}catch(e){batteryReading=null;throw e;}if(!batteryReading||x.ts>=batteryReading.ts)batteryReading=x;batteryAuto=true;
 }catch(e){if(request!==batteryRequest)return;batteryAuto=false;batteryError=e.name==='AbortError'?'Se agotó el tiempo de espera.':e instanceof TypeError?'No se pudo conectar: revisa Internet, HTTPS y CORS del servidor.':e.message;}
 finally{clearTimeout(timeout);if(request===batteryRequest){batteryBusy=false;batteryAbort=null;batteryPaint();}}
}
setInterval(()=>{if(typeof page!=='undefined'&&page==='Reloj'&&!document.hidden&&batteryAuto&&!batteryExample)fetchBattery();},30000);
setInterval(()=>{if(typeof page!=='undefined'&&page==='Reloj'&&!document.hidden&&!batteryBusy&&!document.activeElement?.closest('#battery-panel'))batteryPaint();},10000);
