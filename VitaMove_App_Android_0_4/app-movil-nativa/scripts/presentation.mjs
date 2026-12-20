// Presentation-only transformation. The reliable input remains byte-for-byte intact.
export function presentation(html){
 html=html.replace("['Reloj','watch']","['Actividad','activity']");
 html=html.replace('</head>',`<style>
 .intro,body>details,.aside-note,.foot{display:none!important}
 .main{padding-top:24px}.back{margin-top:0;margin-bottom:20px}
 .btn:disabled{opacity:.45;cursor:default}
 #native-tracking{margin-bottom:20px}#native-state{font-weight:650;margin-top:0}
 #native-detail{font-size:13px;line-height:1.55}.top{margin-bottom:22px}
 .activity-battery>summary{cursor:pointer;font-weight:650;padding:4px 0}
 .activity-battery .card{border:0;box-shadow:none;padding:16px 0 0;margin:0}
 .mobile-nav button{min-width:0;font-size:12px}
 @media(max-width:700px){.main{padding:24px 16px}.app{margin-top:0}.row{gap:12px}.row small{text-align:right}}
 </style></head>`);
 // No persistent fake connection badge.
 html=html.replace('<span class="badge">${demo?\'Ejemplo ficticio\':\'Sin conexión real\'}</span>','');
 const a=html.indexOf('function locationPage(){'),b=html.indexOf('\nfunction render(){',a);
 const old=html.slice(a,b);
 let result=old.slice(old.indexOf(' let result='),old.indexOf('\n return back()'));
 const start=result.indexOf('<a class="btn outline wide"');
 const end=result.indexOf('</div>`:empty(',start);
 result=result.slice(0,start)+result.slice(end);
 result=result.replace("empty('Comparte tu ubicación real','Pulsa Obtener ubicación y acepta el permiso del navegador. Antes de compartir podrás revisar el punto y su precisión.','pin')","empty('Tu ubicación','Inicia el seguimiento para ver tu posición en el mapa.','pin')");
 html=html.slice(0,a)+'function locationPage(){\n'+result+"\n return back()+`${locError?`<div class=\"notice\" role=\"alert\">${escapeHtml(locError)}</div>`:''}${result}`;\n}"+html.slice(b);
 const homeStart=html.indexOf("if(page==='Inicio')s="),homeEnd=html.indexOf("\nif(page==='Actividad')",homeStart);
 html=html.slice(0,homeStart)+`if(page==='Inicio')s=heading('Un vistazo a tu bienestar','TU PANEL PERSONAL')+\`<div class="section-head"><h3>¿Qué quieres consultar?</h3></div><div class="grid">\${tile('Actividad','activity','Actividad','Pasos y últimas mediciones')}\${tile('Ubicación','pin','Ubicación','Consultar tu posición')}\${tile('Histórico','history','Histórico','Tu actividad a lo largo del tiempo')}\${tile('Ajustes','settings','Ajustes','Conexión a ThingsBoard')}</div>\`;`+html.slice(homeEnd);
 // Keep activity and its battery values; put the existing battery consultation here.
 const activityStart=html.indexOf("if(page==='Actividad')s="),activityEnd=html.indexOf("\nif(page==='Ubicación')",activityStart);
 let activity=html.slice(activityStart,activityEnd);
 activity=activity.replace(/;$/, "+`<details class=\"card activity-battery\"><summary>Batería del reloj</summary><div id=\"battery-panel\">${batteryPanel()}</div></details>`;");
 html=html.slice(0,activityStart)+activity+html.slice(activityEnd);
 const settingsStart=html.indexOf("if(page==='Ajustes')s="),settingsEnd=html.indexOf('\nview.innerHTML=',settingsStart);
 let settings=html.slice(settingsStart,settingsEnd).replace("heading('Configurar la prueba real')","heading('Ajustes')");
 settings=settings.replace('<p class="muted">Necesaria para consultar la batería y enviar coordenadas al servidor. Para obtener y compartir un enlace no necesitas configurarla. Credenciales solo en memoria: se borran al recargar o cerrar la página.</p>','<p class="muted">Introduce los datos de conexión. Se borran al cerrar la aplicación.</p>');
 const tail=settings.indexOf('<p class="muted">Usa una cuenta');
 settings=settings.slice(0,tail)+'</div>`;';
 html=html.slice(0,settingsStart)+settings+html.slice(settingsEnd);
 html=html.replace(/if\(page==='Actividad'\)s=.*?;\nif\(page==='Ubicación'\)/s,`if(page==='Actividad')s=back()+heading('Tu actividad')+\`<div id="live-telemetry" class="card"></div><button class="btn wide" onclick="refreshTelemetry()">Actualizar datos</button><details class="card activity-battery"><summary>Batería del reloj</summary><div id="battery-panel">\${batteryPanel()}</div></details>\`;\nif(page==='Ubicación')`);
 html=html.replace(/if\(page==='Histórico'\)s=.*?;\nif\(page==='Reloj'\)/s,`if(page==='Histórico')s=back()+heading('Tu actividad en el tiempo')+\`<div class="segment"><button onclick="period='Hoy';render()">Hoy</button><button onclick="period='7 días';render()">7 días</button></div><div id="live-telemetry" class="card"></div><button class="btn wide" onclick="refreshTelemetry()">Consultar mediciones</button>\`;\nif(page==='Reloj')`);
 html=html.replace('<button class="btn wide" onclick="saveTb()">','<label for="watchId">ID BLE del reloj (respaldo opcional)</label><input id="watchId" placeholder="8 caracteres hexadecimales" value="${escapeHtml(tb.watchId||\'\')}"><button class="btn wide" onclick="saveTb()">');
 html=html.replace('Se borran al cerrar la aplicación.','En Android se guardan cifrados en el dispositivo.');
 html=html.replace('</body>','<script defer src="telemetry-live.js"></script><script defer src="credentials.js"></script></body>');
 return html;
}
export function batteryPresentation(js){
 // Move visibility checks with the panel, leaving retrieval/parsing untouched.
 js=js.replaceAll("page==='Reloj'","page==='Actividad'");
 const start=js.indexOf('\n <div class="card"><h3>Probar sin el reloj');
 const end=js.indexOf('`;\n}',start);
 if(start<0||end<0)throw Error('Battery presentation anchor missing');
 js=js.slice(0,start)+js.slice(end);
 js=js.replace('mientras Mi reloj está visible','mientras Actividad está visible');
 return js;
}
