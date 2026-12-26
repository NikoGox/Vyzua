# Colaborar en Vyzua

Se aceptan errores, ideas y código.

## Avisar de un error

Abre un [issue](https://github.com/NikoGox/Vyzua/issues) con la versión de Vyzua y de Windows, los pasos
para repetirlo y, si falla con un modelo concreto y puedes compartirlo, el archivo.

## Proponer un cambio

1. Si es grande, abre antes un issue para comentarlo.
2. Haz un fork, crea una rama y compila siguiendo el [README](README.md#compilar).
3. Prueba lo que hayas tocado.
4. Abre un pull request que explique qué cambia y por qué. Si afecta a la interfaz, añade una captura.

Mejor un cambio por pull request. El proyecto no usa bibliotecas externas: si crees que hace falta una,
coméntalo primero.

## Pruebas

Necesitan Python 3 con Pillow. Cierra Vyzua antes de empezar.

```powershell
python tests\make_models.py modelos
mkdir capturas
python tests\browser_test.py build\Release\Vyzua.exe modelos capturas
```

La primera orden crea modelos de prueba de varios formatos, incluidos algunos dañados. La última
comprueba el explorador de carpetas y deja capturas en `capturas`. No subas esas dos carpetas.

## Licencia

Al enviar un cambio aceptas que se publique con la [licencia MIT](LICENSE) del proyecto.
