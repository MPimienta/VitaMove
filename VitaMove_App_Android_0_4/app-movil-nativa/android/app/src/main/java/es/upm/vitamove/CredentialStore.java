package es.upm.vitamove;
import android.content.Context;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.util.Base64;
import java.security.KeyStore;
import javax.crypto.*;
import javax.crypto.spec.GCMParameterSpec;
import org.json.JSONObject;
final class CredentialStore {
 static final String ALIAS="vitamove.credentials.v1";
 static javax.crypto.SecretKey key() throws Exception {
  KeyStore ks=KeyStore.getInstance("AndroidKeyStore");ks.load(null);
  if(!ks.containsAlias(ALIAS)){KeyGenerator g=KeyGenerator.getInstance("AES","AndroidKeyStore");g.init(new KeyGenParameterSpec.Builder(ALIAS,KeyProperties.PURPOSE_ENCRYPT|KeyProperties.PURPOSE_DECRYPT).setBlockModes(KeyProperties.BLOCK_MODE_GCM).setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE).build());g.generateKey();}
  return (javax.crypto.SecretKey)ks.getKey(ALIAS,null);
 }
 static void save(Context c,JSONObject data) throws Exception {Cipher x=Cipher.getInstance("AES/GCM/NoPadding");x.init(Cipher.ENCRYPT_MODE,key());String v=Base64.encodeToString(x.getIV(),2)+":"+Base64.encodeToString(x.doFinal(data.toString().getBytes(java.nio.charset.StandardCharsets.UTF_8)),2);if(!c.getSharedPreferences(ALIAS,0).edit().putString("data",v).commit())throw new Exception();}
 static JSONObject load(Context c) throws Exception {String v=c.getSharedPreferences(ALIAS,0).getString("data",null);if(v==null)return new JSONObject();String[] p=v.split(":",2);Cipher x=Cipher.getInstance("AES/GCM/NoPadding");x.init(Cipher.DECRYPT_MODE,key(),new GCMParameterSpec(128,Base64.decode(p[0],2)));return new JSONObject(new String(x.doFinal(Base64.decode(p[1],2)),java.nio.charset.StandardCharsets.UTF_8));}
 static void clear(Context c) throws Exception {if(!c.getSharedPreferences(ALIAS,0).edit().clear().commit())throw new Exception();KeyStore ks=KeyStore.getInstance("AndroidKeyStore");ks.load(null);ks.deleteEntry(ALIAS);}
}
