# VitaMove 0.3 — integración Android
- API Key cifrada AES-GCM con Android Keystore; recuperación y borrado explícito. No se guarda en localStorage.
- Actividad e histórico consultan claves y valores reales del dispositivo configurado. Selección de claves por nombres habituales, no contrastados con el servidor privado. Histórico hoy/7 días, hasta 100 registros visibles por clave.
- BLE: escaneo sin conexión por UUID de servicio configurable; se añade watch_proximity y, cuando hay resultado conocido, watch_nearby y RSSI a cada muestra del servicio nativo. Ventana provisional de 30 segundos. Sin UUID, permiso o escáner disponible: unknown. El formato de publicidad real no está disponible; si usa manufacturer data en lugar de UUID de servicio hay que adaptar el filtro. No cubre el envío manual web.
- No se ha compilado APK ni probado con reloj o ThingsBoard reales. iOS no incorpora el almacenamiento ni escaneo nativos nuevos.
- Compilar en entorno Android: npm ci; npm run sync; cd android; ./gradlew assembleDebug (Windows: gradlew.bat assembleDebug).
