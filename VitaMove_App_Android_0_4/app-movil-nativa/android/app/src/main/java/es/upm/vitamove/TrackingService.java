package es.upm.vitamove;

import android.app.*;
import android.content.*;
import android.location.*;
import android.os.*;
import com.getcapacitor.JSObject;
import org.json.*;
import java.net.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.*;
import java.util.concurrent.*;

/** A visible user-started session. Never auto-restarts after force stop or reboot. */
public class TrackingService extends Service implements LocationListener {
 public static volatile boolean running=false;
 static String watchId="";
 private final WatchScanner watch=new WatchScanner();
 private static String host="", device="", auth="";
 private static String message="Detenido";
 private static long lastSent=0;
 private static int pending=0, dropped=0;
 private static JSONObject latest=null;
 private final Handler main=new Handler(Looper.getMainLooper());
 private final ExecutorService io=Executors.newSingleThreadExecutor();
 private JSONArray queue=new JSONArray();
 private LocationManager manager;
 private boolean busy=false, blocked=false;
 private long lastAccepted=0;
 private int generation=0;
 private java.io.File file;
 private volatile HttpURLConnection connection;
 private PowerManager.WakeLock uploadLock;
 public static void configure(String h,String d,String a) throws Exception {
  URI u=new URI(h);
  if (!"https".equals(u.getScheme()) || u.getHost()==null || u.getUserInfo()!=null || u.getQuery()!=null || u.getFragment()!=null || !(u.getPath().isEmpty()||u.getPath().equals("/"))) throw new Exception();
  if (!d.matches("(?i)[a-f0-9]{8}(-[a-f0-9]{4}){3}-[a-f0-9]{12}") || !a.matches("ApiKey \\S+")) throw new Exception();
  host=h.replaceAll("/$","");device=d;auth=a;
 }
 public static JSObject snapshot() {
  JSObject o=new JSObject();o.put("running",running);o.put("message",message);o.put("pending",pending);o.put("dropped",dropped);o.put("lastSent",lastSent);
  if(latest!=null)o.put("location",latest);return o;
 }
 @Override public int onStartCommand(Intent intent,int flags,int id) {
  if(intent!=null && "STOP".equals(intent.getAction())) {stopSelf();return START_NOT_STICKY;}
  if(running)return START_NOT_STICKY;
  if(auth.isEmpty()){stopSelf();return START_NOT_STICKY;}
  NotificationManager nm=getSystemService(NotificationManager.class);
  nm.createNotificationChannel(new NotificationChannel("tracking","Ubicación compartida",NotificationManager.IMPORTANCE_LOW));
  PendingIntent open=PendingIntent.getActivity(this,0,new Intent(this,MainActivity.class),PendingIntent.FLAG_IMMUTABLE|PendingIntent.FLAG_UPDATE_CURRENT);
  PendingIntent stop=PendingIntent.getService(this,1,new Intent(this,TrackingService.class).setAction("STOP"),PendingIntent.FLAG_IMMUTABLE|PendingIntent.FLAG_UPDATE_CURRENT);
  Notification notification=new Notification.Builder(this,"tracking").setContentTitle("VitaMove · ubicación activa").setContentText("Enviando a ThingsBoard incluso con la pantalla bloqueada").setSmallIcon(android.R.drawable.ic_menu_mylocation).setContentIntent(open).setOngoing(true).addAction(new Notification.Action.Builder(null,"Detener",stop).build()).build();
  try {
   startForeground(21,notification);
   file=new java.io.File(getNoBackupFilesDir(),"location-queue.json");
   load();watch.start(this,watchId);running=true;resolveWatchId();message="Buscando una posición precisa…";
   manager=(LocationManager)getSystemService(LOCATION_SERVICE);
   if(!manager.isProviderEnabled(LocationManager.GPS_PROVIDER)) {message="Activa la ubicación GPS del teléfono";stopSelf();return START_NOT_STICKY;}
   manager.requestLocationUpdates(LocationManager.GPS_PROVIDER,10000,0,this,Looper.getMainLooper());
   if(manager.isProviderEnabled(LocationManager.NETWORK_PROVIDER))manager.requestLocationUpdates(LocationManager.NETWORK_PROVIDER,10000,0,this,Looper.getMainLooper());
   main.post(retry);
  } catch(Exception e){message="No se pudo activar el servicio: revisa permiso preciso y GPS";stopSelf();}
  return START_NOT_STICKY;
 }
 private void resolveWatchId(){final String h=host,d=device,a=auth;final int g=generation;new Thread(()->{try{java.net.HttpURLConnection c=(java.net.HttpURLConnection)new java.net.URL(h+"/api/plugins/telemetry/DEVICE/"+d+"/values/attributes/CLIENT_SCOPE?keys=ble_id").openConnection();c.setInstanceFollowRedirects(false);c.setConnectTimeout(10000);c.setReadTimeout(10000);c.setRequestProperty("X-Authorization",a);try{if(c.getResponseCode()!=200)return;java.io.ByteArrayOutputStream out=new java.io.ByteArrayOutputStream();try(java.io.InputStream in=c.getInputStream()){byte[] b=new byte[1024];int n;while((n=in.read(b))!=-1)out.write(b,0,n);}org.json.JSONArray arr=new org.json.JSONArray(out.toString("UTF-8"));for(int i=0;i<arr.length();i++){org.json.JSONObject x=arr.getJSONObject(i);String id=x.optString("value");if("ble_id".equals(x.optString("key"))&&id.matches("(?i)[0-9a-f]{8}")){main.post(()->{if(running&&generation==g)watch.start(this,id);});break;}}}finally{c.disconnect();}}catch(Exception ignored){}}).start();}
 private void load() {
  try {JSONObject saved=new JSONObject(new String(Files.readAllBytes(file.toPath()),StandardCharsets.UTF_8));
   if((host+"/"+device).equals(saved.optString("target")))queue=saved.getJSONArray("items");
  } catch(Exception ignored){}
  while(queue.length()>1000)queue.remove(0);
  pending=queue.length();
 }
 private void persist() {
  pending=queue.length();
  try {
   JSONObject saved=new JSONObject().put("target",host+"/"+device).put("items",queue);
   java.io.File tmp=new java.io.File(file.getParentFile(),"location-queue.tmp");
   Files.write(tmp.toPath(),saved.toString().getBytes(StandardCharsets.UTF_8));
   Files.move(tmp.toPath(),file.toPath(),StandardCopyOption.REPLACE_EXISTING);
  }catch(Exception e){message="No se pudo guardar la cola local";}
 }
 @Override public void onLocationChanged(Location location) {
  if(!running)return;
  long now=System.currentTimeMillis();
  if(!LocationPolicy.accept(location.getLatitude(),location.getLongitude(),location.getAccuracy(),location.getTime(),now,lastAccepted)||!location.hasAccuracy()||location.isFromMockProvider())return;
  if(lastAccepted>0 && location.getTime()-lastAccepted<30000){flush();return;}
  try {
   lastAccepted=location.getTime();
   latest=new JSONObject().put("latitude",location.getLatitude()).put("longitude",location.getLongitude()).put("accuracy",location.getAccuracy()).put("ts",lastAccepted);
   JSONObject values=new JSONObject().put("latitude",location.getLatitude()).put("longitude",location.getLongitude()).put("accuracy_m",location.getAccuracy()).put("location_ts",lastAccepted).put("source","phone_location").put("location_source","android_native");
   watch.append(values);
   // Do not evict an in-flight batch: drop new samples at the limit.
   if(queue.length()>=1000){dropped++;message="Cola llena: nueva muestra descartada";return;}
   queue.put(new JSONObject().put("ts",lastAccepted).put("values",values));persist();flush();
  }catch(Exception e){message="No se pudo preparar la muestra";}
 }
 private final Runnable retry=new Runnable(){public void run(){if(running){flush();main.postDelayed(this,30000);}}};
 private void flush() {
  if(!running||busy||blocked||queue.length()==0)return;
  final JSONArray batch=new JSONArray();final int count=Math.min(50,queue.length());
  for(int i=0;i<count;i++)batch.put(queue.opt(i));
  final int session=generation; final String endpoint=host+"/api/plugins/telemetry/DEVICE/"+device+"/timeseries/ANY", credential=auth;
  busy=true;
  uploadLock=((PowerManager)getSystemService(POWER_SERVICE)).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK,"VitaMove:telemetry");
  uploadLock.acquire(30000);
  io.execute(()->{
   int status=0;
   try {
    HttpURLConnection c=(HttpURLConnection)new URL(endpoint).openConnection();connection=c;
    c.setInstanceFollowRedirects(false);c.setConnectTimeout(12000);c.setReadTimeout(12000);c.setRequestMethod("POST");c.setDoOutput(true);c.setRequestProperty("Content-Type","application/json");c.setRequestProperty("X-Authorization",credential);
    try(java.io.OutputStream out=c.getOutputStream()){out.write(batch.toString().getBytes(StandardCharsets.UTF_8));}
    status=c.getResponseCode();c.disconnect();
   }catch(Exception ignored){}finally{connection=null;}
   final int code=status;
   main.post(()->{
    if(!running||session!=generation)return;
    busy=false;
    if(uploadLock!=null&&uploadLock.isHeld())uploadLock.release();
    if(code>=200&&code<300){for(int i=0;i<count;i++)queue.remove(0);lastSent=System.currentTimeMillis();message="ThingsBoard aceptó el envío";persist();flush();}
    else if(code>=400&&code<500&&code!=429){blocked=true;message="HTTP "+code+": detén y revisa la autorización o dispositivo";}
    else message="Sin envío confirmado: se reintentará (HTTP "+code+")";
   });
  });
 }
 @Override public void onProviderDisabled(String provider){message="Proveedor de ubicación desactivado";}
 @Override public void onProviderEnabled(String provider){}
 @Override public void onStatusChanged(String provider,int status,Bundle extras){}
 @Override public void onDestroy(){
  running=false;generation++;auth="";watch.stop();
  if(uploadLock!=null&&uploadLock.isHeld())uploadLock.release();main.removeCallbacksAndMessages(null);
  if(manager!=null){try{manager.removeUpdates(this);}catch(SecurityException ignored){}}
  HttpURLConnection c=connection;if(c!=null)c.disconnect();io.shutdownNow();
  queue=new JSONArray();pending=0;if(file!=null)file.delete();
  stopForeground(STOP_FOREGROUND_REMOVE);super.onDestroy();
 }
 @Override public IBinder onBind(Intent intent){return null;}
}
