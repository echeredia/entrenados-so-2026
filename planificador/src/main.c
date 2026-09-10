#include <utils/utils.h>

static int socket_placa;
static int socket_storage;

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

    int operacion;
    while ((operacion = recibir_operacion(socket_cliente)) != -1) {
        if (operacion == MENSAJE) {
            int size;
            void* stream = recibir_buffer(&size, socket_cliente);
            t_buffer* buffer = buffer_wrap(stream, (uint32_t) size);
            char* mensaje = buffer_read_string(buffer);

            log_info(logger, "Paquete de prueba recibido del Core %s: %s",
                     identificador ? identificador : "?", mensaje);

            free(mensaje);
            buffer_destroy(buffer);

            t_paquete* respuesta = crear_paquete(MENSAJE);
            agregar_string_a_paquete(respuesta, "OK - paquete recibido por Planificador");
            enviar_paquete(respuesta, socket_cliente);
            eliminar_paquete(respuesta);
        }
    }

    log_info(logger, "Se desconectó el Core %s", identificador ? identificador : "?");
    free(identificador);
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

    log_info(logger, "Job Inicial: %s", argv[2]);

    // Al iniciar, el Planificador se conecta con la Placa y con el Storage.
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

    // Una vez conectado a Placa y Storage, crea el servidor multihilo para los Cores.
    int socket_servidor = iniciar_servidor(puerto_escucha);
    if (socket_servidor < 0) {
        log_error(logger, "No se pudo iniciar el servidor para los Cores en el puerto %s", puerto_escucha);
        config_destroy(config);
        return 1;
    }

    log_info(logger, "Servidor de Planificador listo - escuchando Cores en el puerto %s", puerto_escucha);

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
