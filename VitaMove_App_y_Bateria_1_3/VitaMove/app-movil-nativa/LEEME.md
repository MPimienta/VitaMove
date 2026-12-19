> Revisión actual: ver CAMBIOS_INTERFAZ.md. El contenido siguiente describe la base 0.1 y sus pruebas históricas.

# VitaMove · Android e iPhone · prototipo nativo 0.1

Se conserva la app web Móvil 1.3 en `web-stable/`, sin cambiar su geolocalización.
Este proyecto añade Capacitor 8.6.3 y código nativo independiente para compartir
ubicación durante una sesión iniciada por el usuario, incluso al cambiar de app
o bloquear la pantalla. No se ha desplegado ningún cambio en la web pública.

## Qué contiene y qué falta

- Android: servicio de ubicación visible con notificación y acción Detener.
- iPhone: Core Location con modo Location updates e indicador del sistema.
- Ambos: envío HTTPS nativo a ThingsBoard, cola local de hasta 1000 muestras,
  reintentos, hora del último envío confirmado y botón para terminar la sesión.
- Recoge una muestra válida como máximo cada 30 segundos. No es un plazo de
  entrega garantizado: depende de GPS, permisos, batería, red y sistema operativo.
- Rechaza precisión peor de 50 m, coordenadas inválidas, lecturas de más de 15 s,
  lecturas adelantadas más de 1 s, duplicadas y ubicaciones simuladas del sistema.
  No introduce coordenadas predeterminadas. Precisión de 50 m no significa exactitud.
- La batería y pantallas anteriores se conservan. Actividad e histórico general
  siguen teniendo las limitaciones/datos de demostración de la base anterior.
- No incluye credenciales. Configuración de autorización solo en memoria.
- Este es código de prueba: requiere validación en teléfonos físicos.
- iOS no se ha compilado aquí: requiere macOS/Xcode y firma del equipo.

Compatibilidad elegida: Android 8 o posterior e iOS 15 o posterior. El iPhone 11
puede usar esta base con un iOS compatible. No se promete funcionar en cualquier
móvil antiguo o bajo todas las restricciones de ahorro energético.

## Preparar el código

Instala Node.js 22 o posterior. Descomprime el ZIP y abre terminal en la carpeta
que contiene package.json (no dentro de android ni ios).

```sh
npm ci
npm run sync
npm test
```

No ejecutes `cap add` de nuevo: los proyectos nativos ya están incluidos.
No uses live reload ni cambies `server.url`: la interfaz se carga localmente.
`npm run sync` reconstruye www desde la copia fiable y añade el puente nativo.

## Android

Se entrega también `VitaMove_Android_0_1_Pruebas.apk` ya compilado y firmado para
pruebas. Descárgalo en Android y ábrelo para instalarlo, autorizando la instalación
desde ese origen si Android lo solicita. Abre esa app instalada, no el acceso web
anterior. No se ha ejecutado en un teléfono físico todavía.

Para compilar vosotros desde el código:

Necesitas Android Studio con SDK 36 y JDK 21 (puede usarse el incluido por el IDE
si cumple la versión). Abre el proyecto con:

```sh
npm run android
```

1. Deja que Gradle descargue dependencias.
2. En el teléfono activa Opciones de desarrollador > Depuración USB.
3. Conéctalo por USB y acepta la autorización del ordenador.
4. Selecciona el teléfono en Android Studio y pulsa Run.
5. Al iniciar seguimiento acepta ubicación precisa y notificaciones.
6. Comprueba que aparece la notificación de VitaMove.

Para un APK de pruebas usa Build > Generate App Bundles or APKs > Generate APKs
(o `gradlew.bat assembleDebug` dentro de android en Windows).
Salida: `android/app/build/outputs/apk/debug/app-debug.apk`.
El APK es solo para Android. La firma de depuración no es una publicación en Play.

Se usa un servicio en primer plano iniciado con la pantalla de la app abierta.
Permanece activo al pasar a otra app o bloquear pantalla. No se solicita permiso
"siempre" ni se arranca de forma oculta desde segundo plano. Se necesitan ubicación
precisa y GPS habilitado. Algunos fabricantes pueden interrumpir servicios por
ahorro de batería: probar primero con ajustes normales y documentar el modelo.

## iPhone

Necesitas un Mac con Xcode compatible con Capacitor 8 y la versión de iOS del
móvil. Desde la carpeta del proyecto:

```sh
npm ci
npm run sync
npm run ios
```

1. En Xcode abre target App > Signing & Capabilities.
2. Selecciona vuestro Team y un Bundle Identifier propio si el propuesto no está disponible.
3. Verifica Background Modes > Location updates (UIBackgroundModes ya va incluido).
4. Conecta el iPhone al Mac, confía en él y habilita el modo desarrollador si lo pide.
5. Selecciona el iPhone y pulsa Run.
6. Concede acceso a ubicación durante el uso y mantén Ubicación precisa activada.
7. Inicia la sesión con la app abierta antes de bloquear la pantalla.

La sesión usa Core Location con allowsBackgroundLocationUpdates e indicador
visible. No depende de Safari. Para instalar en varios iPhone sin el Mac de
cada usuario, preparad firma/distribución mediante vuestro equipo Apple y
TestFlight. Este ZIP no es un IPA firmado ni una app ya distribuida por Apple.

## Conectar a ThingsBoard

En Ajustes de la app introduce:

- Servidor: https://eu.thingsboard.cloud
- UUID del dispositivo: a58f0c10-e8eb-11f1-bf0c-b971e756f4e3
- Autorización de usuario con permiso de escritura: `Bearer TU_JWT` o `ApiKey TU_CLAVE`

Pulsa Preparar conexión y vuelve a Ubicación > Iniciar seguimiento y envío.
La autorización es la misma clase de autorización que emplea la app base para
leer batería y escribir ubicación; NO es el access token MQTT/HTTP del reloj.
No pongáis contraseñas ni tokens en el repositorio ni en capturas públicas.
Un JWT caducado requiere detener, renovar la autorización y volver a iniciar.
La autorización se pierde al terminar el proceso de la app.

Destino HTTP:
`POST /api/plugins/telemetry/DEVICE/{uuid}/timeseries/ANY`
Cabecera `X-Authorization`. Se envía un array de hasta 50 objetos:

```json
[{"ts": 1796600000000, "values": {
  "latitude": 40.4,
  "longitude": -3.7,
  "accuracy_m": 12,
  "location_ts": 1796600000000,
  "source": "phone_location",
  "location_source": "android_native"
}}]
```

El ejemplo es ficticio, no está incorporado como posición inicial.
En iPhone location_source es ios_native. El timestamp corresponde a la captura,
no al momento de reenvío. Los reintentos pueden repetir la misma muestra y fecha.
No se cambia el firmware ni la telemetría de batería del reloj.

Si dos móviles envían al mismo UUID, la última ubicación del servidor se irá
alternando entre los dos. Probad uno cada vez. Para uso simultáneo cread un
dispositivo ThingsBoard por móvil y dad acceso a la cuenta de pruebas a ambos.

## Prueba real obligatoria (repetir en Android e iPhone)

1. Abrid ThingsBoard en un ordenador > Dispositivos > dispositivo elegido >
   Última telemetría. Preparad una tabla para anotar hora y coordenadas.
2. En el móvil salid al exterior y activad ubicación precisa e Internet.
3. Configurad la conexión en la app e iniciad seguimiento. Esperad una lectura
   válida y un "último envío confirmado". Verificad location_source y location_ts
   en ThingsBoard. Si no cambia, deteneos y revisad el mensaje antes de continuar.
4. Cambiad a otra app durante 2 minutos. Desde el ordenador comprobad nuevas
   fechas de captura. No vale simplemente que la app muestre el último punto.
5. Bloquead la pantalla durante 5 minutos y caminad una distancia reconocible.
   Comprobad desde el ordenador que se reciben nuevas fechas y coordenadas.
6. Quitad Wi-Fi y datos móviles durante 2 minutos sin apagar ubicación ni cerrar
   VitaMove. Caminad. Restaurad Internet, esperad nuevas lecturas y comprobad
   que las muestras pendientes llegan conservando la hora original. En iOS el
   reintento ocurre con nuevos eventos de ubicación o al volver a abrir la app.
7. Pulsad Detener. Esperad un minuto. No deben generarse nuevas capturas ni
   nuevos envíos del móvil. Una solicitud que el servidor ya recibió podría
   completarse; eso no significa que se siga capturando.
8. Repetid denegando el permiso y con ubicación aproximada. No debe mostrar
   como exacta una posición inventada; debe indicar el problema o esperar.
9. Con un dispositivo de prueba, usad autorización inválida: verificad HTTP
   401/403 y ausencia de mensaje de envío confirmado.
10. Cerrad a la fuerza y reabrid. No debe comenzar a compartir por sí sola.
    Configurad de nuevo y pulsad Iniciar.

Criterio de aceptación: observación en ThingsBoard desde OTRO dispositivo
mientras el teléfono está bloqueado. Guardad modelo, versión del sistema,
permisos, inicio, fin y capturas sin credenciales. Si falla, enviad el mensaje
exacto y logs de Android Studio/Xcode con tokens y ubicación personal ocultos.

## Cola y límites

La cola reside en almacenamiento privado sin copia de seguridad. No contiene
la autorización. Conserva el destino servidor/UUID, para no reenviar muestras a
otro dispositivo por accidente. Si el proceso muere sin parada limpia, solo se
recupera para el mismo destino tras configurar e iniciar expresamente.
Detener borra la cola local y las credenciales nativas. No borra lo ya recibido
por ThingsBoard. En Android también se limpia al destruir normalmente el servicio.
Al alcanzar 1000 pendientes se descartan nuevas muestras y aumenta el contador.
No hay reinicio automático después de cerrar a la fuerza, reiniciar o desinstalar.

No hay rastreo web en segundo plano: el enlace público sigue siendo la base
anterior. Esta versión necesita su instalación nativa. El mapa IGN anterior
está orientado a España; usar la app en otro país no amplía por sí solo esa
cobertura cartográfica aunque el GPS pueda dar coordenadas.

## Archivos y GitHub

- web-stable/: interfaz fiable original (no editar para este desarrollo).
- src/native-ui.js: controles y puente JS; el temporizador solo actualiza la UI.
- android/.../TrackingService.java: GPS, cola y HTTP nativos Android.
- android/.../TrackingPlugin.java: permisos y puente Capacitor.
- android/.../LocationPolicy.java: validación pura de posiciones.
- ios/App/App/AppDelegate.swift: plugin y NativeTracker de iPhone.
- tests/: pruebas automáticas de la adaptación JS y política Android.
- PRUEBAS.md: comprobaciones efectivamente realizadas y pendientes.

Subid la carpeta como `app-movil-nativa/` en una rama nueva del repositorio del
grupo (por ejemplo feature/rayan-app-nativa), sin sustituir el firmware.
No subáis node_modules, SDK, credenciales, local.properties ni claves de firma.
El .gitignore incluye esas exclusiones. Los proyectos Android/iOS y package-lock
sí forman parte del código revisable. No se han subido commits desde esta entrega.

## Comprobación opcional en GitHub Actions

`ci/vitamove-native.yml` se puede copiar a la raíz del repositorio del grupo en
`.github/workflows/vitamove-native.yml` si el proyecto se sube a `app-movil-nativa/`.
Desde Actions > VitaMove native build > Run workflow compila Android e intenta
compilar iOS sin firma en un runner macOS. El job de Android adjunta un APK debug.
El job iOS solo comprueba compilación; NO entrega una app instalable ni sustituye
la firma de Apple. Esta automatización no se ha ejecutado en vuestro repositorio.
Si cambiáis el nombre de la carpeta, cambiad working-directory y la ruta del APK.

Documentación de referencia utilizada:
- https://capacitorjs.com/docs/v8/android/custom-code
- https://capacitorjs.com/docs/v8/ios/custom-code
- https://developer.android.com/develop/sensors-and-location/location/permissions
- https://developer.apple.com/documentation/corelocation/handling-location-updates-in-the-background
