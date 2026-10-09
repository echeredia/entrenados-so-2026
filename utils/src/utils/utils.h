#ifndef UTILS_H_
#define UTILS_H_

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netdb.h>
#include <unistd.h>
#include <string.h>
#include <pthread.h>
#include <commons/log.h>
#include <commons/config.h>
#include <commons/string.h>
#include <commons/collections/list.h>

// =============================================================================
// CONSTANTES
// =============================================================================

#define PUERTO_DEFAULT "5000"
#define BACKLOG 32

// Reintentos de conexión
#define CONEXION_REINTENTOS_INFINITOS 0
#define CONEXION_DELAY_DEFAULT_SEG    1

// =============================================================================
// PROTOCOLO DE MENSAJES
// =============================================================================
//
// Cada mensaje viaja como: [ op_code (4 bytes) | tamaño_buffer (4 bytes) | buffer ]
//
// Convención de prefijos:
//   * HANDSHAKE*  → identificación que envía todo cliente al conectarse.
//   * SYSCALL_*   → syscall que el Core eleva al Planificador (no puede
//                   resolverla localmente).
//   * REQ_*/RES_* → pedido/respuesta entre Planificador↔Placa y
//                   Planificador↔Storage. TODO: terminar de definir el
//                   payload de cada una en docs/PROTOCOLO.md cuando se
//                   confirme el formato exacto con la cátedra (ver enunciado:
//                   administración de memoria en Placa, checkpoints en
//                   Storage).
//
// =============================================================================

typedef enum {
    // -------------------- Identificación de módulos --------------------
    HANDSHAKE = 1,        // Cualquier módulo → servidor, al conectarse (payload: t_modulo + string identificador)
    HANDSHAKE_OK,         // Servidor → Cliente: identificación aceptada
    HANDSHAKE_ERROR,      // Servidor → Cliente: identificación rechazada

    // -------------------- Mensajes genéricos --------------------
    MENSAJE,
    PAQUETE,

    // -------------------- Syscalls: Core → Planificador --------------------
    // El Core no puede resolver estas por sí mismo; se las eleva al
    // Planificador y espera respuesta (payload de cada una: TODO, definir en
    // docs/PROTOCOLO.md a partir del enunciado de cada syscall).
    SYSCALL_INIT_JOB,
    SYSCALL_ALLOC,
    SYSCALL_FREE,
    SYSCALL_LOAD_BATCH,
    SYSCALL_LABEL,
    SYSCALL_REPORT,
    SYSCALL_SAVE_CHECKPOINT,
    SYSCALL_LOAD_CHECKPOINT,
    SYSCALL_DELETE_CHECKPOINT,
    SYSCALL_EXIT,

    // -------------------- Planificador → Core --------------------
    EJECUTAR_JOB,         // Acá tenés un Job: payload = t_contexto_ejecucion (registros)
    INTERRUPCION,         // Dejá de ejecutar y devolveme el Job ya (fin de quantum en RR)

    // -------------------- Core → Planificador --------------------
    DEVOLVER_JOB,         // Devuelvo el Job: payload = motivo (uint32) + t_contexto_ejecucion

    // -------------------- Generales --------------------
    OK,
    ERROR
} op_code;

/**
 * Motivo por el cual el Core devuelve un Job al Planificador (payload de
 * DEVOLVER_JOB). No confundir con las Syscalls bloqueantes (SAVE_CHECKPOINT,
 * etc.), que también liberan el Core pero se identifican con su propio
 * op_code en vez de pasar por DEVOLVER_JOB.
 */
typedef enum {
    MOTIVO_INTERRUPCION = 1,  // Check Interrupt: le llegó INTERRUPCION (fin de quantum)
    MOTIVO_SYSCALL_EXIT,      // El Job ejecutó la instrucción EXIT
    MOTIVO_PAGE_FAULT         // TODO (checkpoint 3): página no residente en la Placa
} t_motivo_devolucion;


/**
 * Identificadores de módulo. Se usan en el handshake para que el que
 * escucha sepa quién se está conectando (y pueda loguear
 * "## Módulo: <NOMBRE_MODULO_CONECTADO>" como pide el checkpoint 1).
 */
typedef enum {
    MODULO_DESCONOCIDO = 0,
    MODULO_PLANIFICADOR,
    MODULO_CORE,
    MODULO_PLACA,
    MODULO_STORAGE
} t_modulo;

/** Nombre legible de un t_modulo, para loguear "## Módulo: <NOMBRE>". */
char* modulo_to_string(t_modulo modulo);


// =============================================================================
// CONTEXTO DE EJECUCIÓN
// =============================================================================
//
// Los registros del Core (ver enunciado, Módulo Core). El Planificador le
// manda una copia al Core junto con el JID a ejecutar (EJECUTAR_JOB), y el
// Core la devuelve actualizada al liberar el Job (DEVOLVER_JOB).
//
// Es un struct "plano" (solo uint32_t, sin punteros), así que viaja como un
// único bloque de bytes: agregar_contexto_a_paquete()/buffer_read_contexto().
//
// =============================================================================

typedef struct {
    uint32_t pc;                   // Program Counter
    uint32_t p0, p1, p2, p3, p4, p5; // Direcciones lógicas
    uint32_t ax, bx, cx, dx;         // Propósito general
    uint32_t e1, e2, e3;             // Operandos de instrucciones de entrenamiento
} t_contexto_ejecucion;


// =============================================================================
// ESTRUCTURAS DE BUFFER / PAQUETE
// =============================================================================

typedef struct {
    uint32_t size;
    uint32_t offset;
    void*    stream;
} t_buffer;

typedef struct {
    op_code   codigo_operacion;
    t_buffer* buffer;
} t_paquete;


// Logger global (compartido por libutils para sus logs internos). Cada
// módulo debe asignarlo a su propio t_log* apenas lo crea.
extern t_log* logger;


// =============================================================================
// SERVIDOR
// =============================================================================

int iniciar_servidor(char* puerto);
int esperar_cliente(int socket_servidor);
int cerrar_servidor(int socket_servidor);


// =============================================================================
// CLIENTE
// =============================================================================

int crear_conexion(char* ip, char* puerto);
int cerrar_conexion(int socket_cliente);
void liberar_conexion(int socket_cliente);

/**
 * Conecta a `ip:puerto` reintentando ante fallo.
 *
 *   max_intentos <= 0  → reintenta indefinidamente.
 *   delay_seg    <= 0  → usa CONEXION_DELAY_DEFAULT_SEG.
 *
 * Loguea cada intento. Devuelve el socket conectado (>=0) o -1 si se agota
 * max_intentos.
 */
int conectar_con_reintentos(char* ip, char* puerto, char* nombre_destino,
                            int max_intentos, int delay_seg);


// =============================================================================
// HANDSHAKE
// =============================================================================
//
// El handshake es el primer mensaje que un cliente manda al conectarse:
// identifica de qué módulo se trata. El servidor responde HANDSHAKE_OK (o
// HANDSHAKE_ERROR si el módulo no era el esperado en ese puerto) y recién
// ahí empieza el intercambio normal de operaciones.

/**
 * Envía el handshake al servidor y espera HANDSHAKE_OK.
 * Devuelve 0 si el servidor aceptó, -1 en otro caso (error de red o
 * HANDSHAKE_ERROR).
 */
int enviar_handshake(int socket, t_modulo modulo, char* identificador);

/**
 * Recibe el handshake de un cliente recién conectado y responde
 * automáticamente HANDSHAKE_OK/HANDSHAKE_ERROR.
 *
 * Output:
 *   *modulo_out → tipo de módulo identificado (MODULO_DESCONOCIDO si falló).
 *   *id_out     → identificador (string) enviado por el cliente. El llamador
 *                 debe hacer free() cuando ya no lo use. NULL si no vino.
 *
 * Pasar NULL en cualquier puntero out que no interese.
 *
 * Devuelve 0 si el handshake fue válido, -1 si falló (conexión cortada o
 * mensaje mal formado).
 */
int recibir_handshake(int socket, t_modulo* modulo_out, char** id_out);


// =============================================================================
// RECEPCIÓN
// =============================================================================

int     recibir_operacion(int socket_cliente);
void*   recibir_buffer(int* size, int socket_cliente);
char*   recibir_mensaje(int socket_cliente);
t_list* recibir_paquete(int socket_cliente);


// =============================================================================
// ENVÍO
// =============================================================================

int enviar_operacion(int socket_cliente, op_code codigo_operacion);
int enviar_buffer(int socket_cliente, void* buffer, int size);
int enviar_mensaje(int socket_cliente, char* mensaje);

t_paquete* crear_paquete(op_code codigo_operacion);
void       agregar_a_paquete(t_paquete* paquete, void* valor, int tamanio);
void       agregar_string_a_paquete(t_paquete* paquete, char* valor);
void       agregar_uint32_a_paquete(t_paquete* paquete, uint32_t valor);
void       agregar_contexto_a_paquete(t_paquete* paquete, t_contexto_ejecucion* contexto);
int        enviar_paquete(t_paquete* paquete, int socket_cliente);
void       eliminar_paquete(t_paquete* paquete);

// =============================================================================
// HELPERS DE BUFFER (lectura sin alocar varias veces)
// =============================================================================
//
// Cuando se recibe un paquete y se conoce su layout, conviene construir un
// `t_buffer` sobre el stream y leer campo a campo, EN EL MISMO ORDEN en que
// se escribió:
//
//   int size; void* stream = recibir_buffer(&size, socket);
//   t_buffer* buf = buffer_wrap(stream, size);
//   uint32_t pid    = buffer_read_uint32(buf);
//   char*    nombre = buffer_read_string(buf);
//   buffer_destroy(buf);
//
// =============================================================================

t_buffer* buffer_create(void);
t_buffer* buffer_wrap(void* stream, uint32_t size);
void      buffer_add(t_buffer* buf, void* data, uint32_t size);
void      buffer_add_uint32(t_buffer* buf, uint32_t value);
void      buffer_add_string(t_buffer* buf, char* str);
uint32_t  buffer_read_uint32(t_buffer* buf);
char*     buffer_read_string(t_buffer* buf);
void*     buffer_read(t_buffer* buf, uint32_t size);
t_contexto_ejecucion buffer_read_contexto(t_buffer* buf);
void      buffer_destroy(t_buffer* buf);
void      buffer_destroy_keep_stream(t_buffer* buf);

#endif /* UTILS_H_ */
