#include <utils/utilsCore.h>

// Core: ejecuta los Jobs con el ciclo Fetch → Decode → Execute → Check Interrupt.
// Tipos y prototipos en utils/src/utils/utilsCore.h.


/* ===== VARIABLES GLOBALES ===== */
// static: solo se usan en este archivo. No van en utilsCore.h porque ese header
// lo incluyen dos .c y daría "multiple definition" al linkear.

#define REINTENTOS_CONEXION       10
#define SEGUNDOS_ENTRE_REINTENTOS 1

static char* CLAVES_CONFIG[] = {
    "LOG_LEVEL", "IP_PLANIFICADOR", "PUERTO_PLANIFICADOR", "IP_PLACA", "PUERTO_PLACA", NULL
};

static t_config* config_core = NULL;
static char*     identificador_core = NULL;

static int  socket_planificador = -1;
static bool planificador_conectado = false;

static int  socket_placa = -1;
static bool placa_conectada = false;

static bool     hay_job_en_ejecucion = false;
static uint32_t jid_en_ejecucion = 0;

// Interrupción pendiente: se registra al llegar y se atiende en Check Interrupt
static bool                interrupcion_pendiente = false;
static t_motivo_devolucion motivo_interrupcion;


/* ===== MAIN ===== */

int main(int argc, char* argv[])
{
    if (argc < 3) {
        fprintf(stderr, "Uso: %s [Archivo Config] [Identificador]\n", argv[0]);
        return EXIT_FAILURE;
    }

    if (!iniciar_parametros_core(argv[1], argv[2])) return EXIT_FAILURE;

    // Si el otro extremo se cae, send() devuelve error en vez de matar el proceso
    signal(SIGPIPE, SIG_IGN);

    bool conectado = iniciar_conexion_modulos();

    if (conectado) {
        // Espera Jobs (JID + contexto) y los ejecuta hasta que se corte la conexión
        uint32_t   jid;
        t_contexto contexto;
        while (esperar_dispatch(&jid, &contexto)) {
            ejecutar_job(jid, &contexto);
            if (!placa_conectada) break;
        }
        log_debug(logger, "El Core %s deja de ejecutar Jobs", identificador_core);
    }

    terminar_programa_core();
    return conectado ? EXIT_SUCCESS : EXIT_FAILURE;
}


/* ===== PARAMETROS ===== */

bool iniciar_parametros_core(char* path_config, char* identificador)
{
    identificador_core = identificador;

    config_core = config_create(path_config);
    if (config_core == NULL) {
        fprintf(stderr, "No se pudo abrir el archivo de configuración: %s\n", path_config);
        return false;
    }
    if (!config_core_es_valida(config_core, path_config)) {
        config_destroy(config_core);
        config_core = NULL;
        return false;
    }

    logger = iniciar_logger_core(identificador, config_get_string_value(config_core, "LOG_LEVEL"));
    return true;
}

bool config_core_es_valida(t_config* config, char* path_config)
{
    for (int i = 0; CLAVES_CONFIG[i] != NULL; i++) {
        if (!config_has_property(config, CLAVES_CONFIG[i])) {
            fprintf(stderr, "Falta la clave %s en el archivo de configuración %s\n", CLAVES_CONFIG[i], path_config);
            return false;
        }
    }
    return true;
}

// Un log por Core: core_<id>.log
t_log* iniciar_logger_core(char* identificador, char* log_level_config)
{
    t_log_level nivel = log_level_from_string(log_level_config);
    bool nivel_invalido = (int) nivel == -1;
    if (nivel_invalido) nivel = LOG_LEVEL_INFO;

    char* archivo_log = string_from_format("core_%s.log", identificador);
    char* nombre_proceso = string_from_format("CORE_%s", identificador);
    t_log* nuevo_logger = log_create(archivo_log, nombre_proceso, true, nivel);
    free(archivo_log);
    free(nombre_proceso);

    if (nivel_invalido) {
        log_warning(nuevo_logger, "LOG_LEVEL inválido (%s): se usa INFO", log_level_config);
    }
    return nuevo_logger;
}


/* ===== COMUNICACIONES - CONEXIÓN ===== */

// Primero la Placa, para poder hacer el Fetch apenas llegue un Job
bool iniciar_conexion_modulos(void)
{
    return conectar_con_placa() && conectar_con_planificador();
}

bool conectar_con_placa(void)
{
    char* ip     = config_get_string_value(config_core, "IP_PLACA");
    char* puerto = config_get_string_value(config_core, "PUERTO_PLACA");

    socket_placa = conectar_con_reintentos(ip, puerto, "Placa", REINTENTOS_CONEXION, SEGUNDOS_ENTRE_REINTENTOS);
    if (socket_placa < 0) {
        log_error(logger, "No se pudo conectar con la Placa");
        return false;
    }
    if (enviar_handshake(socket_placa, MODULO_CORE, identificador_core) != 0) {
        log_error(logger, "Handshake con la Placa fue rechazado");
        return false;
    }

    placa_conectada = true;
    log_info(logger, "## Conectado a Placa exitosamente");
    return true;
}

bool conectar_con_planificador(void)
{
    char* ip     = config_get_string_value(config_core, "IP_PLANIFICADOR");
    char* puerto = config_get_string_value(config_core, "PUERTO_PLANIFICADOR");

    socket_planificador = conectar_con_reintentos(ip, puerto, "Planificador", REINTENTOS_CONEXION, SEGUNDOS_ENTRE_REINTENTOS);
    if (socket_planificador < 0) {
        log_error(logger, "No se pudo conectar con el Planificador");
        return false;
    }
    if (enviar_handshake(socket_planificador, MODULO_CORE, identificador_core) != 0) {
        log_error(logger, "Handshake con el Planificador fue rechazado");
        return false;
    }

    planificador_conectado = true;
    log_info(logger, "## Conectado a Planificador exitosamente");
    return true;
}


/* ===== COMUNICACIONES - PLACA ===== */

// Pide la instrucción `pc` del Job. NULL si no existe o se cortó la conexión.
char* pedir_instruccion_a_placa(uint32_t jid, uint32_t pc)
{
    if (enviar_pedido_instruccion(socket_placa, jid, pc) != 0) {
        marcar_placa_desconectada();
        return NULL;
    }

    int operacion = recibir_operacion(socket_placa);

    if (operacion == INSTRUCCION) {
        char* instruccion = recibir_instruccion(socket_placa);
        if (instruccion == NULL) marcar_placa_desconectada();
        return instruccion;
    }

    if (operacion == -1) {
        marcar_placa_desconectada();
        return NULL;
    }

    // La Placa no tiene esa instrucción
    t_buffer* payload = recibir_payload(socket_placa);
    if (payload == NULL) marcar_placa_desconectada();
    buffer_destroy(payload);
    log_error(logger, "JID: %u - La Placa no devolvió la instrucción del PC %u (op_code %d)", jid, pc, operacion);
    return NULL;
}

void marcar_placa_desconectada(void)
{
    if (placa_conectada) log_error(logger, "Se perdió la conexión con la Placa");
    placa_conectada = false;
}


/* ===== COMUNICACIONES - PLANIFICADOR ===== */
// Una sola conexión: por acá llegan DISPATCH, respuestas a syscalls e INTERRUPCION.

// Bloquea hasta recibir un Job. false si se desconectó el Planificador.
bool esperar_dispatch(uint32_t* jid, t_contexto* contexto)
{
    while (planificador_conectado) {
        int operacion = recibir_operacion_no_interrupcion();
        if (operacion == -1) return false;

        if (operacion != DISPATCH) {
            descartar_mensaje_planificador(operacion);
            continue;
        }

        if (recibir_dispatch(socket_planificador, jid, contexto) != 0) {
            marcar_planificador_desconectado();
            return false;
        }
        tomar_job(*jid);
        log_debug(logger, "JID: %u - Llega del Planificador con PC %u", *jid, contexto->pc);
        return true;
    }
    return false;
}

// DEVOLUCION_CONTEXTO: el Job deja el Core
void devolver_contexto(uint32_t jid, t_contexto* contexto, t_motivo_devolucion motivo)
{
    if (enviar_devolucion_contexto(socket_planificador, jid, contexto, motivo) != 0) {
        marcar_planificador_desconectado();
    }
    liberar_job();
}

// Envía la syscall y espera OK (datos en *respuesta) o ERROR (el Planificador finaliza el Job)
int solicitar_syscall_no_bloqueante(t_paquete* paquete, t_buffer** respuesta)
{
    *respuesta = NULL;

    int resultado_envio = enviar_paquete(paquete, socket_planificador);
    eliminar_paquete(paquete);
    if (resultado_envio != 0) {
        marcar_planificador_desconectado();
        return -1;
    }

    int operacion;
    while ((operacion = recibir_operacion_no_interrupcion()) != -1) {
        if (operacion == OK || operacion == ERROR) break;
        descartar_mensaje_planificador(operacion);
    }
    if (operacion == -1) return -1;

    t_buffer* payload = recibir_payload(socket_planificador);
    if (payload == NULL) {
        marcar_planificador_desconectado();
        return -1;
    }

    if (operacion == ERROR) {
        buffer_destroy(payload);
        liberar_job();
        return ERROR;
    }

    *respuesta = payload;
    return OK;
}

// El Job deja el Core, no hay respuesta
void enviar_syscall_bloqueante(t_paquete* paquete)
{
    if (enviar_paquete(paquete, socket_planificador) != 0) {
        marcar_planificador_desconectado();
    }
    eliminar_paquete(paquete);
    liberar_job();
}

// Próximo mensaje que no sea INTERRUPCION (las que lleguen se registran)
int recibir_operacion_no_interrupcion(void)
{
    while (planificador_conectado) {
        int operacion = recibir_operacion(socket_planificador);
        if (operacion == -1) {
            marcar_planificador_desconectado();
            return -1;
        }
        if (operacion != INTERRUPCION) return operacion;
        atender_interrupcion();
    }
    return -1;
}

void descartar_mensaje_planificador(int operacion)
{
    t_buffer* payload = recibir_payload(socket_planificador);
    if (payload == NULL) {
        marcar_planificador_desconectado();
        return;
    }
    log_warning(logger, "Se descarta un mensaje inesperado del Planificador (op_code %d)", operacion);
    buffer_destroy(payload);
}

void marcar_planificador_desconectado(void)
{
    if (planificador_conectado) log_error(logger, "Se perdió la conexión con el Planificador");
    planificador_conectado = false;
    hay_job_en_ejecucion = false;
    interrupcion_pendiente = false;
}

void tomar_job(uint32_t jid)
{
    hay_job_en_ejecucion = true;
    jid_en_ejecucion = jid;
    // Las interrupciones anteriores eran de otra ráfaga
    interrupcion_pendiente = false;
}

void liberar_job(void)
{
    hay_job_en_ejecucion = false;
    interrupcion_pendiente = false;
}


/* ===== INTERRUPCIONES ===== */

// Mira el socket sin bloquear ni consumir el mensaje
bool hay_mensaje_sin_leer(void)
{
    op_code operacion;
    ssize_t bytes = recv(socket_planificador, &operacion, sizeof(operacion), MSG_PEEK | MSG_DONTWAIT);

    // 0 = conexión cerrada (lo detecta la próxima lectura); EAGAIN = no llegó nada
    if (bytes >= 0) return true;
    return errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR;
}

// Solo queda pendiente si es para el Job que ejecuta este Core
void atender_interrupcion(void)
{
    uint32_t jid;
    t_motivo_devolucion motivo;
    if (recibir_interrupcion(socket_planificador, &jid, &motivo) != 0) {
        marcar_planificador_desconectado();
        return;
    }

    log_info(logger, "## Interrupción recibida");

    if (hay_job_en_ejecucion && jid == jid_en_ejecucion) {
        interrupcion_pendiente = true;
        motivo_interrupcion = motivo;
        log_debug(logger, "Interrupción para el JID %u (motivo %s): se atiende en Check Interrupt",
                  jid, motivo_devolucion_to_string(motivo));
    } else {
        // Interrupción vieja: el Job ya había dejado el Core
        log_debug(logger, "Se descarta la interrupción del JID %u: no está ejecutando en este Core", jid);
    }
}

// Lee sin bloquear lo que mandó el Planificador (mientras ejecuta solo puede ser una interrupción)
bool hay_interrupcion_pendiente(t_motivo_devolucion* motivo)
{
    while (planificador_conectado && hay_mensaje_sin_leer()) {
        int operacion = recibir_operacion(socket_planificador);
        if (operacion == -1) {
            marcar_planificador_desconectado();
            break;
        }
        if (operacion == INTERRUPCION) atender_interrupcion();
        else descartar_mensaje_planificador(operacion);
    }

    if (!interrupcion_pendiente) return false;
    *motivo = motivo_interrupcion;
    return true;
}


/* ===== CICLO DE INSTRUCCION ===== */

// Ejecuta ciclos hasta que el Job deja el Core
void ejecutar_job(uint32_t jid, t_contexto* contexto)
{
    t_ejecucion ejecucion = {
        .jid            = jid,
        .contexto       = *contexto,
        .pc_actualizado = false
    };

    while (ciclo_de_instruccion(&ejecucion) == EJECUCION_CONTINUA);
}

t_resultado_ejecucion ciclo_de_instruccion(t_ejecucion* ejecucion)
{
    ejecucion->pc_actualizado = false;

    // FETCH
    char* linea = etapa_fetch(ejecucion);
    if (linea == NULL) return devolver_por_error(ejecucion);

    // DECODE
    t_instruccion* instruccion = etapa_decode(linea);
    free(linea);

    // EXECUTE
    t_resultado_ejecucion resultado = etapa_execute(ejecucion, instruccion);
    instruccion_destruir(instruccion);

    if (resultado == EJECUCION_ERROR) return devolver_por_error(ejecucion);
    if (resultado == EJECUCION_FINALIZADA) return EJECUCION_FINALIZADA;

    // PC + 1 (salvo que la instrucción lo haya modificado)
    actualizar_program_counter(ejecucion);

    // CHECK INTERRUPT
    return etapa_check_interrupt(ejecucion);
}

/* FETCH */
char* etapa_fetch(t_ejecucion* ejecucion)
{
    log_info(logger, "## JID: %u - FETCH - Program Counter: %u", ejecucion->jid, ejecucion->contexto.pc);
    return pedir_instruccion_a_placa(ejecucion->jid, ejecucion->contexto.pc);
}

/* DECODE */
// Si el nombre no existe o no coincide la cantidad de parámetros: INST_DESCONOCIDA
t_instruccion* etapa_decode(char* linea)
{
    t_instruccion* instruccion = malloc(sizeof(t_instruccion));

    // Saca espacios y "\r\n"
    char* texto = string_duplicate(linea);
    string_trim(&texto);

    // "SET AX 6" → nombre "SET", parámetros "AX 6"
    char** partes = string_n_split(texto, 2, " ");
    instruccion->nombre = string_duplicate(partes[0] != NULL ? partes[0] : "");
    instruccion->parametros_texto = string_duplicate((partes[0] != NULL && partes[1] != NULL) ? partes[1] : "");
    string_trim(&instruccion->parametros_texto);
    string_array_destroy(partes);
    free(texto);

    instruccion->parametros = string_is_empty(instruccion->parametros_texto)
                              ? string_array_new()
                              : string_split(instruccion->parametros_texto, " ");
    instruccion->cantidad_parametros = string_array_size(instruccion->parametros);

    const t_definicion_instruccion* definicion = buscar_definicion_instruccion(instruccion->nombre);
    if (definicion == NULL || definicion->cantidad_parametros != instruccion->cantidad_parametros) {
        instruccion->codigo              = INST_DESCONOCIDA;
        instruccion->es_syscall          = false;
        instruccion->requiere_traduccion = false;
    } else {
        instruccion->codigo              = definicion->codigo;
        instruccion->es_syscall          = definicion->es_syscall;
        instruccion->requiere_traduccion = definicion->requiere_traduccion;
    }

    return instruccion;
}

/* EXECUTE */
t_resultado_ejecucion etapa_execute(t_ejecucion* ejecucion, t_instruccion* instruccion)
{
    if (instruccion->codigo == INST_DESCONOCIDA) {
        log_error(logger, "JID: %u - Instrucción inválida: %s %s",
                  ejecucion->jid, instruccion->nombre, instruccion->parametros_texto);
        return EJECUCION_ERROR;
    }

    if (instruccion->cantidad_parametros > 0) {
        log_info(logger, "## JID: %u - Ejecutando: %s - %s",
                 ejecucion->jid, instruccion->nombre, instruccion->parametros_texto);
    } else {
        log_info(logger, "## JID: %u - Ejecutando: %s", ejecucion->jid, instruccion->nombre);
    }

    if (instruccion->requiere_traduccion) {
        // Necesita la MMU (checkpoint 3)
        log_error(logger, "JID: %u - %s requiere la MMU, que todavía no está disponible",
                  ejecucion->jid, instruccion->nombre);
        return EJECUCION_ERROR;
    }

    if (instruccion->es_syscall) return ejecutar_syscall(ejecucion, instruccion);
    return ejecutar_instruccion_basica(ejecucion, instruccion);
}

/* PROGRAM COUNTER */
// Suma 1 una sola vez por ciclo, y solo si la instrucción no tocó el PC
void actualizar_program_counter(t_ejecucion* ejecucion)
{
    if (ejecucion->pc_actualizado) return;
    ejecucion->contexto.pc++;
    ejecucion->pc_actualizado = true;
}

/* CHECK INTERRUPT */
t_resultado_ejecucion etapa_check_interrupt(t_ejecucion* ejecucion)
{
    t_motivo_devolucion motivo;
    if (hay_interrupcion_pendiente(&motivo)) {
        log_debug(logger, "JID: %u - Se devuelve el Job por interrupción (%s) con PC %u",
                  ejecucion->jid, motivo_devolucion_to_string(motivo), ejecucion->contexto.pc);
        devolver_contexto(ejecucion->jid, &ejecucion->contexto, motivo);
        return EJECUCION_FINALIZADA;
    }

    if (!planificador_conectado) return EJECUCION_FINALIZADA;
    return EJECUCION_CONTINUA;
}

// Se devuelve sin avanzar el PC: queda en la instrucción que falló
t_resultado_ejecucion devolver_por_error(t_ejecucion* ejecucion)
{
    log_error(logger, "JID: %u - Se devuelve el Job al Planificador por error en el PC %u",
              ejecucion->jid, ejecucion->contexto.pc);
    if (planificador_conectado) {
        devolver_contexto(ejecucion->jid, &ejecucion->contexto, MOTIVO_ERROR);
    }
    return EJECUCION_FINALIZADA;
}


/* ===== DECODE - TABLA DE INSTRUCCIONES ===== */

static const t_definicion_instruccion DEFINICIONES[] = {
    // nombre               código                  params syscall traducción
    { "NOOP",              INST_NOOP,              0,     false,  false },
    { "SET",               INST_SET,               2,     false,  false },
    { "SUM",               INST_SUM,               2,     false,  false },
    { "SUB",               INST_SUB,               2,     false,  false },
    { "JNZ",               INST_JNZ,               2,     false,  false },
    { "FORWARD",           INST_FORWARD,           4,     false,  true  },
    { "BACKWARD",          INST_BACKWARD,          4,     false,  true  },
    { "UPDATE",            INST_UPDATE,            3,     false,  true  },
    { "INIT_JOB",          INST_INIT_JOB,          1,     true,   false },
    { "ALLOC",             INST_ALLOC,             2,     true,   false },
    { "FREE",              INST_FREE,              1,     true,   false },
    { "LOAD_BATCH",        INST_LOAD_BATCH,        3,     true,   true  },
    { "LABEL",             INST_LABEL,             2,     true,   true  },
    { "REPORT",            INST_REPORT,            2,     true,   true  },
    { "SAVE_CHECKPOINT",   INST_SAVE_CHECKPOINT,   3,     true,   true  },
    { "LOAD_CHECKPOINT",   INST_LOAD_CHECKPOINT,   3,     true,   true  },
    { "DELETE_CHECKPOINT", INST_DELETE_CHECKPOINT, 1,     true,   false },
    { "EXIT",              INST_EXIT,              0,     true,   false },
};

#define CANTIDAD_DEFINICIONES (sizeof(DEFINICIONES) / sizeof(DEFINICIONES[0]))

const t_definicion_instruccion* buscar_definicion_instruccion(char* nombre)
{
    for (size_t i = 0; i < CANTIDAD_DEFINICIONES; i++) {
        if (strcmp(DEFINICIONES[i].nombre, nombre) == 0) return &DEFINICIONES[i];
    }
    return NULL;
}

void instruccion_destruir(t_instruccion* instruccion)
{
    if (instruccion == NULL) return;
    free(instruccion->nombre);
    free(instruccion->parametros_texto);
    string_array_destroy(instruccion->parametros);
    free(instruccion);
}


/* ===== INSTRUCCIONES BASICAS ===== */

t_resultado_ejecucion ejecutar_instruccion_basica(t_ejecucion* ejecucion, t_instruccion* instruccion)
{
    char** parametros = instruccion->parametros;

    switch (instruccion->codigo) {
        case INST_NOOP:
            return EJECUCION_CONTINUA;

        case INST_SET:
        case INST_SUM:
        case INST_SUB: {
            // Primero el valor, por si el destino es el mismo registro (SUM AX AX)
            uint32_t valor = operando_valor(&ejecucion->contexto, parametros[1]);
            uint32_t* destino = registro_destino(ejecucion, parametros[0]);
            if (destino == NULL) return EJECUCION_ERROR;

            // uint32_t: SUB por debajo de 0 da la vuelta
            if (instruccion->codigo == INST_SET)      *destino = valor;
            else if (instruccion->codigo == INST_SUM) *destino += valor;
            else                                      *destino -= valor;
            return EJECUCION_CONTINUA;
        }

        case INST_JNZ: {
            uint32_t* registro = registro_parametro(ejecucion, parametros[0]);
            if (registro == NULL) return EJECUCION_ERROR;

            if (*registro != 0) {
                ejecucion->contexto.pc = operando_valor(&ejecucion->contexto, parametros[1]);
                ejecucion->pc_actualizado = true;
            }
            return EJECUCION_CONTINUA;
        }

        default:
            log_error(logger, "JID: %u - %s no es una instrucción básica", ejecucion->jid, instruccion->nombre);
            return EJECUCION_ERROR;
    }
}

// Si el destino es el PC, al final del ciclo no se le suma 1
uint32_t* registro_destino(t_ejecucion* ejecucion, char* nombre)
{
    uint32_t* registro = registro_parametro(ejecucion, nombre);
    if (registro == &ejecucion->contexto.pc) {
        ejecucion->pc_actualizado = true;
    }
    return registro;
}


/* ===== SYSCALLS ===== */
// No bloqueantes (INIT_JOB, ALLOC, FREE): esperan respuesta y el Job sigue.
// Bloqueantes (DELETE_CHECKPOINT, EXIT): devuelven el contexto y el Job deja el Core.

t_resultado_ejecucion ejecutar_syscall(t_ejecucion* ejecucion, t_instruccion* instruccion)
{
    char** parametros = instruccion->parametros;

    switch (instruccion->codigo) {
        case INST_INIT_JOB:          return syscall_init_job(ejecucion, parametros);
        case INST_ALLOC:             return syscall_alloc(ejecucion, parametros);
        case INST_FREE:              return syscall_free(ejecucion, parametros);
        case INST_DELETE_CHECKPOINT: return syscall_delete_checkpoint(ejecucion, parametros);
        case INST_EXIT:              return syscall_exit(ejecucion);
        default:
            // Las de memoria necesitan la MMU (checkpoint 3)
            log_error(logger, "JID: %u - La syscall %s todavía no está soportada", ejecucion->jid, instruccion->nombre);
            return EJECUCION_ERROR;
    }
}

// [JID][parámetros...]
t_paquete* crear_paquete_syscall(op_code syscall, t_ejecucion* ejecucion)
{
    t_paquete* paquete = crear_paquete(syscall);
    agregar_uint32_a_paquete(paquete, ejecucion->jid);
    return paquete;
}

// [JID][contexto][parámetros...]. Antes avanza el PC para que el Job siga en la próxima instrucción.
t_paquete* crear_paquete_syscall_bloqueante(op_code syscall, t_ejecucion* ejecucion)
{
    actualizar_program_counter(ejecucion);

    t_paquete* paquete = crear_paquete(syscall);
    agregar_uint32_a_paquete(paquete, ejecucion->jid);
    agregar_contexto_a_paquete(paquete, &ejecucion->contexto);
    return paquete;
}

t_resultado_ejecucion solicitar_syscall(t_ejecucion* ejecucion, t_paquete* paquete, t_buffer** respuesta)
{
    int resultado = solicitar_syscall_no_bloqueante(paquete, respuesta);

    if (resultado == OK) return EJECUCION_CONTINUA;

    if (resultado == ERROR) {
        log_warning(logger, "JID: %u - El Planificador no pudo resolver la syscall y finaliza el Job", ejecucion->jid);
    }
    return EJECUCION_FINALIZADA;
}

/* INIT_JOB (Archivo) */
t_resultado_ejecucion syscall_init_job(t_ejecucion* ejecucion, char** parametros)
{
    t_paquete* paquete = crear_paquete_syscall(SYSCALL_INIT_JOB, ejecucion);
    agregar_string_a_paquete(paquete, parametros[0]);

    t_buffer* respuesta;
    t_resultado_ejecucion resultado = solicitar_syscall(ejecucion, paquete, &respuesta);
    buffer_destroy(respuesta);
    return resultado;
}

/* ALLOC (Registro, Tamaño) */
t_resultado_ejecucion syscall_alloc(t_ejecucion* ejecucion, char** parametros)
{
    uint32_t* registro_direccion = registro_parametro(ejecucion, parametros[0]);
    if (registro_direccion == NULL) return EJECUCION_ERROR;
    uint32_t tamanio = operando_valor(&ejecucion->contexto, parametros[1]);

    t_paquete* paquete = crear_paquete_syscall(SYSCALL_ALLOC, ejecucion);
    agregar_uint32_a_paquete(paquete, tamanio);

    t_buffer* respuesta;
    t_resultado_ejecucion resultado = solicitar_syscall(ejecucion, paquete, &respuesta);
    if (resultado != EJECUCION_CONTINUA) return resultado;

    if (respuesta->size < sizeof(uint32_t)) {
        log_error(logger, "JID: %u - La respuesta de ALLOC no trae la dirección lógica", ejecucion->jid);
        buffer_destroy(respuesta);
        return EJECUCION_ERROR;
    }

    // Guarda en el registro la dirección lógica recibida
    *registro_direccion = buffer_read_uint32(respuesta);
    if (registro_direccion == &ejecucion->contexto.pc) ejecucion->pc_actualizado = true;
    buffer_destroy(respuesta);
    return EJECUCION_CONTINUA;
}

/* FREE (Registro) */
t_resultado_ejecucion syscall_free(t_ejecucion* ejecucion, char** parametros)
{
    uint32_t* registro_direccion = registro_parametro(ejecucion, parametros[0]);
    if (registro_direccion == NULL) return EJECUCION_ERROR;

    t_paquete* paquete = crear_paquete_syscall(SYSCALL_FREE, ejecucion);
    agregar_uint32_a_paquete(paquete, *registro_direccion);

    t_buffer* respuesta;
    t_resultado_ejecucion resultado = solicitar_syscall(ejecucion, paquete, &respuesta);
    buffer_destroy(respuesta);
    return resultado;
}

/* DELETE_CHECKPOINT (Nombre) */
t_resultado_ejecucion syscall_delete_checkpoint(t_ejecucion* ejecucion, char** parametros)
{
    t_paquete* paquete = crear_paquete_syscall_bloqueante(SYSCALL_DELETE_CHECKPOINT, ejecucion);
    agregar_string_a_paquete(paquete, parametros[0]);
    enviar_syscall_bloqueante(paquete);
    return EJECUCION_FINALIZADA;
}

/* EXIT */
t_resultado_ejecucion syscall_exit(t_ejecucion* ejecucion)
{
    t_paquete* paquete = crear_paquete_syscall_bloqueante(SYSCALL_EXIT, ejecucion);
    enviar_syscall_bloqueante(paquete);
    return EJECUCION_FINALIZADA;
}


/* ===== REGISTROS ===== */

// NULL si no existe un registro con ese nombre
uint32_t* registro_obtener(t_contexto* contexto, char* nombre)
{
    if (strcmp(nombre, "PC") == 0) return &contexto->pc;
    if (strcmp(nombre, "P0") == 0) return &contexto->p0;
    if (strcmp(nombre, "P1") == 0) return &contexto->p1;
    if (strcmp(nombre, "P2") == 0) return &contexto->p2;
    if (strcmp(nombre, "P3") == 0) return &contexto->p3;
    if (strcmp(nombre, "P4") == 0) return &contexto->p4;
    if (strcmp(nombre, "P5") == 0) return &contexto->p5;
    if (strcmp(nombre, "AX") == 0) return &contexto->ax;
    if (strcmp(nombre, "BX") == 0) return &contexto->bx;
    if (strcmp(nombre, "CX") == 0) return &contexto->cx;
    if (strcmp(nombre, "DX") == 0) return &contexto->dx;
    if (strcmp(nombre, "E1") == 0) return &contexto->e1;
    if (strcmp(nombre, "E2") == 0) return &contexto->e2;
    if (strcmp(nombre, "E3") == 0) return &contexto->e3;
    return NULL;
}

// Como registro_obtener(), pero loguea si no existe
uint32_t* registro_parametro(t_ejecucion* ejecucion, char* nombre)
{
    uint32_t* registro = registro_obtener(&ejecucion->contexto, nombre);
    if (registro == NULL) log_error(logger, "JID: %u - Registro inválido: %s", ejecucion->jid, nombre);
    return registro;
}

// Un número o el contenido de otro registro
uint32_t operando_valor(t_contexto* contexto, char* operando)
{
    uint32_t* registro = registro_obtener(contexto, operando);
    if (registro != NULL) return *registro;

    return (uint32_t) strtoul(operando, NULL, 10);
}


/* ===== TERMINAR PROGRAMA ===== */

void terminar_programa_core(void)
{
    if (socket_planificador >= 0) cerrar_conexion(socket_planificador);
    if (socket_placa >= 0) cerrar_conexion(socket_placa);
    socket_planificador = -1;
    socket_placa = -1;
    planificador_conectado = false;
    placa_conectada = false;

    if (config_core != NULL) config_destroy(config_core);
    if (logger != NULL) log_destroy(logger);
}
