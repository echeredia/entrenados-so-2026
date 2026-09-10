#include <utils/utils.h>

static int probar_conexion(int socket_destino, char* nombre_destino, char* identificador_core)
{
    t_paquete* paquete = crear_paquete(MENSAJE);
    char mensaje[128];
    snprintf(mensaje, sizeof(mensaje), "Hola desde el Core %s!", identificador_core);
    agregar_string_a_paquete(paquete, mensaje);

    if (enviar_paquete(paquete, socket_destino) < 0) {
        log_error(logger, "No se pudo enviar el paquete de prueba a %s", nombre_destino);
        eliminar_paquete(paquete);
        return -1;
    }
    eliminar_paquete(paquete);

    int operacion = recibir_operacion(socket_destino);
    if (operacion != MENSAJE) {
        log_error(logger, "No se recibió la respuesta esperada de %s", nombre_destino);
        return -1;
    }

    int size;
    void* stream = recibir_buffer(&size, socket_destino);
    t_buffer* buffer = buffer_wrap(stream, (uint32_t) size);
    char* respuesta = buffer_read_string(buffer);

    log_info(logger, "Respuesta de %s al paquete de prueba: %s", nombre_destino, respuesta);

    free(respuesta);
    buffer_destroy(buffer);
    return 0;
}

int main(int argc, char* argv[])
{
    if (argc < 3) {
        fprintf(stderr, "Uso: %s [Archivo Config] [Identificador]\n", argv[0]);
        return 1;
    }

    char* identificador = argv[2];
    char nombre_log[64];
    snprintf(nombre_log, sizeof(nombre_log), "core_%s.log", identificador);

    logger = log_create(nombre_log, "CORE", true, LOG_LEVEL_INFO);

    t_config* config = config_create(argv[1]);
    if (config == NULL) {
        log_error(logger, "No se pudo abrir el archivo de configuración: %s", argv[1]);
        return 1;
    }

    char* ip_planificador     = config_get_string_value(config, "IP_PLANIFICADOR");
    char* puerto_planificador = config_get_string_value(config, "PUERTO_PLANIFICADOR");
    char* ip_placa            = config_get_string_value(config, "IP_PLACA");
    char* puerto_placa        = config_get_string_value(config, "PUERTO_PLACA");

    int socket_planificador = conectar_con_reintentos(ip_planificador, puerto_planificador, "Planificador", 10, 1);
    if (socket_planificador < 0) {
        log_error(logger, "No se pudo conectar con el Planificador");
        config_destroy(config);
        return 1;
    }
    if (enviar_handshake(socket_planificador, MODULO_CORE, identificador) != 0) {
        log_error(logger, "Handshake con el Planificador fue rechazado");
        config_destroy(config);
        return 1;
    }
    log_info(logger, "## Conectado a Planificador exitosamente");

    int socket_placa = conectar_con_reintentos(ip_placa, puerto_placa, "Placa", 10, 1);
    if (socket_placa < 0) {
        log_error(logger, "No se pudo conectar con la Placa");
        config_destroy(config);
        return 1;
    }
    if (enviar_handshake(socket_placa, MODULO_CORE, identificador) != 0) {
        log_error(logger, "Handshake con la Placa fue rechazado");
        config_destroy(config);
        return 1;
    }
    log_info(logger, "## Conectado a Placa exitosamente");

    // Checkpoint 1: enviar/recibir un paquete de mensajes serializado como prueba.
    int ok_planificador = probar_conexion(socket_planificador, "Planificador", identificador) == 0;
    int ok_placa        = probar_conexion(socket_placa, "Placa", identificador) == 0;

    if (ok_planificador && ok_placa) {
        log_info(logger, "Checkpoint 1: conexiones, handshakes y paquete de prueba OK");
    } else {
        log_error(logger, "Checkpoint 1: fallo en el intercambio de paquete de prueba");
    }

    cerrar_conexion(socket_planificador);
    cerrar_conexion(socket_placa);
    config_destroy(config);
    log_destroy(logger);

    return (ok_planificador && ok_placa) ? 0 : 1;
}
