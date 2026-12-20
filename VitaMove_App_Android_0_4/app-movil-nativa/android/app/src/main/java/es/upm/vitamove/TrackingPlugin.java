package es.upm.vitamove;

import android.Manifest;
import android.content.Intent;
import android.os.Build;
import com.getcapacitor.*;
import com.getcapacitor.annotation.*;

@CapacitorPlugin(name="VitaTracking", permissions={
 @Permission(alias="location", strings={Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION}),
 @Permission(alias="bluetooth", strings={Manifest.permission.BLUETOOTH_SCAN}),
 @Permission(alias="notifications", strings={Manifest.permission.POST_NOTIFICATIONS})
})
public class TrackingPlugin extends Plugin {
 @PluginMethod public void saveCredentials(PluginCall call) {try {String h=call.getString("host",""),d=call.getString("device",""),a=call.getString("auth","");if(!a.matches("ApiKey \\S+"))throw new Exception();CredentialStore.save(getContext(),new org.json.JSONObject().put("host",h).put("device",d).put("auth",a).put("watchId",call.getString("watchId","")));call.resolve();}catch(Exception e){call.reject("No se pudieron guardar las credenciales cifradas");}}
 @PluginMethod public void loadCredentials(PluginCall call) {try {call.resolve(new JSObject(CredentialStore.load(getContext()).toString()));}catch(Exception e){call.reject("No se pudieron recuperar las credenciales");}}
 @PluginMethod public void clearCredentials(PluginCall call) {try {CredentialStore.clear(getContext());call.resolve();}catch(Exception e){call.reject("No se pudieron borrar las credenciales");}}
 @PluginMethod public void start(PluginCall call) {
  if (getPermissionState("location") != PermissionState.GRANTED) {
   requestPermissionForAlias("location",call,"locationResult"); return;
  }
  if (Build.VERSION.SDK_INT >= 33 && getPermissionState("notifications") != PermissionState.GRANTED) {
   requestPermissionForAlias("notifications",call,"notificationResult"); return;
  }
  bluetooth(call);
 }
 @PermissionCallback private void locationResult(PluginCall call) {
  if (getPermissionState("location") != PermissionState.GRANTED) { call.reject("Activa ubicación precisa en Ajustes del teléfono"); return; }
  start(call);
 }
 @PermissionCallback private void notificationResult(PluginCall call) { bluetooth(call); }
 private void bluetooth(PluginCall call){if(Build.VERSION.SDK_INT>=31&&getPermissionState("bluetooth")!=PermissionState.GRANTED){requestPermissionForAlias("bluetooth",call,"bluetoothResult");return;}begin(call);}
 @PermissionCallback private void bluetoothResult(PluginCall call){begin(call); }
 private void begin(PluginCall call) {
  try {
   if (TrackingService.running) { call.reject("Detén el seguimiento antes de cambiar la configuración"); return; }
   TrackingService.configure(call.getString("host",""),call.getString("device",""),call.getString("auth",""));
   TrackingService.watchId=call.getString("watchId", "");
   getContext().startForegroundService(new Intent(getContext(),TrackingService.class));
   call.resolve();
  } catch(Exception e) { call.reject("No se pudo iniciar: revisa HTTPS UUID permisos y autorización"); }
 }
 @PluginMethod public void stop(PluginCall call) {
  getContext().stopService(new Intent(getContext(),TrackingService.class));
  call.resolve();
 }
 @PluginMethod public void status(PluginCall call) { call.resolve(TrackingService.snapshot()); }
}
