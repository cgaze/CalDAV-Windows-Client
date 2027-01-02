# Seguridad

## Credenciales

- La **contraseña no se guarda** en `settings.ini`.
- Con «Recordar contraseña», se almacena en el **Administrador de credenciales de Windows** (cifrado por el sistema).
- La URL, el usuario, el nombre y la URL de cada calendario sí se guardan en `%APPDATA%\ClienteCalDAV\settings.ini`. Cada cuenta (URL de servidor + usuario) tiene su propia entrada en el Administrador de credenciales.

## Transporte

- Se recomienda **HTTPS**. Si la URL es `http://`, la aplicación avisa antes de conectar (Basic Auth iría en claro).
- Las peticiones autenticadas rechazan `href` absolutos a **otro host/esquema** que el configurado (evita exfiltración de credenciales vía respuestas CalDAV maliciosas).

## Notificaciones

- Los avisos VALARM pueden mostrar título, hora y lugar del evento en el escritorio o la bandeja. Desactívelos en **Opciones** si el entorno es compartido.

## Binarios

- Compile desde el código fuente cuando sea posible.
- Los artefactos en `dist/` deben regenerarse con el build documentado en el README; verifique `dist/SHA256.txt`.
