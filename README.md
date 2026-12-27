# Femme Help — Paquete .geode

## Calidades de textura de Geometry Dash incluidas
- **Low (base)**: `resources/femme_*.png` (desde `calidad baja`: 37 sprites)
- **Medium (`-hd`)**: `resources/femme_*-hd.png` (desde `calidad media`: 37 sprites)
- **High (`-uhd`)**: `resources/femme_*-uhd.png` (desde `calidad alta`: 0 sprites, usando media como respaldo hasta que añadas los .webp en calidad alta/)

Todos los sprites principales se exportan en PNG con **recorte automático del fondo blanco** (flood-fill desde los bordes para conservar brillos internos y ojos).

## Extras soportados
- **Rotación de poses extra**: `resources/sprites/` (7 poses seleccionadas).
- **Sprites de texto**: `resources/text/text_ask.png`, `text_yes.png`, `text_no.png`, `text_sorry.png`.
- **Voces**: `resources/voices/voice_ask.mp3`, `voice_yes.mp3`, `voice_no.mp3`, `voice_sorry.mp3` (incluidas en el paquete con audio en japonés).

## Compilar el .geode instalable (importante)
Geometry Dash / Geode necesita el binario compilado (`user.femme-help.dll` en Windows, `.so` en Android, `.dylib` en macOS/iOS) dentro del archivo `.geode`. Sin ese binario, Geode muestra **NotFound: os error 2**.

1. Crea un repositorio en GitHub y sube el contenido de este proyecto (incluyendo la carpeta `.github/`, `src/`, `resources/`, `CMakeLists.txt` y `mod.json`).
2. Ve a la pestaña **Actions** y espera a que termine **Build Femme Help (.geode)**.
3. Descarga el artifact **Build Output**, extrae el archivo `user.femme-help.geode` compilado y colócalo en la carpeta `geode/mods/` de Geometry Dash.

Alternativa local: ejecuta `geode build` con el Geode SDK instalado.
