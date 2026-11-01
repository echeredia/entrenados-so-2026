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

    // -------------------- Generales --------------------
    OK,
    ERROR,

    // -------------------- Core (checkpoint 2) --------------------
    // Al final para no renumerar los anteriores. Payloads en utilsCore.h.
    DISPATCH,             // Planificador → Core: [JID][contexto]
    INTERRUPCION,         // Planificador → Core: [JID][motivo]
    DEVOLUCION_CONTEXTO,  // Core → Planificador: [JID][contexto][motivo]

    // -------------------- Core (checkpoint 3) --------------------
    PAGE_FAULT            // Core → Planificador: [JID][contexto][página]. El PC queda en la instrucción que falló
} op_code;

// Operaciones que atiende la Placa (numeración de placa/src/utils_placa.h).
// Toda respuesta es un paquete: OK con los datos indicados, o ERROR sin payload.
// [datos] = [tamaño][bytes]
//   PLACA_OP_CREAR_JOB           [JID][archivo]                  → OK
//   PLACA_OP_OBTENER_INSTRUCCION [JID][PC]                       → OK + [línea]
//   PLACA_OP_ASIGNAR_ESPACIO     [JID][tamaño]                   → OK + [dirección lógica]
//   PLACA_OP_LIBERAR_ESPACIO     [JID][dirección lógica]         → OK
//   PLACA_OP_OBTENER_MARCO       [JID][página]                   → OK + [marco] / PLACA_OP_PAGE_FAULT
//   PLACA_OP_CARGAR_PAGINA       [JID][página]                   → OK
//   PLACA_OP_LEER_DATOS          [JID][dirección física][tamaño] → OK + [datos]
//   PLACA_OP_ESCRIBIR_DATOS      [JID][dirección física][datos]  → OK
//   PLACA_OP_DESLOCKEAR          [JID]                           → OK
//   PLACA_OP_FINALIZAR_JOB       [JID]                           → OK
//   PLACA_OP_TAM_PAGINA          [JID]                           → OK + [tamaño de página]
typedef enum {
    PLACA_OP_CREAR_JOB = 1000,
    PLACA_OP_OBTENER_INSTRUCCION,
    PLACA_OP_ASIGNAR_ESPACIO,
    PLACA_OP_LIBERAR_ESPACIO,
    PLACA_OP_OBTENER_MARCO,
    PLACA_OP_CARGAR_PAGINA,
    PLACA_OP_LEER_DATOS,
    PLACA_OP_ESCRIBIR_DATOS,
    PLACA_OP_DESLOCKEAR,
    PLACA_OP_FINALIZAR_JOB,
    PLACA_OP_PAGE_FAULT,          // Respuesta a OBTENER_MARCO: la página no está en memoria
    PLACA_OP_TAM_PAGINA
} placa_op_code;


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
void      buffer_destroy(t_buffer* buf);
void      buffer_destroy_keep_stream(t_buffer* buf);

#endif /* UTILS_H_ */
