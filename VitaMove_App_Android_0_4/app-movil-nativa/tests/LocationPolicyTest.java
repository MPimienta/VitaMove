import es.upm.vitamove.LocationPolicy;
public class LocationPolicyTest {
 public static void main(String[] args) {
  long now=100000;
  check(LocationPolicy.accept(40.4,-3.7,10,now,now,0));
  check(!LocationPolicy.accept(0,0,500,now,now,0));
  check(!LocationPolicy.accept(40.4,-3.7,10,now-16000,now,0));
  check(!LocationPolicy.accept(40.4,-3.7,10,now+2000,now,0));
  check(!LocationPolicy.accept(40.4,-3.7,10,now,now,now));
  check(!LocationPolicy.accept(Double.NaN,-3.7,10,now,now,0));
  check(!LocationPolicy.accept(91,-3.7,10,now,now,0));
  check(!LocationPolicy.accept(40.4,-3.7,-1,now,now,0));
  check(LocationPolicy.accept(40.4,-3.7,50,now-15000,now,0));
  System.out.println("PASS: native Java quality, age, coordinates, ordering and boundary cases");
 }
 static void check(boolean b){if(!b)throw new AssertionError();}
}
