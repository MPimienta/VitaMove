/* Battery feature is independent from geolocation. VitaMove AXP202 firmware contract. */
(function(root){
 const states={charging:'Cargando',discharging:'Descargando',full:'Carga completa',external_power:'Alimentación USB',unknown:'Desconocido'};
 const keys=['battery_pct','battery_state','battery_remaining_min','battery_valid'];
 function parse(data,now=Date.now()){
  const row=k=>Array.isArray(data[k])?data[k].filter(x=>x&&Number.isFinite(x.ts)&&x.ts>0&&x.ts<=now+5000).sort((a,b)=>b.ts-a.ts)[0]:null;
  const p=row(keys[0]),s=row(keys[1]),m=row(keys[2]),v=row('battery_valid');
  if(v&&(v.value===false||v.value==='false')&&(!p||v.ts>=p.ts-5000))return {pct:null,ts:v.ts,state:'unknown',minutes:null,valid:false};
  const num=v=>(typeof v==='number'||typeof v==='string'&&v.trim()!=='')&&Number.isFinite(Number(v))?Number(v):null;
  const pct=p?num(p.value):null;if(pct===null||pct<0||pct>100)throw Error('Esperando battery_pct: no se ha recibido un porcentaje válido del reloj.');
  const aligned=r=>r&&Math.abs(r.ts-p.ts)<=5000;
  const state=aligned(s)&&Object.prototype.hasOwnProperty.call(states,s.value)?s.value:'unknown';
  const minutes=aligned(m)?num(m.value):null;
  return {pct,ts:p.ts,state,valid:true,minutes:state==='discharging'&&minutes!==null&&minutes>=0&&minutes<=10080?minutes:null};
 }
 function duration(min){const m=Math.round(min);return m<1?'Menos de 1 min':`${Math.floor(m/60)?Math.floor(m/60)+' h ':''}${m%60?m%60+' min':''}`.trim();}
 if(typeof module!=='undefined'){module.exports={parse,duration,states,keys};return;}
 root.VitaBattery={parse,duration,states,keys};
})(typeof window!=='undefined'?window:globalThis);
