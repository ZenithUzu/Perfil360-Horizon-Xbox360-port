[English](README.en.md)

# Horizon 360 — Perfil360

Port homebrew para **Xbox 360** de las herramientas de **Horizon** (el editor de perfiles y partidas de Wemod),
que corre directamente en la consola. Hecho con [xsdk](https://github.com/xenosworks/xsdk).

> Este fue el último port de **ZenithUzu** antes de vender su Xbox 360. Si quieres continuarlo, ¡adelante! Abajo
> dice qué funciona, qué falta y cómo compilarlo.

## Estado

| Herramienta | Estado |
|---|---|
| Interfaz estilo Horizon (Office 2010 Silver, pestañas y miniaturas originales) | ✅ Probado en consola |
| Lectura de perfiles, juegos y logros (STFS + GPD/XDBF) | ✅ Probado en consola |
| Achievement Unlocker | ✅ Probado en consola (desbloquea; la firma puede fallar, ver abajo) |
| Avatar Award Unlocker | ⚠️ Sin probar |
| Profile Data Editor (zona, reputación, corona) | ⚠️ Sin probar |
| Package Manager / Device Explorer (extraer e inyectar archivos del mismo tamaño) | ⚠️ Sin probar |
| Editor de Assassin's Creed II (dinero) | ❌ No encuentra el dinero todavía |
| Las otras ~120 herramientas de Horizon | Aparecen en gris como "Próximamente" |

### Seguridad

Antes de cambiar un paquete, el programa: copia el paquete entero a `respaldos/` junto al .xex, comprueba que todas
las huellas (hashes) coincidan y, si alguna no coincide, **no escribe nada**. Después de escribir, rehashea el
paquete y vuelve a revisarlo.

### La firma

Se intenta firmar con la llave de la consola (`XeKeysConsolePrivateKeySign`, ordinal `0x256`). Con BadUpdate esa
llamada falla, así que el paquete conserva su firma anterior. En la misma consola funciona igual; en otra consola
podría marcarse como dañado. Una mejora pendiente es firmar con la llave que trae horizon-v2.

## Lo que falta (ideas para quien continúe)

1. Hacer crecer archivos dentro del GPD y del paquete STFS (bloques nuevos). Destraba editar textos, crear
   ajustes que faltan, Game Adder e inyectar archivos de otro tamaño.
2. Firmar con la llave de horizon-v2 (RSA).
3. LZO1X/LZO2A para los editores de Brotherhood, Revelations, III, IV y Rogue.
4. Portar más editores de `PackageEditors/` de horizon-v2: se agregan en `src/games.c`.

## Compilar

1. Compila [xsdk](https://github.com/xenosworks/xsdk) y su toolchain (`tools/toolchain/build.sh`).
2. Agrega a `imports/imports.txt` de xsdk la línea `xboxkrnl.exe  0x256  XeKeysConsolePrivateKeySign` y vuelve a compilar xsdk.
3. Si cambias las imágenes: `python3 tools/make_assets.py <horizon-v2>/Horizon`.
4. `cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=<xsdk>/cmake/xsdk.cmake && cmake --build build`

Copia `build/perfil360.xex` a la consola y ábrelo desde Aurora. Cada ejecución escribe `perfil360.log` junto al .xex.

## Estructura

- `src/main.c`: interfaz y pantallas.
- `src/stfs.c`: paquetes STFS: leer, revisar huellas, escribir, rehashear y firmar.
- `src/xdbf.c`: GPD: juegos, logros, premios de avatar y ajustes.
- `src/games.c`: editores de juegos.
- `src/img.c`, `img.vert`, `img.frag`: dibujo de las miniaturas.
- `tools/make_assets.py`: genera `assets/atlas.bin` y `src/assets.h` desde horizon-v2.

## Créditos

- **ZenithUzu (Axel):** idea, pruebas en su Xbox 360 y dirección del proyecto.
- **Claude** (Anthropic): escribió el código junto con ZenithUzu.
- **unknownv2:** autor de Horizon, liberado como dominio público en [horizon-v2](https://github.com/unknownv2/horizon-v2). Las imágenes y la lógica portada vienen de ahí.
- **xenosworks:** [xsdk](https://github.com/xenosworks/xsdk), el SDK homebrew con el que está hecho.
- Los formatos STFS y XDBF están documentados por la comunidad (Free60, Velocity).

Este proyecto no está afiliado a Microsoft, Wemod ni Ubisoft. Xbox y Xbox 360 son marcas de Microsoft. Edita perfiles
y partidas solo sin conexión a Xbox Live.

## Licencia

Dominio público ([Unlicense](LICENSE)), igual que horizon-v2.
