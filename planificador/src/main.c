#include <utils/utilsCore.h>
#include "scheduler.h"

static int socket_placa;
static int socket_storage;

static int registrar_job_en_placa(uint32_t jid, char* nombre_archivo)
{
    t_paquete* paquete = crear_paquete((op_code) PLACA_OP_CREAR_JOB);
    agregar_uint32_a_paquete(paquete, jid);
    agregar_string_a_paquete(paquete, nombre_archivo);
    enviar_paquete(paquete, socket_placa);
    eliminar_paquete(paquete);

    return (recibir_operacion(socket_placa) == OK) ? 0 : -1;
}

static void atender_syscall_init_job(int socket_cliente, t_buffer* buffer)
{
    uint32_t jid_solicitante = buffer_read_uint32(buffer);
    char* nombre_archivo = buffer_read_string(buffer);

    log_info(logger, "## (%u) - Solicitó syscall: INIT_JOB", jid_solicitante);
    scheduler_registrar_syscall(jid_solicitante);

    t_job* nuevo = scheduler_crear_job(nombre_archivo);
    int rc = registrar_job_en_placa(nuevo->jid, nombre_archivo);

    if (rc == 0) {
        scheduler_admitir_job(nuevo);
    } else {
        log_error(logger, "## (%u) - La Placa rechazó la creación del Job", nuevo->jid);
    }

    free(nombre_archivo);

    t_paquete* respuesta = crear_paquete(rc == 0 ? OK : ERROR);
    enviar_paquete(respuesta, socket_cliente);
    eliminar_paquete(respuesta);
}

static void atender_syscall_exit(int socket_cliente)
{
    t_buffer* buffer = recibir_payload(socket_cliente);
    if (buffer == NULL) return;

    uint32_t jid = buffer_read_uint32(buffer);
    t_contexto contexto;
    buffer_read_contexto(buffer, &contexto);
    buffer_destroy(buffer);

    scheduler_job_exit(jid, contexto);
}

static void atender_devolucion_contexto(int socket_cliente)
{
    uint32_t jid;
    t_contexto contexto;
    t_motivo_devolucion motivo;

    if (recibir_devolucion_contexto(socket_cliente, &jid, &contexto, &motivo) != 0) return;

    scheduler_core_interrumpido(jid, contexto, motivo);
}

static void* atender_core(void* arg)
{
    int socket_cliente = *(int*) arg;
    free(arg);

    t_modulo modulo;
    char* identificador = NULL;

    if (recibir_handshake(socket_cliente, &modulo, &identificador) != 0) {
        log_warning(logger, "Handshake inválido - se cierra la conexión");
        cerrar_conexion(socket_cliente);
        return NULL;
    }

    log_info(logger, "## Módulo: %s", modulo_to_string(modulo));
    free(identificador);

    scheduler_core_conectado(socket_cliente);

    int operacion;
    while ((operacion = recibir_operacion(socket_cliente)) != -1) {
        int size;
        void* stream;
        t_buffer* buffer;

        switch (operacion) {
            case DEVOLUCION_CONTEXTO:
                atender_devolucion_contexto(socket_cliente);
                break;

            case SYSCALL_EXIT:
                atender_syscall_exit(socket_cliente);
                break;

            case SYSCALL_INIT_JOB:
                stream = recibir_buffer(&size, socket_cliente);
                buffer = buffer_wrap(stream, (uint32_t) size);
                atender_syscall_init_job(socket_cliente, buffer);
                buffer_destroy(buffer);
                break;

            case MENSAJE: {
                stream = recibir_buffer(&size, socket_cliente);
                buffer = buffer_wrap(stream, (uint32_t) size);
                char* mensaje = buffer_read_string(buffer);
                log_info(logger, "Paquete de prueba recibido: %s", mensaje);
                free(mensaje);
                buffer_destroy(buffer);

                t_paquete* respuesta = crear_paquete(MENSAJE);
                agregar_string_a_paquete(respuesta, "OK - paquete recibido por Planificador");
                enviar_paquete(respuesta, socket_cliente);
                eliminar_paquete(respuesta);
                break;
            }

            default:
                log_warning(logger, "Operación desconocida recibida de un Core: %d", operacion);
                break;
        }
    }

    scheduler_core_desconectado(socket_cliente);
    log_info(logger, "Se desconectó un Core");
    cerrar_conexion(socket_cliente);
    return NULL;
}

int main(int argc, char* argv[])
{
    if (argc < 3) {
        fprintf(stderr, "Uso: %s [Archivo Config] [Path Job Inicial]\n", argv[0]);
        return 1;
    }

    logger = log_create("planificador.log", "PLANIFICADOR", true, LOG_LEVEL_INFO);

    t_config* config = config_create(argv[1]);
    if (config == NULL) {
        log_error(logger, "No se pudo abrir el archivo de configuración: %s", argv[1]);
        return 1;
    }

    char* puerto_escucha = config_get_string_value(config, "PUERTO_ESCUCHA");
    char* ip_placa       = config_get_string_value(config, "IP_PLACA");
    char* puerto_placa   = config_get_string_value(config, "PUERTO_PLACA");
    char* ip_storage     = config_get_string_value(config, "IP_STORAGE");
    char* puerto_storage = config_get_string_value(config, "PUERTO_STORAGE");

    char* algoritmo_str = config_get_string_value(config, "ALGORITMO_PLANIFICACION");
    if (strcmp(algoritmo_str, "HRRN") == 0) {
        log_warning(logger, "ALGORITMO_PLANIFICACION=HRRN todavía no está implementado "
                             "(esta entrega sólo cubre FIFO y RR) - se usa FIFO");
    }
    t_algoritmo_corto_plazo algoritmo = (strcmp(algoritmo_str, "RR") == 0) ? ALGORITMO_RR : ALGORITMO_FIFO;
    int quantum = config_has_property(config, "RR_QUANTUM") ? config_get_int_value(config, "RR_QUANTUM") : 1000;
    int grado_multiprogramacion = config_has_property(config, "GRADO_MULTIPROGRAMACION")
                                   ? config_get_int_value(config, "GRADO_MULTIPROGRAMACION") : 1;

    log_info(logger, "Algoritmo de planificación: %s", algoritmo == ALGORITMO_RR ? "RR" : "FIFO");

    scheduler_init(algoritmo, quantum, grado_multiprogramacion);

    socket_placa = conectar_con_reintentos(ip_placa, puerto_placa, "Placa", 10, 1);
    if (socket_placa < 0) {
        log_error(logger, "No se pudo conectar con la Placa");
        config_destroy(config);
        return 1;
    }
    if (enviar_handshake(socket_placa, MODULO_PLANIFICADOR, "planificador") != 0) {
        log_error(logger, "Handshake con la Placa fue rechazado");
        config_destroy(config);
        return 1;
    }
    log_info(logger, "## Conectado a Placa exitosamente");

    socket_storage = conectar_con_reintentos(ip_storage, puerto_storage, "Storage", 10, 1);
    if (socket_storage < 0) {
        log_error(logger, "No se pudo conectar con el Storage");
        config_destroy(config);
        return 1;
    }
    if (enviar_handshake(socket_storage, MODULO_PLANIFICADOR, "planificador") != 0) {
        log_error(logger, "Handshake con el Storage fue rechazado");
        config_destroy(config);
        return 1;
    }
    log_info(logger, "## Conectado a Storage exitosamente");

    int socket_servidor = iniciar_servidor(puerto_escucha);
    if (socket_servidor < 0) {
        log_error(logger, "No se pudo iniciar el servidor para los Cores en el puerto %s", puerto_escucha);
        config_destroy(config);
        return 1;
    }

    log_info(logger, "Servidor de Planificador listo - escuchando Cores en el puerto %s", puerto_escucha);

    t_job* job_inicial = scheduler_crear_job_inicial(argv[2]);
    if (registrar_job_en_placa(job_inicial->jid, argv[2]) != 0) {
        log_error(logger, "La Placa rechazó la creación del Job Inicial");
        config_destroy(config);
        return 1;
    }
    scheduler_admitir_job(job_inicial);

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
    return 0;
}
