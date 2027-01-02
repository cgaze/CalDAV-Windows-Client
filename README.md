# Cliente CalDAV (nativo Windows)

Cliente de calendario **CalDAV nativo para Windows**, escrito en **C++ con API Win32** (controles nativos: ListView, diálogos, botones). Sin Electron, sin Chromium, sin HTML/CSS/JS.

Interfaz en español. Incluye **modo demo** (sin servidor) para probar la UI offline.

## Capturas

Vista de eventos. Si hay varios calendarios, el color de cada fila indica a cuál pertenece.

![Vista de eventos](screenshots/eventos.png)

Vista de tareas, con el mismo código de color.

![Vista de tareas](screenshots/tareas.png)

Gestor de calendarios y diálogo de un evento nuevo.

![Gestor de calendarios](screenshots/calendarios.png)

![Nuevo evento](screenshots/nuevo-evento.png)

## Características

- Varios calendarios CalDAV (mismo servidor o distintos): añadir, editar, ocultar y elegir el predeterminado
- Conexión a servidor CalDAV (URL, usuario, contraseña) con aviso si usa HTTP
- Eventos y tareas (VTODO) de todos los calendarios visibles: listar / crear / editar / eliminar
- Calendario mensual + listado de próximos eventos (límite 100). Carga inicial de −90 / +365 días; al navegar el calendario se amplía al mes visible. El periodo cargado se muestra en la cabecera de la lista y en la barra de estado
- **Actualización automática** configurable (Opciones: cada N minutos, o desactivada)
- En tareas: **ordenación por columnas** (clic en cabecera) y **checkbox** para completar/reabrir
- Protocolo CalDAV vía **WinHTTP** (PROPFIND, REPORT, PUT, DELETE) + iCalendar propio
- Contraseña en Credential Manager; notificaciones VALARM opcionales
- Aspecto nativo de Windows (Common Controls v6 / Segoe UI)
- Instalador **NSIS** o ejecutable **portable**

## Requisitos para ejecutar

- Windows 10 / 11 x64 (también Windows 7+ con Common Controls)

## Instalación (Windows)

### Opción A — Instalador NSIS

1. Ejecute `Cliente-CalDAV-Nativo-Setup.exe`
2. Siga el asistente (acceso directo en escritorio y menú Inicio)
3. Abra **Cliente CalDAV**

### Opción B — Portable

1. Copie `Cliente-CalDAV-Nativo-Portable.exe` (o `ClienteCalDAV.exe`) donde quiera
2. Doble clic — no requiere instalación

Los artefactos compilados de esta rama están en `dist/`:

| Archivo | Descripción |
|---------|-------------|
| `Cliente-CalDAV-Nativo-Setup.exe` | Instalador NSIS |
| `Cliente-CalDAV-Nativo-Portable.exe` | EXE portable |

## Uso

1. Pulse **Conectar…** / **Calendarios…**
2. Añada uno o varios calendarios (URL, usuario y contraseña). Si la URL es del servidor, puede marcar varios calendarios detectados. También puede activar **Modo demo (sin servidor)**
3. Alterne **Eventos** / **Tareas** (Ctrl+1 / Ctrl+2). En eventos: calendario a la izquierda (días con eventos en negrita; ◀/Hoy/▶ eligen la fecha de «Nuevo evento»); listado a la derecha con todos los próximos de los calendarios visibles (máx. 100), búsqueda y fechas relativas; por defecto solo hoy en adelante (**Ver pasados**). Si hay más de un calendario, cada fila se colorea según el calendario y una leyenda indica el color de cada uno; al pasar el ratón se ve el nombre. Al crear un evento o tarea se elige el calendario destino (por defecto, el predeterminado). Al conectar se cargan eventos desde 90 días atrás hasta 365 días adelante; si cambia de mes en el calendario, ese mes se añade al periodo cargado. La cabecera de la lista y la barra de estado indican las fechas cargadas, para saber por qué un evento más lejano aún no aparece. Menú contextual y atajos: Ctrl+N, Entrar, Supr, F5, Esc limpia búsqueda. En tareas (VTODO): crear/editar/completar/eliminar; clic en cabeceras para ordenar; checkbox o **Completar/Reabrir** para el estado; vencidas en rojo; **Ver hechas** muestra u oculta completadas
4. En el diálogo del evento: **Notificaciones** → Añadir / Editar / Eliminar avisos (VALARM)
5. En **Opciones…**: bandeja del sistema, notificaciones VALARM y refresco automático del calendario/tareas (cada 1–120 minutos, o desactivado)

Las URL, usuarios y nombres de los calendarios se guardan en `%APPDATA%\ClienteCalDAV\settings.ini`. La contraseña de cada cuenta se guarda de forma segura en el **Administrador de credenciales de Windows** (cifrada por el sistema, nunca en texto claro en el INI), si marca «Recordar contraseña». Más detalle en [SECURITY.md](SECURITY.md).

## Compilar en Windows (MSVC)

```bat
cmake -S native -B native\build -G "Visual Studio 17 2022" -A x64
cmake --build native\build --config Release
```

Salida: `native\build\Release\ClienteCalDAV.exe`

## Compilar en Windows (MinGW / MSYS2)

```bash
pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-binutils
cd native
make
# → build-mingw/ClienteCalDAV.exe
```

## Cross-compilar desde Linux

```bash
sudo apt-get install -y mingw-w64 nsis
cd native
make
# → build-mingw/ClienteCalDAV.exe

# Instalador NSIS
mkdir -p ../dist
cp build-mingw/ClienteCalDAV.exe ../dist/Cliente-CalDAV-Nativo-Portable.exe
makensis -DOUTFILE=../dist/Cliente-CalDAV-Nativo-Setup.exe \
         -DSOURCE_EXE=build-mingw/ClienteCalDAV.exe \
         installer/cliente-caldav.nsi
```

## Stack

| Capa | Tecnología |
|------|------------|
| UI | Win32 API + Common Controls (ListView, diálogos) |
| HTTP / CalDAV | WinHTTP (nativo Windows) |
| iCalendar | Parser/generador propio (C++) |
| Build | MinGW-w64 o MSVC + CMake/Make |
| Instalador | NSIS |

## Estructura

```
native/
  src/           # main.cpp, caldav.cpp, ical.cpp, demo.cpp, recursos .rc/.manifest
  installer/     # script NSIS
  Makefile       # cross-build MinGW
  CMakeLists.txt # build MSVC/MinGW
dist/            # EXE portable + Setup (generado)
archive/         # Nota sobre el cliente Electron anterior (superseded)
```

## Nota sobre Electron

La rama / PR anterior basada en Electron + Vite fue **rechazada** a favor de esta UI nativa. Ver `archive/ELECTRON-SUPERSEDED.md`.
