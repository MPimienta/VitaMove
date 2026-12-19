package es.upm.vitamove;

import android.Manifest;
import android.content.Intent;
import android.os.Build;
import com.getcapacitor.*;
import com.getcapacitor.annotation.*;

@CapacitorPlugin(name="VitaTracking", permissions={
 @Permission(alias="location", strings={Manifest.permission.ACCESS_FINE_LOCATION, Manifest.permission.ACCESS_COARSE_LOCATION}),
 @Permission(alias="notifications", strings={Manifest.permission.POST_NOTIFICATIONS})
})
public class TrackingPlugin extends Plugin {
 @PluginMethod public void start(PluginCall call) {
  if (getPermissionState("location") != PermissionState.GRANTED) {
   requestPermissionForAlias("location",call,"locationResult"); return;
  }
  if (Build.VERSION.SDK_INT >= 33 && getPermissionState("notifications") != PermissionState.GRANTED) {
   requestPermissionForAlias("notifications",call,"notificationResult"); return;
  }
  begin(call);
 }
 @PermissionCallback private void locationResult(PluginCall call) {
  if (getPermissionState("location") != PermissionState.GRANTED) { call.reject("Activa ubicación precisa en Ajustes del teléfono"); return; }
  start(call);
 }
 @PermissionCallback private void notificationResult(PluginCall call) { begin(call); }
 private void begin(PluginCall call) {
  try {
   if (TrackingService.running) { call.reject("Detén el seguimiento antes de cambiar la configuración"); return; }
   TrackingService.configure(call.getString("host",""),call.getString("device",""),call.getString("auth",""));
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
