package es.upm.vitamove;
final class BeaconProtocol {
 static final long WINDOW=65000;
 static boolean matches(byte[] b,String id){if(b==null||b.length!=10||id==null||!id.matches("(?i)[0-9a-f]{8}")||b[0]!=0x56||b[1]!=0x4d||b[2]!=1)return false;for(int i=0;i<4;i++)if((b[i+3]&255)!=Integer.parseInt(id.substring(i*2,i*2+2),16))return false;return true;}
 static String status(boolean active,long start,long last,long now){if(!active)return "unknown";if(last>=0&&now-last<=WINDOW)return "nearby";return now-start<WINDOW?"unknown":"not_detected";}
}
