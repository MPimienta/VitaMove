> Revisión actual: ver CAMBIOS_INTERFAZ.md. El contenido siguiente describe la base 0.1 y sus pruebas históricas.

# Estado de validación · 7 diciembre 2026

Comprobado en este entorno:
- Compilación completa Android: :app:assembleDebug, BUILD SUCCESSFUL.
- Firma del APK de depuración verificada con apksigner.
- APK: es.upm.vitamove, versión 0.1.0-native, min SDK 26, target SDK 36.
- npm ci/install y generación/sincronización de proyectos Capacitor Android/iOS.
- npm test: sintaxis JS, puente simulado de inicio/parada, rechazo de doble inicio,
  guardas de configuración durante la sesión, orden temporal de posiciones,
  manifiesto Android y modo de ubicación iOS.
- El index.html empaquetado es idéntico al original Móvil 1.3 salvo el script
  añadido para el puente nativo. web-stable/index.html no se ha editado.
- Política real de calidad Android compilada y ejecutada como Java puro:
  precisión, antigüedad, tiempo futuro, duplicados, límites y NaN.

Pendiente:
- Compilación iOS en Xcode y revisión de firma/instalación del equipo.
- GPS real con pantalla bloqueada en Android e iPhone.
- Permisos reales y restricciones de batería de cada fabricante.
- HTTP con vuestras credenciales y recepción real en ThingsBoard.
- Recuperación offline real y prueba de denegación/revocación de permisos.

Las pruebas del puente usan dobles simulados. No equivalen a probar Core Location,
el servicio Android, transporte HTTP real o recepción en ThingsBoard.
No se han usado credenciales reales ni se ha publicado una actualización web.
