# VitaMove · Interfaz 0.2 · 19 diciembre 2026

Revisión visual según las capturas del equipo. No añade funcionalidades nuevas.

- Inicio simplificado con accesos a Actividad, Ubicación, Histórico y Ajustes.
- Últimos valores solo en Actividad. Batería del reloj consultable dentro de Actividad.
- Retirado el acceso Mi reloj y los bloques introductorios, de demostración y ayuda señalados.
- Volver al inicio aparece antes del panel de seguimiento.
- Se conservan estado, cola y último envío, botones iniciar/detener y mapa con datos de posición.
- Retirados los controles de compartir/copiar y envío manual redundante de Ubicación.
- Ajustes conserva los campos y controles de conexión.

## Instalar y comprobar

El APK VitaMove_Android_0_2_Interfaz.apk se instala como **VitaMove Interfaz**, paquete es.upm.vitamove.interfaz, Android 8 o posterior. Es una instalación separada para conservar la versión fiable. Configura servidor, UUID y autorización como antes. Detén el seguimiento de la app anterior antes de iniciar el de esta: no pruebes ambos emisores simultáneamente sobre el mismo dispositivo de ThingsBoard.

1. Abre Inicio y comprueba los cuatro accesos.
2. En Ajustes introduce la configuración y prepara la conexión.
3. En Ubicación inicia el seguimiento y comprueba coordenadas, mapa y último envío.
4. Bloquea la pantalla y confirma nuevas marcas de tiempo en ThingsBoard desde otro dispositivo.
5. Vuelve y detén la sesión; comprueba que cesan los nuevos envíos.

La autorización sigue solo en memoria: su persistencia queda pendiente. Bluetooth queda pendiente de la definición del firmware. No se han completado Actividad ni Histórico más allá de lo que ya contenía la base. No se ha modificado la web pública.

## Verificación realizada

- Compilación Android correcta.
- npm test: copia fiable y 11 archivos Java/Swift idénticos al original; comprobaciones del puente simulado y guardas.
- Interfaz móvil comprobada con navegador automatizado: navegación, orden del botón volver, controles, batería en Actividad y ajustes, sin errores JavaScript.
- La prueba visual usa un puente simulado sin GPS ni credenciales. Esta revisión aún debe probarse en un teléfono físico. iOS está incluido como código, pero no se ha compilado ni firmado.

## Desarrollo

npm ci
npm run sync
npm test

Prueba visual opcional: instalar playwright@1.51.1 sin guardarlo, ejecutar npx playwright install chromium y después node tests/interface.cjs.
Los documentos de la versión 0.1 se conservan debajo como referencia histórica; este documento describe los cambios actuales.
