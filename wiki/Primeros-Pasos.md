# Primeros Pasos

[🇺🇸 English](Getting-Started) · [🇧🇷 Português](Primeiros-Passos) · 🇪🇸 Español

ROSilicon instala Ragnarok Online LATAM en tu Mac y lo ejecuta. No necesitas
Windows, ni Boot Camp, ni saber nada de Wine — la app ya lleva todo dentro
menos el cliente del juego, que descarga por ti.

<p align="center">
  <img src="https://raw.githubusercontent.com/wiki/victormlourenco/ROSilicon/images/launcher-es.png" width="620" alt="La ventana de ROSilicon, lista para jugar">
</p>

## Antes de empezar

- Un Mac con **Apple Silicon** — M1, M2, M3, M4 o más reciente. Los Mac con
  Intel no son compatibles. (Menú Apple › **Acerca de este Mac**: la línea del
  chip debe decir *Apple*.)
- **macOS 27** o más reciente. Rosetta 2 no hace falta.
- Unos **12 GB libres** en el disco. Solo el cliente del juego son unos 4,8 GB
  de descarga.

## 1. Descarga

Entra en la [página de versiones](https://github.com/victormlourenco/ROSilicon/releases/latest)
y descarga **ROSilicon-&lt;versión&gt;.dmg**.

## 2. Instala la app

Abre la imagen de disco descargada y arrastra **ROSilicon** a la carpeta
**Aplicaciones** que aparece al lado. Después expulsa la imagen de disco.

## 3. Ábrela por primera vez

macOS avisa de que la app se descargó de internet y pregunta si quieres abrirla.
Pulsa **Abrir**. Esto se hace una sola vez.

## 4. Instala el juego

Pulsa **Instalar**. La app recorre una lista corta y te muestra por dónde va:

| | |
|---|---|
| **Entorno de Wine** | Ya viene dentro de la app. Nada que descargar. |
| **Prefijo de Wine** | El entorno Windows en el que corre el juego, creado por ti. |
| **Cliente del juego** | Unos 4,8 GB, descargados del servidor oficial, verificados y descomprimidos. Si una versión anterior ya instaló el juego, se copia de ahí. |

La descarga es la parte larga. Si se interrumpe — cierras la app, se cae el
wifi — pulsa **Instalar** otra vez y sigue donde lo dejó. El botón **Registro**,
abajo en la ventana, lo muestra todo en detalle.

## 5. Juega

Pulsa **Jugar**. El juego arranca, y a partir de aquí esa es toda la rutina:
abrir ROSilicon y pulsar **Jugar**.

- Pulsa **Jugar** de nuevo con el juego abierto para abrir un **segundo
  cliente** en la misma instalación — útil para un personaje vendiendo.
- **Cerrar el juego** cierra todos los clientes a la vez.
- **Reparar** revisa la instalación y rehace lo que falte.

## Ajustes que merecen la pena

Están en el **menú `…`**, en la esquina superior derecha de la ventana, y cada
elección se recuerda.

- **Usar ⌘ para los atajos del juego** — activado por omisión. Envía ⌘A/C/V/X/Z
  al juego como los atajos de Alt que el cliente espera, en vez de los comandos
  de edición del Mac. Usa Control para copiar y pegar en el chat.
- **Usar F1–F12 como teclas de función en el juego** — **desactivado por
  omisión, y casi todo el mundo lo quiere activado.** Sin esto, F1–F12 cambian
  el brillo y el volumen en vez de usar tus barras de atajos. Activado, la fila
  superior envía F1–F12 mientras haya un cliente abierto, y vuelve a la
  normalidad en cuanto cierras el juego. Mantén `fn` para el brillo y el volumen
  mientras tanto.
- **Mostrar la actividad del juego en Discord** — activado por omisión. Tus
  amigos te ven **jugando a Ragnarok Online**, y desde hace cuánto.

## Si algo va mal

| Problema | Qué hacer |
|---|---|
| La descarga se atasca o falla | Pulsa **Instalar** otra vez. Reanuda y verifica lo que ya tienes. |
| F1–F12 cambian el brillo dentro del juego | Activa **Usar F1–F12 como teclas de función en el juego** en el menú `…`. |
| El juego se cierra o no arranca | Envíanos el registro, como se indica abajo. |

¿Sigues atascado? Mantén **⌥ Option** en el menú `…`, elige **Copiar el
registro** y [abre una issue](https://github.com/victormlourenco/ROSilicon/issues)
con él pegado. El registro es lo que hace que un problema se pueda arreglar.

## Para desinstalarlo

**Vaciar la carpeta de instalación…**, en el menú `…`, mueve a la Papelera todo
lo que la app instaló, después de preguntar. Luego arrastra ROSilicon desde
Aplicaciones a la Papelera. No queda nada en ningún otro sitio de tu Mac.

---

Actualizar es solo sustituir ROSilicon en Aplicaciones por una versión más
nueva — el juego, los perfiles y los ajustes se quedan donde están.
