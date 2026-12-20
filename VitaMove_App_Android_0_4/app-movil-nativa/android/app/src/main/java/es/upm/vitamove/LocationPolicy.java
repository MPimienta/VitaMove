package es.upm.vitamove;
/** Pure function; the native collectors never replace a good point with a bad fix. */
public final class LocationPolicy {
 public static boolean accept(double lat,double lon,double accuracy,long ts,long now,long previous) {
  return Double.isFinite(lat)&&Double.isFinite(lon)&&Double.isFinite(accuracy)
   &&Math.abs(lat)<=90&&Math.abs(lon)<=180&&accuracy>=0&&accuracy<=50
   &&ts>previous&&ts>0&&now-ts<=15000&&ts-now<=1000;
 }
}
