#include "configuracion.h"
#include "filesystem.h"
#include "consola.h"
#include "protocolo.h"
#include <signal.h>


/* ===== RESPUESTAS ===== */

static void responder(int socket_cliente, t_paquete* respuesta)
{
    enviar_paquete(respuesta, socket_cliente);
    eliminar_paquete(respuesta);
}

static void responder_error(int socket_cliente, char* nombre, t_resultado_fs resultado)
{
    log_warning(logger, "No se pudo atender el pedido sobre %s: %s", nombre, fs_resultado_to_string(resultado));

    t_paquete* respuesta = crear_paquete(ERROR);
    agregar_string_a_paquete(respuesta, fs_resultado_to_string(resultado));
    responder(socket_cliente, respuesta);
}

static void responder_mal_formado(int socket_cliente, char* nombre)
{
    log_warning(logger, "Pedido mal formado - no respeta el protocolo con el Storage");
    free(nombre);

    t_paquete* respuesta = crear_paquete(ERROR);
    agregar_string_a_paquete(respuesta, "pedido mal formado");
    responder(socket_cliente, respuesta);
}


/* ===== LECTURA DEL PEDIDO ===== */
/* El pedido llega por la red: antes de leer cada campo se verifica que entre en lo recibido */

static bool quedan_bytes(t_buffer* pedido, size_t cantidad)
{
    return pedido->size - pedido->offset >= cantidad;
}

static bool leer_uint32(t_buffer* pedido, uint32_t* valor)
{
    if (!quedan_bytes(pedido, sizeof(uint32_t))) return false;
    *valor = buffer_read_uint32(pedido);
    return true;
}

static char* leer_string(t_buffer* pedido)
{
    uint32_t largo;
    if (!quedan_bytes(pedido, sizeof(uint32_t))) return NULL;
    memcpy(&largo, pedido->stream + pedido->offset, sizeof(uint32_t));
    if (largo == 0 || !quedan_bytes(pedido, sizeof(uint32_t) + (size_t) largo)) return NULL;

    char* nombre = buffer_read_string(pedido);
    nombre[largo - 1] = '\0';
    return nombre;
}


/* ===== OPERACIONES DEL PLANIFICADOR ===== */

/* GUARDAR */
static void atender_guardar(int socket_cliente, t_buffer* pedido)
{
    char* nombre = leer_string(pedido);
    uint32_t tamanio;
    if (nombre == NULL || !leer_uint32(pedido, &tamanio) || !quedan_bytes(pedido, tamanio)) {
        responder_mal_formado(socket_cliente, nombre);
        return;
    }
    log_info(logger, "## Solicitud Guardar Checkpoint: %s", nombre);

    t_resultado_fs resultado = fs_guardar_checkpoint(nombre, pedido->stream + pedido->offset, tamanio);
    if (resultado == FS_OK) {
        log_info(logger, "## Guardado Checkpoint: %s - Tamaño: %u completada", nombre, tamanio);
        responder(socket_cliente, crear_paquete(OK));
    } else {
        responder_error(socket_cliente, nombre, resultado);
    }
    free(nombre);
}

/* CARGAR */
static void atender_cargar(int socket_cliente, t_buffer* pedido)
{
    char* nombre = leer_string(pedido);
    if (nombre == NULL) {
        responder_mal_formado(socket_cliente, nombre);
        return;
    }
    log_info(logger, "## Solicitud Cargar Checkpoint: %s", nombre);

    void* contenido;
    uint32_t tamanio;
    t_resultado_fs resultado = fs_cargar_checkpoint(nombre, UINT32_MAX, &contenido, &tamanio);
    if (resultado == FS_OK) {
        log_info(logger, "## Carga Checkpoint: %s - Tamaño: %u completada", nombre, tamanio);
        t_paquete* respuesta = crear_paquete(OK);
        agregar_a_paquete(respuesta, contenido, tamanio);
        responder(socket_cliente, respuesta);
        free(contenido);
    } else {
        responder_error(socket_cliente, nombre, resultado);
    }
    free(nombre);
}

/* ELIMINAR */
static void atender_eliminar(int socket_cliente, t_buffer* pedido)
{
    char* nombre = leer_string(pedido);
    if (nombre == NULL) {
        responder_mal_formado(socket_cliente, nombre);
        return;
    }
    log_info(logger, "## Solicitud Eliminacion Checkpoint: %s", nombre);

    uint32_t tamanio;
    t_resultado_fs resultado = fs_eliminar_checkpoint(nombre, &tamanio);
    if (resultado == FS_OK) {
        log_info(logger, "## Eliminacion Checkpoint: %s - Tamaño: %u completada", nombre, tamanio);
        responder(socket_cliente, crear_paquete(OK));
    } else {
        responder_error(socket_cliente, nombre, resultado);
    }
    free(nombre);
}

/* PAQUETE DE PRUEBA (CHECKPOINT 1) */
static void atender_mensaje(int socket_cliente, t_buffer* pedido)
{
    char* mensaje = leer_string(pedido);
    if (mensaje == NULL) {
        responder_mal_formado(socket_cliente, mensaje);
        return;
    }
    log_info(logger, "Paquete de prueba recibido: %s", mensaje);
    free(mensaje);

    t_paquete* respuesta = crear_paquete(MENSAJE);
    agregar_string_a_paquete(respuesta, "OK - paquete recibido por Storage");
    responder(socket_cliente, respuesta);
}


/* ===== ATENCIÓN DE CLIENTES ===== */

static t_buffer* recibir_pedido(int socket_cliente)
{
    int size = -1;
    void* stream = recibir_buffer(&size, socket_cliente);
    if (stream == NULL) return size == 0 ? buffer_create() : NULL;
    return buffer_wrap(stream, size);
}

static void atender_operacion(int socket_cliente, int operacion, t_buffer* pedido)
{
    switch (operacion) {
        case STORAGE_OP_GUARDAR_CHECKPOINT:  atender_guardar(socket_cliente, pedido); break;
        case STORAGE_OP_CARGAR_CHECKPOINT:   atender_cargar(socket_cliente, pedido); break;
        case STORAGE_OP_ELIMINAR_CHECKPOINT: atender_eliminar(socket_cliente, pedido); break;
        case MENSAJE:                        atender_mensaje(socket_cliente, pedido); break;
        default: log_warning(logger, "Operación desconocida recibida: %d", operacion);
    }
}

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
    t_buffer* pedido;
    while ((operacion = recibir_operacion(socket_cliente)) != -1 && (pedido = recibir_pedido(socket_cliente)) != NULL) {
        atender_operacion(socket_cliente, operacion, pedido);
        buffer_destroy(pedido);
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
    signal(SIGPIPE, SIG_IGN);

    t_config_storage* config = config_storage_cargar(argv[1]);
    if (config == NULL) {
        log_destroy(logger);
        return 1;
    }
    logger->detail = config->log_level;

    /* FILESYSTEM Y JOURNAL */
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
