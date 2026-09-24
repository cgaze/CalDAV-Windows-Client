# Cliente Electron — superseded

El prototipo Electron + Vite + TypeScript (rama `cursor/caldav-client-afee`, PR #1) fue **rechazado** por el usuario: pedían un cliente **nativo Windows** (Win32 / WinUI / WPF), no un shell web.

El producto que se envía ahora es el cliente **C++ / Win32** en `native/`.

No use Electron, Tauri ni HTML/CSS/JS para la UI de este producto.
