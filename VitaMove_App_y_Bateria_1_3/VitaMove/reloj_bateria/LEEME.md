# VitaMove: entrega del módulo de batería

Preparado el 5 de diciembre de 2026 para el repositorio MPimienta/VitaMove.
Es una entrega de código para integrar y probar, no un firmware validado en reloj.
No modifica la aplicación publicada, su ubicación, las credenciales ni el firmware OTA.

## Contenido

- bateria.patch: cambios para aplicar desde la raíz de vuestro repositorio.
- src/: archivos nuevos y versiones modificadas, para revisión.
- tests/: pruebas de autonomía y de la tarea con I2C simulado.
- LICENSE: licencia del código original.

La base son los archivos consultados en master. El parche comprueba su contexto:
si vuestro compañero ha editado esas mismas líneas, revisad los conflictos.
No copiéis todos los archivos por encima sin revisar. SBC_Proyecto.c es una
versión monolítica: no se compila junto al app_main modular. Esta entrega integra
la versión modular code/vitamove, que ya contiene el trabajo de acelerómetro,
pantalla, RTC, Wi-Fi, MQTT y OTA.

## Integración por el compañero

Con los cambios propios guardados en Git, descomprimir este ZIP fuera del repositorio.
Desde la raíz de VitaMove:

```sh
git switch -c feature/bateria-rayan
git apply --check /ruta/a/entrega_bateria/bateria.patch
git apply /ruta/a/entrega_bateria/bateria.patch
git diff --stat
cd code/vitamove
idf.py build
```

En Windows se puede usar Git Bash para aplicar el parche y la consola ESP-IDF
configurada para compilar. Sustituir /ruta/a por la ubicación real.
Usad la versión de ESP-IDF y dependencias con la que ya compiláis el proyecto.
No se ha podido ejecutar idf.py aquí porque no está instalado.
Si el parche falla, no forzarlo: comparar los cambios con la versión del compañero.
El ZIP no contiene firmware.bin, ni sustituye vuestro archivo de configuración.

## Funcionamiento

power_management.c sustituye la tarea vacía, reutiliza pmu_dev_handle y lee
cada 5 segundos los registros AXP202 0x00, 0x01 y 0xB9. No crea otro bus I2C,
no cambia corriente o tensión de carga, IRQ, suspensión ni alimentación de pantalla.
El porcentaje procede del medidor del AXP202, no de una regla lineal de voltaje.
Si el medidor está deshabilitado, la batería no está presente o falla I2C,
se indica lectura desconocida: no se inventa un 0 %.

Se actualiza el estado compartido bajo el mutex existente. Las lecturas de más
de 15 segundos se consideran inválidas. El cliente MQTT y su periodo configurado
se mantienen. Pantalla: porcentaje arriba y estado/autonomía debajo.
La posición visual debe verificarse con las fuentes y pantalla reales.

La autonomía usa la bajada de porcentaje observada: porcentaje actual dividido
por la velocidad media de descarga. Espera al menos 15 minutos y una caída de
2 puntos. Reinicia al cargar, aumentar el porcentaje, fallar la lectura, haber
un hueco mayor de 2 minutos o superar una ventana de una hora. Por ello puede
volver a mostrar Calculando. Es una primera estimación sensible a cambios de
consumo; no es una predicción exacta ni una medición de capacidad o salud.
Se desconoce la autonomía mientras se carga o se alimenta por USB.

## Datos de ThingsBoard y compatibilidad móvil

Servidor: https://eu.thingsboard.cloud
Device ID facilitado: a58f0c10-e8eb-11f1-bf0c-b971e756f4e3
Ese UUID identifica el dispositivo en REST; NO sustituye el token MQTT.
El compañero debe configurar localmente el token del dispositivo correcto.
No adjuntar contraseñas ni tokens al ZIP o al repositorio.

| Clave | Tipo y significado |
|---|---|
| battery | Porcentaje 0..100; clave original, solo se envía con lectura válida |
| charging | Booleano de carga real; clave original, solo con lectura válida |
| battery_pct | Alias para la app, 0..100 o -1 cuando no hay lectura |
| battery_valid | Booleano de validez |
| battery_state | unknown, charging, discharging, external_power o full |
| battery_remaining_min | Minutos estimados; -1 significa no disponible |
| usb_connected | USB detectado; solo se envía con lectura válida |

USB conectado no implica carga: puede alimentar el reloj sin cargar.
full se usa si hay USB, no está cargando y el medidor indica 100 %.
ThingsBoard conserva últimos valores por clave: tras un fallo puede conservar
el battery antiguo. La app/dashboard debe usar battery_valid, battery_state
y la fecha, nunca mostrar el battery antiguo como si fuese una lectura nueva.
La app preparada usa battery_pct, battery_state y battery_remaining_min:
estos alias evitan renombrar las claves existentes del grupo. No se ha desplegado
ninguna modificación de la app en esta entrega; verificar lectura autenticada y
presentación de external_power con el reloj enviando datos. No mostrar -1 min.

## Pruebas que puede realizar Rayan sin reloj

En un equipo con compilador C y Python 3:

```sh
cc -std=c11 -Wall -Wextra -Werror src/battery_model.c tests/test_battery.c -o test_bateria
./test_bateria
python3 tests/test_driver.py
```

Realizado: ambas pruebas pasan; git apply --check pasa contra los archivos base.
La prueba del driver compila la tarea real con interfaces ESP-IDF simuladas;
no verifica el bus físico, la pantalla, MQTT ni el enlace con la app.

## Pruebas del compañero con el reloj

1. Compilar primero; enviar el log completo si hay errores.
2. Flashear por USB con el puerto correcto: idf.py -p PUERTO flash monitor.
3. Sin cargador: comprobar porcentaje razonable, discharging y autonomía Calculando.
4. Conectar USB: charging si realmente carga; external_power si está alimentado
   pero no carga; full solo al llegar a 100 % sin carga activa.
5. Esperar al siguiente envío y revisar la fecha y las claves de Última telemetría.
6. Desconectar USB y observar al menos 15 minutos y 2 puntos de descarga para
   comprobar la estimación. No falsificar lecturas para probarlo en el dispositivo.
7. Abrir Mi reloj en la app configurada con ese dispositivo y acceso de lectura.
   Comparar porcentaje, estado, autonomía y fecha con ThingsBoard.
8. Apagar el reloj: la app debe identificar lecturas antiguas, no tiempo real.
9. Comprobar acelerómetro, hora, recordatorios, pantalla y publicación MQTT.

Enviar a Rayan: resultado de compilación, foto de pantalla con/sin USB y captura
de telemetría actualizada. Las credenciales de cuenta no son necesarias.

## Referencias técnicas

- Base del equipo: https://github.com/MPimienta/VitaMove
- Inspiración: https://github.com/MathieuDeprez/my_esp32_watch_base
- Semántica de registros contrastada con getBattPercentage, isCharging,
  isBatteryConnect e isVBUSPlug en:
  https://github.com/lewisxhe/AXP202X_Library/blob/master/src/axp20x.cpp
  y sus constantes en src/axp20x.h.

La implementación nueva usa C y las interfaces actuales de vuestro proyecto;
no importa el controlador C++ ni crea un segundo cliente MQTT.
