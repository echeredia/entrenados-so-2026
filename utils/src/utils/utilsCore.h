#ifndef UTILSCORE_H_
#define UTILSCORE_H_

#include <utils/utils.h>
#include <signal.h>
#include <errno.h>

// Utils del Core:
//   1. Contexto y protocolo (también los usan Planificador y Placa) → utilsCore.c
//   2. Estructuras del ciclo de instrucción
//   3. Funciones del Core → core/src/core.c


/* ===== 1. CONTEXTO DE EJECUCIÓN Y PROTOCOLO ===== */

/* CONTEXTO DE EJECUCIÓN */
// Los 14 registros del Core. El Planificador guarda uno por Job (en 0 al crearlo).
typedef struct {
    uint32_t pc;                        // Próxima instrucción (empieza en 0)
    uint32_t p0, p1, p2, p3, p4, p5;    // Direcciones lógicas
    uint32_t ax, bx, cx, dx;            // Propósito general
    uint32_t e1, e2, e3;                // Operandos de entrenamiento
} t_contexto;

#define CANTIDAD_REGISTROS 14
#define TAMANIO_CONTEXTO   (CANTIDAD_REGISTROS * sizeof(uint32_t))

/* MOTIVOS DE DEVOLUCIÓN */
// En una interrupción, el Core devuelve el mismo motivo que recibió
typedef enum {
    MOTIVO_FIN_DE_QUANTUM = 1,
    MOTIVO_ERROR
} t_motivo_devolucion;

char* motivo_devolucion_to_string(t_motivo_devolucion motivo);
void  contexto_inicializar(t_contexto* contexto);

/* SERIALIZACIÓN DEL CONTEXTO */
// Registro por registro, para no depender del padding del struct
void agregar_contexto_a_paquete(t_paquete* paquete, t_contexto* contexto);
void buffer_read_contexto(t_buffer* buffer, t_contexto* contexto);

/* DIRECCIONES FÍSICAS */
// Un par por cada página de un rango. Viajan como [cantidad] + [dirección][tamaño] por par
typedef struct {
    uint32_t direccion;
    uint32_t tamanio;
} t_direccion_fisica;

void    agregar_direcciones_a_paquete(t_paquete* paquete, t_list* direcciones);
t_list* buffer_read_direcciones(t_buffer* buffer);   // Lista de t_direccion_fisica*

/* MENSAJES */
// enviar_* arma y envía el paquete. recibir_* se llama después de recibir_operacion().
// Devuelven 0, o -1 si se cortó la conexión.
//
// Syscalls (Core → Planificador):
//   No bloqueantes, responden OK/ERROR siempre como paquete (ALLOC: OK + [dirección]):
//     SYSCALL_INIT_JOB [JID][archivo]   SYSCALL_ALLOC [JID][tamaño]   SYSCALL_FREE [JID][dirección]
//   Bloqueantes, sin respuesta (el PC ya apunta a la próxima instrucción):
//     SYSCALL_DELETE_CHECKPOINT [JID][contexto][nombre]   SYSCALL_EXIT [JID][contexto]
//   Bloqueantes de memoria, con las páginas lockeadas hasta que el Planificador las deslockee:
//     SYSCALL_LOAD_BATCH / SAVE_CHECKPOINT / LOAD_CHECKPOINT [JID][contexto][nombre][tamaño][direcciones]
//     SYSCALL_LABEL / SYSCALL_REPORT                         [JID][contexto][tamaño][direcciones]

// Planificador → Core
int enviar_dispatch(int socket, uint32_t jid, t_contexto* contexto);
int recibir_dispatch(int socket, uint32_t* jid, t_contexto* contexto);
int enviar_interrupcion(int socket, uint32_t jid, t_motivo_devolucion motivo);
int recibir_interrupcion(int socket, uint32_t* jid, t_motivo_devolucion* motivo);

// Core → Planificador
int enviar_devolucion_contexto(int socket, uint32_t jid, t_contexto* contexto, t_motivo_devolucion motivo);
int recibir_devolucion_contexto(int socket, uint32_t* jid, t_contexto* contexto, t_motivo_devolucion* motivo);

// Core → Placa: PLACA_OP_OBTENER_INSTRUCCION [JID][PC]. La Placa responde
// OK + [línea], o ERROR sin payload si no hay instrucción en ese PC.
int   enviar_pedido_instruccion(int socket, uint32_t jid, uint32_t pc);
char* recibir_instruccion(int socket);   // Lee el payload del OK. NULL si se cortó la conexión

// Buffer vacío si el paquete no traía datos, NULL si se cortó la conexión
t_buffer* recibir_payload(int socket);


/* ===== 2. ESTRUCTURAS DEL CICLO DE INSTRUCCIÓN ===== */

/* CODIFICACIÓN DE INSTRUCCIONES */
typedef enum {
    // Básicas
    INST_NOOP,
    INST_SET,
    INST_SUM,
    INST_SUB,
    INST_JNZ,
    // Entrenamiento
    INST_FORWARD,
    INST_BACKWARD,
    INST_UPDATE,
    // Syscalls
    INST_INIT_JOB,
    INST_ALLOC,
    INST_FREE,
    INST_LOAD_BATCH,
    INST_LABEL,
    INST_REPORT,
    INST_SAVE_CHECKPOINT,
    INST_LOAD_CHECKPOINT,
    INST_DELETE_CHECKPOINT,
    INST_EXIT,

    INST_DESCONOCIDA
} t_codigo_instruccion;

// Fila de la tabla del Decode
typedef struct {
    char*                nombre;
    t_codigo_instruccion codigo;
    int                  cantidad_parametros;
    bool                 es_syscall;
    bool                 requiere_traduccion;
} t_definicion_instruccion;

// Resultado del Decode
typedef struct {
    t_codigo_instruccion codigo;
    char*  nombre;               // "SET"
    char*  parametros_texto;     // "AX 6"
    char** parametros;           // {"AX", "6", NULL}
    int    cantidad_parametros;
    bool   es_syscall;
    bool   requiere_traduccion;  // Usa la MMU
} t_instruccion;

/* ESTADO DE LA EJECUCIÓN */
typedef struct {
    uint32_t   jid;
    t_contexto contexto;
    bool       pc_actualizado;   // La instrucción ya modificó el PC: no sumar 1
} t_ejecucion;

typedef enum {
    EJECUCION_CONTINUA,     // Sigue: pasa a Check Interrupt
    EJECUCION_FINALIZADA,   // El Job dejó el Core
    EJECUCION_ERROR         // Se devuelve con MOTIVO_ERROR
} t_resultado_ejecucion;


/* ===== 3. FUNCIONES DEL CORE (core/src/core.c) ===== */

/* PARAMETROS */
bool   iniciar_parametros_core(char* path_config, char* identificador);
bool   config_core_es_valida(t_config* config, char* path_config);
t_log* iniciar_logger_core(char* identificador, char* log_level_config);

/* COMUNICACIONES - CONEXIÓN */
bool iniciar_conexion_modulos(void);
bool conectar_con_placa(void);
bool conectar_con_planificador(void);

/* COMUNICACIONES - PLACA */
char* pedir_instruccion_a_placa(uint32_t jid, uint32_t pc);
void  marcar_placa_desconectada(void);

/* COMUNICACIONES - PLANIFICADOR */
bool esperar_dispatch(uint32_t* jid, t_contexto* contexto);
void devolver_contexto(uint32_t jid, t_contexto* contexto, t_motivo_devolucion motivo);
int  solicitar_syscall_no_bloqueante(t_paquete* paquete, t_buffer** respuesta);
void enviar_syscall_bloqueante(t_paquete* paquete);
int  recibir_operacion_no_interrupcion(void);
void descartar_mensaje_planificador(int operacion);
void marcar_planificador_desconectado(void);
void tomar_job(uint32_t jid);
void liberar_job(void);

/* INTERRUPCIONES */
bool hay_mensaje_sin_leer(void);
void atender_interrupcion(void);
bool hay_interrupcion_pendiente(t_motivo_devolucion* motivo);

/* CICLO DE INSTRUCCION */
void                  ejecutar_job(uint32_t jid, t_contexto* contexto);
t_resultado_ejecucion ciclo_de_instruccion(t_ejecucion* ejecucion);
char*                 etapa_fetch(t_ejecucion* ejecucion);
t_instruccion*        etapa_decode(char* linea);
t_resultado_ejecucion etapa_execute(t_ejecucion* ejecucion, t_instruccion* instruccion);
void                  actualizar_program_counter(t_ejecucion* ejecucion);
t_resultado_ejecucion etapa_check_interrupt(t_ejecucion* ejecucion);
t_resultado_ejecucion devolver_por_error(t_ejecucion* ejecucion);

/* DECODE */
const t_definicion_instruccion* buscar_definicion_instruccion(char* nombre);
void                            instruccion_destruir(t_instruccion* instruccion);

/* INSTRUCCIONES BASICAS */
t_resultado_ejecucion ejecutar_instruccion_basica(t_ejecucion* ejecucion, t_instruccion* instruccion);
uint32_t*             registro_destino(t_ejecucion* ejecucion, char* nombre);

/* SYSCALLS */
t_resultado_ejecucion ejecutar_syscall(t_ejecucion* ejecucion, t_instruccion* instruccion);
t_paquete*            crear_paquete_syscall(op_code syscall, t_ejecucion* ejecucion);
t_paquete*            crear_paquete_syscall_bloqueante(op_code syscall, t_ejecucion* ejecucion);
t_resultado_ejecucion solicitar_syscall(t_ejecucion* ejecucion, t_paquete* paquete, t_buffer** respuesta);
t_resultado_ejecucion syscall_init_job(t_ejecucion* ejecucion, char** parametros);
t_resultado_ejecucion syscall_alloc(t_ejecucion* ejecucion, char** parametros);
t_resultado_ejecucion syscall_free(t_ejecucion* ejecucion, char** parametros);
t_resultado_ejecucion syscall_delete_checkpoint(t_ejecucion* ejecucion, char** parametros);
t_resultado_ejecucion syscall_exit(t_ejecucion* ejecucion);

/* REGISTROS */
uint32_t* registro_obtener(t_contexto* contexto, char* nombre);
uint32_t* registro_parametro(t_ejecucion* ejecucion, char* nombre);
uint32_t  operando_valor(t_contexto* contexto, char* operando);

/* TERMINAR PROGRAMA */
void terminar_programa_core(void);

#endif /* UTILSCORE_H_ */
