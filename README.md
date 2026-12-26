<img src="res/logo.png" width="200" alt="Vyzua">

# Vyzua

Visor de modelos 3D para Windows, con miniaturas y vista previa en el Explorador.
C++17 y Direct3D 11, sin dependencias externas.

**[Descargar el instalador](https://github.com/NikoGox/Vyzua/releases/latest/download/VyzuaSetup.exe)** · Windows 10 u 11 de 64 bits

**Formatos:** OBJ, STL, PLY, OFF, GLB, GLTF, FBX (7.x), 3MF y DAE.
No admite glTF con compresión Draco o meshopt, ni FBX 6 o anterior.

## Qué hace

- **Visor con pestañas:** todos los modelos se abren en la misma ventana.
- **Colores:** originales, por malla, por piezas sueltas, normales o arcilla, con los triángulos superpuestos si se quiere.
- **Estudio:** reflejos y materiales (plástico, metal, semitransparente) con selector de color.
- **Arrastrar:** saca el archivo abierto hacia Creality Print, una carpeta u otro programa.
- **Carpetas:** bajo la lista de mallas, los modelos de la carpeta con su miniatura; atrás, adelante, subir y dirección editable.
- **Explorador de Windows:** miniaturas de los modelos y panel de vista previa interactivo (`Alt+P`).

## Compilar

Hace falta Visual Studio 2022 (o sus Build Tools) con C++, el SDK de Windows y CMake 3.20 o posterior.

```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release --target VyzuaSetup
```

El instalador queda en `build\Release\VyzuaSetup.exe`. Instala solo para el usuario actual, sin
permisos de administrador; `/S` lo hace en silencio.

## Atajos

| Tecla | Acción |
| --- | --- |
| `1` a `6` | Modo de color |
| `W` | Sólido, con malla o solo malla |
| `F` / `G` / `P` | Encuadrar / cuadrícula / lista de mallas |
| `E` | Mostrar u ocultar el explorador de carpetas |
| `Alt+←` / `Alt+→` / `Alt+↑` | Carpeta atrás / adelante / subir |
| `H` | Ocultar o mostrar la malla seleccionada |
| `←` `→` | Modelo anterior o siguiente de la carpeta |
| `Ctrl+O` / `Ctrl+S` | Abrir / guardar imagen |
| `Ctrl+T` / `Ctrl+W` / `Ctrl+Tab` | Nueva pestaña / cerrar / siguiente |

## Estructura

- `src/core`: lectores de formatos y geometría.
- `src/render`: Direct3D 11, sombreadores y control del visor.
- `src/app`: ventana principal, pestañas y explorador de carpetas.
- `src/shell`: extensión del Explorador. Las miniaturas se dibujan en un proceso aparte, así que un archivo dañado no afecta al Explorador.
- `src/setup`: instalador y desinstalador.
- `tests`: generador de modelos de prueba y pruebas de la extensión, el registro y la interfaz.

## Colaborar

Errores, ideas y cambios son bienvenidos: mira [CONTRIBUTING.md](CONTRIBUTING.md).

## Licencia

El código es libre, con [licencia MIT](LICENSE). El nombre Vyzua y el logo del pato (`res/logo.png`,
`res/vyzua.ico` y `res/origen`) no están incluidos: si publicas tu propia versión, usa otros.
