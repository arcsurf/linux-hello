# linux-hello

Inicia sesión en Linux con tu cara, con las mismas cámaras infrarrojas que Windows Hello.
[English version](README.md)

Sirve para `sudo`, los avisos de administrador (polkit), la pantalla de bloqueo y el inicio de sesión. La
contraseña sigue funcionando siempre y todo se queda en tu equipo: sin cuentas y sin red.

## Instalación

```sh
git clone https://github.com/arcsurf/linux-hello && cd linux-hello
./install.sh
```

El instalador detecta la distribución e instala el paquete nativo de la última versión publicada (o el de
`dist/`, si lo compilaste tú).

| Distribución | Paquete |
|---|---|
| Fedora 44, 45 | RPM |
| RHEL, AlmaLinux, Rocky, CentOS Stream 9 y 10 | RPM (el mismo) |
| Debian 12, 13 | DEB |
| Ubuntu 22.04, 24.04, 26.04 y derivadas como Mint | DEB (el mismo) |
| openSUSE Tumbleweed | RPM |
| Arch Linux y derivadas | paquete de pacman |

RHEL y sus derivadas se prueban en AlmaLinux. En Fedora Atomic el instalador usa `rpm-ostree`, que no está
cubierto por las pruebas automáticas.

Después:

```sh
linux-hello devices        # ¿aparece la cámara infrarroja?
sudo linux-hello enroll    # registra tu cara
sudo linux-hello test      # puntuación en directo
sudo linux-hello enable    # sudo, avisos de administrador y pantalla de bloqueo
sudo linux-hello enable login   # también la pantalla de inicio de sesión
```

O abre **Linux Hello** en el menú de aplicaciones. Si usas gafas, regístrate una vez con ellas y otra sin ellas.

`sudo linux-hello disable` deshace todos los cambios en la configuración del sistema. También lo hace
`./install.sh --uninstall`, que además borra las caras registradas.

## Cámaras

Las cámaras Windows Hello mantienen apagado el emisor infrarrojo hasta que el equipo lo pide; por eso muchas se
ven negras en Linux. Microsoft define un control USB estándar para encenderlo y linux-hello lo usa, así que no
depende de una lista de modelos:

| Cámara | Compatibilidad |
|---|---|
| USB con el control de autenticación facial o de linterna IR de Microsoft | automática; aparece como «Compatible con Windows Hello» |
| USB infrarrojas cuyo emisor se enciende solo | automática |
| USB infrarrojas que necesitan una orden propia del fabricante | se indica en `ir_control` |
| Webcams normales en color | desactivadas; `allow_rgb = true`. **Una foto puede engañarlas** |
| Cámaras MIPI (muchas Surface y algunos portátiles Intel recientes) | solo si el kernel las ofrece como dispositivo V4L2 normal |

Se ha probado con hardware real la Lenovo 500. Se agradecen informes de otros modelos con la salida de
`linux-hello devices`.

## Seguridad

Léelo antes de confiar en él.

- **Es una comodidad, no una contraseña más fuerte.** No tiene certificación de seguridad, a diferencia de Windows Hello.
- Con iluminación alternada, la cara tiene que estar iluminada por el emisor de la cámara. Eso descarta pantallas
  de móvil u ordenador, que no emiten infrarrojos. **No** demuestra que la cara tenga volumen: una buena foto
  infrarroja, una máscara o una cámara USB maliciosa podrían colarse.
- Con el umbral por defecto, medido con fotos en gris del conjunto [LFW](http://vis-www.cs.umass.edu/lfw/),
  coincidió 1 de cada 100.000 comparaciones con extraños y falló el 0,8 % con la persona correcta. Son fotos de luz
  visible: con infrarrojos las cifras serán distintas, y peores con familiares y gemelos.
- Con `sudo` o polkit activados, un programa que se ejecute con tu usuario puede pedir permisos de administrador
  mientras estás delante de la cámara, y tu cara los concederá. Si te preocupa, no los actives.
- Nunca actúa en sesiones SSH y se pausa un minuto tras cinco rechazos.
- Los datos de la cara son vectores numéricos, no fotos, en `/var/lib/linux-hello`. Solo root puede leerlos; no
  están cifrados, así que usa cifrado de disco.
- Entrar con la cara no puede abrir KWallet ni el llavero de GNOME, porque están cifrados con tu contraseña.

Para compilar y ejecutar las pruebas, consulta el [README en inglés](README.md#build).

## Licencia

MIT. Los paquetes incluyen OpenCV y los modelos: [THIRD-PARTY.md](packaging/THIRD-PARTY.md).
