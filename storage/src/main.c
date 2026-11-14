#include "configuracion.h"
#include "filesystem.h"
#include "consola.h"


/* Cambios para checkpoint 4, Me gustan las minas bajitas y con el autoestima bajo -><-

/* ===== ATENCIÓN DE CLIENTES ===== */

static void* atender_cliente(void* arg)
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

    int operacion;
    while ((operacion = recibir_operacion(socket_cliente)) != -1) {
        if (operacion == MENSAJE) {
            int size;
            void* stream = recibir_buffer(&size, socket_cliente);
            t_buffer* buffer = buffer_wrap(stream, (uint32_t) size);
            char* mensaje = buffer_read_string(buffer);

            log_info(logger, "Paquete de prueba recibido de %s: %s", modulo_to_string(modulo), mensaje);

            free(mensaje);
            buffer_destroy(buffer);

            t_paquete* respuesta = crear_paquete(MENSAJE);
            agregar_string_a_paquete(respuesta, "OK - paquete recibido por Storage");
            enviar_paquete(respuesta, socket_cliente);
            eliminar_paquete(respuesta);
        }
    }

    log_info(logger, "Se desconectó el módulo %s", modulo_to_string(modulo));
    cerrar_conexion(socket_cliente);
    return NULL;
}


/* ===== MAIN ===== */

int main(int argc, char* argv[])
{
    if (argc < 2) {
        fprintf(stderr, "Uso: %s [Archivo Config]\n", argv[0]);
        return 1;
    }

    logger = log_create("storage.log", "STORAGE", true, LOG_LEVEL_INFO);

    t_config_storage* config = config_storage_cargar(argv[1]);
    if (config == NULL) {
        log_destroy(logger);
        return 1;
    }
    logger->detail = config->log_level;

    /* FILESYSTEM */
    if (!fs_iniciar(config)) {
        config_storage_destruir(config);
        log_destroy(logger);
        return 1;
    }

    /* SERVIDOR */
    int socket_servidor = iniciar_servidor(config->puerto_escucha);
    if (socket_servidor < 0) {
        log_error(logger, "No se pudo iniciar el servidor de Storage en el puerto %s", config->puerto_escucha);
        fs_destruir();
        config_storage_destruir(config);
        log_destroy(logger);
        return 1;
    }

    log_info(logger, "Servidor de Storage listo - escuchando en el puerto %s", config->puerto_escucha);

    /* CONSOLA */
    pthread_t hilo_consola;
    pthread_create(&hilo_consola, NULL, consola_ejecutar, NULL);
    pthread_detach(hilo_consola);

    /* CLIENTES */
    while (1) {
        int socket_cliente = esperar_cliente(socket_servidor);
        if (socket_cliente < 0) continue;

        int* arg = malloc(sizeof(int));
        *arg = socket_cliente;

        pthread_t hilo_cliente;
        pthread_create(&hilo_cliente, NULL, atender_cliente, arg);
        pthread_detach(hilo_cliente);
    }

    cerrar_servidor(socket_servidor);
    fs_destruir();
    config_storage_destruir(config);
    log_destroy(logger);
    return 0;
}
