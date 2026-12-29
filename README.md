# EntrenadOS

Simulación distribuida de un sistema operativo que administra trabajos de entrenamiento sobre un cluster, escrita en C para Linux. Son cuatro programas que se comunican por sockets TCP y pueden correr en computadoras distintas.

Trabajo práctico integrador de **Sistemas Operativos**, UTN FRBA, segundo cuatrimestre de 2026. Aprobado el 19/12/2026. Grupo **los-kernelitos**.

## Arquitectura

```mermaid
flowchart LR
    C1[Core 1] --> P[Planificador]
    C2[Core N] --> P
    C1 --> M[Placa]
    C2 --> M
    P --> M
    P --> S[Storage]
```

| Módulo | Equivale a | Qué hace |
|---|---|---|
| **Planificador** | Kernel | Administra los Jobs (procesos) con un modelo de 5 estados y atiende sus syscalls |
| **Core** | CPU | Ejecuta el ciclo de instrucción y traduce direcciones lógicas a físicas |
| **Placa** | Memoria RAM y swap | Guarda las instrucciones y la memoria paginada de los Jobs |
| **Storage** | Sistema de archivos | Persiste los checkpoints en un volumen propio de tipo FAT |

## Qué implementa

**Planificador**
- Corto plazo con FIFO, Round Robin y HRRN; largo plazo con grado de multiprogramación.
- Varios Cores a la vez, que se pueden conectar y desconectar durante la ejecución.
- Servicios de entrada y salida con cola FIFO: carga de datos, ingreso por teclado y reportes.

**Core**
- Ciclo Fetch, Decode, Execute y Check Interrupt, con 18 instrucciones.
- MMU que detecta page faults y traduce accesos que cruzan varias páginas.

**Placa**
- Paginación bajo demanda con reemplazo global LRU o CLOCK-M.
- Área de intercambio en disco, a la que solo bajan las páginas modificadas.
- Bloqueo de páginas mientras hay una operación en curso sobre ellas.

**Storage**
- Volumen con superbloque, tabla FAT, directorio y bloques de datos.
- Journal de tipo *redo*: si el proceso se corta, al reiniciar rehace las operaciones confirmadas y descarta las incompletas.
- Servidor multihilo y consola para inspeccionar el volumen (`INFO`, `LS`, `CAT`, `WRITE`, `RM`).

## Compilación

Hace falta Linux, `gcc`, `make`, la biblioteca `readline` y las [so-commons-library](https://github.com/sisoputnfrba/so-commons-library) de la cátedra.

```bash
for modulo in storage placa planificador core; do make -C "$modulo"; done
```

## Ejecución

Antes de empezar, cambiar `PATH_STORAGE` en `storage/storage.config` por una carpeta propia que exista. Después, cada programa va en su terminal, desde la raíz del repositorio y en este orden:

```bash
./storage/bin/storage storage/storage.config
./placa/bin/placa placa/placa.config
./planificador/bin/planificador planificador/planificador.config "$PWD/planificador/job_inicial.pseudo"
./core/bin/core core/core_1.config 1
```

El Job inicial de ejemplo ejecuta `NOOP` y `EXIT`. Los algoritmos, tamaños, retardos, IP y puertos se cambian en los archivos `.config`.

## Equipo

| Módulo | Autores |
|---|---|
| Planificador | [JulianRamiroHermida](https://github.com/JulianRamiroHermida), [frantute](https://github.com/frantute) |
| Core | [Alexbf10](https://github.com/Alexbf10) |
| Placa | [servasquezlizana](https://github.com/servasquezlizana) |
| Storage | [echeredia](https://github.com/echeredia) |

La biblioteca compartida `utils` y la integración fueron trabajo de todo el grupo. El detalle de cada aporte está en el historial de commits.
