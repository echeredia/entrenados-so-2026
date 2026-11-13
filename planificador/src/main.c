#include "scheduler.h"
#include "memoria.h"
#include "servicios.h"
#include "checkpoints.h"

#define REINTENTOS_CONEXION       10
#define SEGUNDOS_ENTRE_REINTENTOS 1

static char* CLAVES_CONFIG[] = {
    "PUERTO_ESCUCHA", "IP_PLACA", "PUERTO_PLACA", "IP_STORAGE", "PUERTO_STORAGE", "LOG_LEVEL",
    "ALGORITMO_PLANIFICACION", "RR_QUANTUM", "ESTIMACION_INICIAL", "HRRN_ALFA", "GRADO_MULTIPROGRAMACION",
    "PATH_DATOS", "RETARDO_LOADER", "PATH_REPORTES", NULL
};

static char* ALGORITMOS[] = { [ALGORITMO_FIFO] = "FIFO", [ALGORITMO_RR] = "RR", [ALGORITMO_HRRN] = "HRRN" };

/* ===== RESPUESTAS AL CORE ===== */

static void responder(int socket_core, op_code resultado)
{
    scheduler_responder_core(socket_core, crear_paquete(resultado));
}

/* ===== PAQUETE DE PRUEBA (CHECKPOINT 1) ===== */

static void atender_mensaje(int socket_core, t_buffer* payload)
{
    char* mensaje = buffer_read_string(payload);
    log_info(logger, "Paquete de prueba recibido: %s", mensaje);
    free(mensaje);

    t_paquete* respuesta = crear_paquete(MENSAJE);
    agregar_string_a_paquete(respuesta, "OK - paquete recibido por Planificador");
    scheduler_responder_core(socket_core, respuesta);
}

/* ===== SYSCALLS QUE NO BLOQUEAN ===== */

static void atender_init_job(int socket_core, t_buffer* payload)
{
    uint32_t jid = buffer_read_uint32(payload);
    char* archivo = buffer_read_string(payload);
    scheduler_registrar_syscall(jid, "INIT_JOB");

    scheduler_crear_job(archivo);
    free(archivo);
    responder(socket_core, OK);
}

static void atender_alloc(int socket_core, t_buffer* payload)
{
    uint32_t jid = buffer_read_uint32(payload);
    uint32_t tamanio = buffer_read_uint32(payload);
    scheduler_registrar_syscall(jid, "ALLOC");

    uint32_t direccion;
    if (!memoria_asignar(jid, tamanio, &direccion)) {
        responder(socket_core, ERROR);
        scheduler_finalizar(socket_core, jid, NULL, "OUT_OF_MEMORY");
        return;
    }
    scheduler_registrar_asignacion(jid, direccion, tamanio);

    t_paquete* respuesta = crear_paquete(OK);
    agregar_uint32_a_paquete(respuesta, direccion);
    scheduler_responder_core(socket_core, respuesta);
}

static void atender_free(int socket_core, t_buffer* payload)
{
    uint32_t jid = buffer_read_uint32(payload);
    uint32_t direccion = buffer_read_uint32(payload);
    scheduler_registrar_syscall(jid, "FREE");

    if (!memoria_liberar(jid, direccion)) {
        responder(socket_core, ERROR);
        scheduler_finalizar(socket_core, jid, NULL, "ERROR");
        return;
    }
    scheduler_registrar_liberacion(jid, direccion);
    responder(socket_core, OK);
}

/* ===== EL JOB DEJA EL CORE ===== */

static uint32_t leer_devolucion(t_buffer* payload, t_contexto* contexto)
{
    uint32_t jid = buffer_read_uint32(payload);
    buffer_read_contexto(payload, contexto);
    return jid;
}

static void atender_devolucion_contexto(int socket_core, t_buffer* payload)
{
    t_contexto contexto;
    uint32_t jid = leer_devolucion(payload, &contexto);
    t_motivo_devolucion motivo = buffer_read_uint32(payload);

    if (motivo == MOTIVO_FIN_DE_QUANTUM) scheduler_desalojar(socket_core, jid, &contexto);
    else scheduler_finalizar(socket_core, jid, &contexto, "ERROR");
}

static void atender_page_fault(int socket_core, t_buffer* payload)
{
    t_contexto contexto;
    uint32_t jid = leer_devolucion(payload, &contexto);
    scheduler_page_fault(socket_core, jid, &contexto, buffer_read_uint32(payload));
}

static t_job* bloquear_por_syscall(int socket_core, t_buffer* payload, char* syscall)
{
    t_contexto contexto;
    uint32_t jid = leer_devolucion(payload, &contexto);
    scheduler_registrar_syscall(jid, syscall);
    return scheduler_bloquear(socket_core, jid, &contexto);
}

static void atender_servicio(int socket_core, t_buffer* payload, char* syscall, t_tipo_servicio servicio)
{
    t_job* job = bloquear_por_syscall(socket_core, payload, syscall);
    if (job != NULL) servicios_solicitar(servicio, job, payload);
}

static void atender_checkpoint(int socket_core, t_buffer* payload, char* syscall, storage_op_code operacion)
{
    t_job* job = bloquear_por_syscall(socket_core, payload, syscall);
    if (job != NULL) checkpoints_solicitar(operacion, job, payload);
}

static void atender_exit(int socket_core, t_buffer* payload)
{
    t_contexto contexto;
    uint32_t jid = leer_devolucion(payload, &contexto);
    scheduler_registrar_syscall(jid, "EXIT");
    scheduler_finalizar(socket_core, jid, &contexto, "EXIT");
}

/* ===== ATENCIÓN DE CORES ===== */

static void atender_operacion(int socket_core, int operacion, t_buffer* payload)
{
    switch (operacion) {
        case MENSAJE:                   atender_mensaje(socket_core, payload); break;
        case SYSCALL_INIT_JOB:          atender_init_job(socket_core, payload); break;
        case SYSCALL_ALLOC:             atender_alloc(socket_core, payload); break;
        case SYSCALL_FREE:              atender_free(socket_core, payload); break;
        case DEVOLUCION_CONTEXTO:       atender_devolucion_contexto(socket_core, payload); break;
        case PAGE_FAULT:                atender_page_fault(socket_core, payload); break;
        case SYSCALL_LOAD_BATCH:        atender_servicio(socket_core, payload, "LOAD_BATCH", SERVICIO_LOADER); break;
        case SYSCALL_LABEL:             atender_servicio(socket_core, payload, "LABEL", SERVICIO_LABELER); break;
        case SYSCALL_REPORT:            atender_servicio(socket_core, payload, "REPORT", SERVICIO_LOGGER); break;
        case SYSCALL_SAVE_CHECKPOINT:   atender_checkpoint(socket_core, payload, "SAVE_CHECKPOINT", STORAGE_OP_GUARDAR_CHECKPOINT); break;
        case SYSCALL_LOAD_CHECKPOINT:   atender_checkpoint(socket_core, payload, "LOAD_CHECKPOINT", STORAGE_OP_CARGAR_CHECKPOINT); break;
        case SYSCALL_DELETE_CHECKPOINT: atender_checkpoint(socket_core, payload, "DELETE_CHECKPOINT", STORAGE_OP_ELIMINAR_CHECKPOINT); break;
        case SYSCALL_EXIT:              atender_exit(socket_core, payload); break;
        default: log_warning(logger, "Operación desconocida recibida de un Core: %d", operacion);
    }
}

static void* atender_core(void* arg)
{
    int socket_core = *(int*) arg;
    free(arg);

    t_modulo modulo;
    char* identificador = NULL;
    if (recibir_handshake(socket_core, &modulo, &identificador) != 0) {
        log_warning(logger, "Handshake inválido - se cierra la conexión");
        cerrar_conexion(socket_core);
        return NULL;
    }
    log_info(logger, "## Módulo: %s", modulo_to_string(modulo));
    free(identificador);

    scheduler_core_conectado(socket_core);

    int operacion;
    t_buffer* payload;
    while ((operacion = recibir_operacion(socket_core)) != -1 && (payload = recibir_payload(socket_core)) != NULL) {
        atender_operacion(socket_core, operacion, payload);
        buffer_destroy(payload);
    }

    scheduler_core_desconectado(socket_core);
    log_info(logger, "Se desconectó un Core");
    cerrar_conexion(socket_core);
    return NULL;
}

/* ===== CONFIGURACIÓN Y CONEXIONES ===== */

static bool config_es_valida(t_config* config, char* path_config)
{
    for (int i = 0; CLAVES_CONFIG[i] != NULL; i++) {
        if (!config_has_property(config, CLAVES_CONFIG[i])) {
            fprintf(stderr, "Falta la clave %s en el archivo de configuración %s\n", CLAVES_CONFIG[i], path_config);
            return false;
        }
    }
    return true;
}

static t_log_level leer_nivel_de_log(char* nivel)
{
    int nivel_leido = log_level_from_string(nivel);
    return nivel_leido == -1 ? LOG_LEVEL_INFO : (t_log_level) nivel_leido;
}

static t_algoritmo_corto_plazo leer_algoritmo(char* nombre)
{
    for (t_algoritmo_corto_plazo algoritmo = ALGORITMO_FIFO; algoritmo <= ALGORITMO_HRRN; algoritmo++) {
        if (strcmp(nombre, ALGORITMOS[algoritmo]) == 0) return algoritmo;
    }
    log_warning(logger, "Algoritmo de planificación desconocido: %s - se usa FIFO", nombre);
    return ALGORITMO_FIFO;
}

static int conectar_modulo(t_config* config, char* clave_ip, char* clave_puerto, char* modulo)
{
    int socket = conectar_con_reintentos(config_get_string_value(config, clave_ip),
                                         config_get_string_value(config, clave_puerto),
                                         modulo, REINTENTOS_CONEXION, SEGUNDOS_ENTRE_REINTENTOS);
    if (socket < 0 || enviar_handshake(socket, MODULO_PLANIFICADOR, "planificador") != 0) {
        log_error(logger, "No se pudo conectar con %s", modulo);
        return -1;
    }
    log_info(logger, "## Conectado a %s exitosamente", modulo);
    return socket;
}

/* ===== MAIN ===== */

int main(int argc, char* argv[])
{
    if (argc < 3) {
        fprintf(stderr, "Uso: %s [Archivo Config] [Path Job Inicial]\n", argv[0]);
        return EXIT_FAILURE;
    }

    t_config* config = config_create(argv[1]);
    if (config == NULL || !config_es_valida(config, argv[1])) {
        fprintf(stderr, "No se pudo cargar el archivo de configuración: %s\n", argv[1]);
        return EXIT_FAILURE;
    }

    logger = log_create("planificador.log", "PLANIFICADOR", true,
                        leer_nivel_de_log(config_get_string_value(config, "LOG_LEVEL")));
    signal(SIGPIPE, SIG_IGN);

    t_algoritmo_corto_plazo algoritmo = leer_algoritmo(config_get_string_value(config, "ALGORITMO_PLANIFICACION"));
    log_info(logger, "Algoritmo de planificación: %s", ALGORITMOS[algoritmo]);
    scheduler_init(algoritmo, config_get_int_value(config, "RR_QUANTUM"),
                   config_get_int_value(config, "GRADO_MULTIPROGRAMACION"),
                   config_get_double_value(config, "ESTIMACION_INICIAL"),
                   config_get_double_value(config, "HRRN_ALFA"));

    int socket_placa = conectar_modulo(config, "IP_PLACA", "PUERTO_PLACA", "Placa");
    if (socket_placa < 0) return EXIT_FAILURE;
    int socket_storage = conectar_modulo(config, "IP_STORAGE", "PUERTO_STORAGE", "Storage");
    if (socket_storage < 0) return EXIT_FAILURE;

    memoria_iniciar(socket_placa);
    checkpoints_iniciar(socket_storage);
    if (!servicios_iniciar(config_get_string_value(config, "PATH_DATOS"),
                           config_get_int_value(config, "RETARDO_LOADER"),
                           config_get_string_value(config, "PATH_REPORTES"))) {
        log_error(logger, "No se pudo crear el archivo de reportes (PATH_REPORTES debe terminar en .log)");
        return EXIT_FAILURE;
    }

    int socket_servidor = iniciar_servidor(config_get_string_value(config, "PUERTO_ESCUCHA"));
    if (socket_servidor < 0) {
        log_error(logger, "No se pudo iniciar el servidor para los Cores");
        return EXIT_FAILURE;
    }
    log_info(logger, "Servidor de Planificador listo - escuchando Cores en el puerto %s",
             config_get_string_value(config, "PUERTO_ESCUCHA"));

    scheduler_crear_job(argv[2]);

    while (1) {
        int socket_cliente = esperar_cliente(socket_servidor);
        if (socket_cliente < 0) continue;

        int* arg = malloc(sizeof(int));
        *arg = socket_cliente;

        pthread_t hilo_core;
        pthread_create(&hilo_core, NULL, atender_core, arg);
        pthread_detach(hilo_core);
    }

    cerrar_servidor(socket_servidor);
    config_destroy(config);
    log_destroy(logger);
    return EXIT_SUCCESS;
}
