# Objetivo
Crea una version 2 de la app xci_loader sin eliminar ni modificar la actual e implementa esta nueva UI como una versión alternativa separada reutilizando toda la lógica existente de escaneo de juegos, detección de almacenamiento y lanzamiento de juegos, toma como referencia la imagen adjunta.

# Reglas de arquitectura
1. **Analiza primero el proyecto actual** para identificar el framework gráfico/UI, cómo se cargan los títulos, portadas/íconos, metadatos y cómo se determina si cada juego proviene de **microSD** o **USB**.
2. **Preserva la versión actual intacta** y asegúrate de que la nueva versión comparta la misma capa de datos y lógica de ejecución.
3. Mantén el rendimiento fluido (60 FPS si aplica) y asegura que todos los elementos escalen correctamente en resolución 16:9 (1280x720 / 1920x1080).

# Especificaciones visuales (basadas en la imagen de referencia)
Replica fielmente la estética minimalista inspirada en el launcher clásico de Wii adaptada a cartuchos de Nintendo Switch:

- **Fondo y estructura general:**
  - Fondo principal en gris muy claro / blanco limpio (`#F2F4F7` a `#E6EAF0`) sin barras superiores ni menús saturados.
  - En la parte inferior, un separador curvo con una línea azul celeste brillante (`#4FC3F7` / `#38BDF8`) y una sombra suave que divide el área principal de la franja inferior gris claro (`#DFE4EA`).
  - Dos flechas de navegación minimalistas en azul claro con borde suave en los extremos izquierdo y derecho de la zona superior del carrusel.

- **Carrusel curvo de cartuchos:**
  - Muestra los juegos como **cartuchos físicos de Nintendo Switch** (carcasa gris oscuro/negro mate con el arte del juego en el centro y el encabezado rojo superior de Nintendo Switch).
  - Organiza los cartuchos en un **arco curvo horizontal** con **amplia separación** entre cada uno.
  - El cartucho seleccionado debe quedar **perfectamente centrado** horizontal y verticalmente en el medio de la pantalla (recto, a `0°`), mientras los cartuchos laterales siguen la curva con una inclinación progresiva.

- **Indicador de selección:**
  - No uses puntero ni cursor de mano.
  - Resalta únicamente el cartucho central con un **marco rectangular redondeado con brillo azul cian/neón** (`#00E5FF` / `#38BDF8` con efecto *glow* suave alrededor del borde).

- **Badge de origen de almacenamiento (microSD / USB):**
  - En la esquina inferior derecha de cada cartucho, muestra un **badge/banner redondeado de tamaño visible en tono azul neón brillante** con un ligero resplandor y un ícono blanco de alto contraste en su interior:
    - Ícono de **tarjeta microSD** si el juego reside en la microSD.
    - Ícono de **USB** si el juego reside en almacenamiento USB externo.

- **Información central inferior:**
  - Centrado justo debajo del cartucho seleccionado, muestra el **nombre del juego** en tipografía limpia sans-serif color azul grisáceo oscuro.
  - Debajo del título, muestra la **hora actual** con estilo de reloj digital de 7 segmentos (`HH:MM`).

- **Barra de acciones minimalista (footer):**
  - Centrada dentro de la zona inferior, dibuja una **píldora blanca flotante** con bordes totalmente redondeados y sombra suave.
  - Debe mostrar únicamente estas tres opciones minimalistas con sus íconos de botón circulares:
    - `(A) Lanzar`
    - `(B) Atrás`
    - `(+) Salir`

# Interacción y controles
- **Izquierda / Derecha (D-Pad o stick izquierdo):** desplaza el carrusel con una animación suave de rotación y traslación a lo largo del arco, actualizando el título y manteniendo el marco de selección en el centro.
- **Botón `A`:** lanza el juego actualmente seleccionado.
- **Botón `B`:** ejecuta la acción de volver atrás.
- **Botón `+`:** sale de la aplicación.