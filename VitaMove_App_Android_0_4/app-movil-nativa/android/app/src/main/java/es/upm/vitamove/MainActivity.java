package es.upm.vitamove;
import android.os.Bundle;
import com.getcapacitor.BridgeActivity;
public class MainActivity extends BridgeActivity {
 @Override public void onCreate(Bundle state) {registerPlugin(TrackingPlugin.class);super.onCreate(state);}
}
