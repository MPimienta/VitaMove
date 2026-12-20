package es.upm.vitamove;
import android.bluetooth.*;
import android.bluetooth.le.*;
import android.content.Context;
import android.os.*;
import java.util.*;
final class WatchScanner {
 private BluetoothLeScanner scanner; private volatile long last=-1,started=-1; private volatile boolean active=false; private volatile int rssi; private String id;
 private final ScanCallback callback=new ScanCallback(){@Override public void onScanResult(int type,ScanResult result){ScanRecord record=result.getScanRecord();if(active&&record!=null&&BeaconProtocol.matches(record.getManufacturerSpecificData(0xffff),id)){rssi=result.getRssi();last=SystemClock.elapsedRealtime();}}@Override public void onScanFailed(int code){active=false;}};
 void start(Context c,String watchId){stop();last=-1;id=watchId;if(id==null||!id.matches("(?i)[0-9a-f]{8}"))return;try{BluetoothManager m=c.getSystemService(BluetoothManager.class);scanner=m.getAdapter().getBluetoothLeScanner();if(scanner==null)return;byte[] prefix=new byte[7];prefix[0]=0x56;prefix[1]=0x4d;prefix[2]=1;for(int i=0;i<4;i++)prefix[i+3]=(byte)Integer.parseInt(id.substring(i*2,i*2+2),16);ScanFilter filter=new ScanFilter.Builder().setManufacturerData(0xffff,prefix).build();started=SystemClock.elapsedRealtime();active=true;scanner.startScan(Collections.singletonList(filter),new ScanSettings.Builder().setScanMode(ScanSettings.SCAN_MODE_LOW_LATENCY).build(),callback);}catch(Exception e){active=false;}}
 void stop(){active=false;if(scanner!=null)try{scanner.stopScan(callback);}catch(Exception ignored){}}
 String status(){return BeaconProtocol.status(active,started,last,SystemClock.elapsedRealtime());}
 void append(org.json.JSONObject values)throws org.json.JSONException{String s=status();values.put("watch_proximity",s);if(!s.equals("unknown"))values.put("watch_nearby",s.equals("nearby"));if(s.equals("nearby"))values.put("watch_rssi",rssi);}
}
