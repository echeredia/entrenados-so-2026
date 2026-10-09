#include "utils.h"

t_log* logger = NULL;


// =============================================================================
// SERVIDOR
// =============================================================================

int iniciar_servidor(char* puerto)
{
    int socket_servidor;
    struct addrinfo hints, *servinfo;

    if (puerto == NULL) {
        puerto = PUERTO_DEFAULT;
    }

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;

    if (getaddrinfo(NULL, puerto, &hints, &servinfo) != 0) {
        if (logger) log_error(logger, "Error en getaddrinfo al iniciar servidor en puerto %s", puerto);
        return -1;
    }

    socket_servidor = socket(servinfo->ai_family, servinfo->ai_socktype, servinfo->ai_protocol);
    if (socket_servidor < 0) {
        if (logger) log_error(logger, "Error creando socket");
        freeaddrinfo(servinfo);
        return -1;
    }

    if (setsockopt(socket_servidor, SOL_SOCKET, SO_REUSEADDR, &(int){1}, sizeof(int)) < 0) {
        if (logger) log_error(logger, "Error en setsockopt");
        close(socket_servidor);
        freeaddrinfo(servinfo);
        return -1;
    }

    if (bind(socket_servidor, servinfo->ai_addr, servinfo->ai_addrlen) < 0) {
        if (logger) log_error(logger, "Error en bind al puerto %s", puerto);
        close(socket_servidor);
        freeaddrinfo(servinfo);
        return -1;
    }

    if (listen(socket_servidor, BACKLOG) < 0) {
        if (logger) log_error(logger, "Error en listen");
        close(socket_servidor);
        freeaddrinfo(servinfo);
        return -1;
    }

    freeaddrinfo(servinfo);
    if (logger) log_info(logger, "Servidor iniciado en puerto %s", puerto);

    return socket_servidor;
}

int esperar_cliente(int socket_servidor)
{
    int socket_cliente = accept(socket_servidor, NULL, NULL);
    if (socket_cliente < 0) {
        if (logger) log_error(logger, "Error en accept");
        return -1;
    }
    return socket_cliente;
}

int cerrar_servidor(int socket_servidor)
{
    if (close(socket_servidor) < 0) {
        if (logger) log_error(logger, "Error cerrando servidor");
        return -1;
    }
    return 0;
}


// =============================================================================
// CLIENTE
// =============================================================================

int crear_conexion(char* ip, char* puerto)
{
    struct addrinfo hints, *servinfo, *p;
    int socket_cliente = -1;

    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;

    if (getaddrinfo(ip, puerto, &hints, &servinfo) != 0) {
        return -1;
    }

    for (p = servinfo; p != NULL; p = p->ai_next) {
        socket_cliente = socket(p->ai_family, p->ai_socktype, p->ai_protocol);
        if (socket_cliente < 0) continue;

        if (connect(socket_cliente, p->ai_addr, p->ai_addrlen) < 0) {
            close(socket_cliente);
            socket_cliente = -1;
            continue;
        }

        break;
    }

    freeaddrinfo(servinfo);
    return socket_cliente;
}

int cerrar_conexion(int socket_cliente)
{
    if (close(socket_cliente) < 0) {
        if (logger) log_error(logger, "Error cerrando conexión");
        return -1;
    }
    return 0;
}

void liberar_conexion(int socket_cliente)
{
    close(socket_cliente);
}

int conectar_con_reintentos(char* ip, char* puerto, char* nombre_destino,
                            int max_intentos, int delay_seg)
{
    if (delay_seg <= 0) delay_seg = CONEXION_DELAY_DEFAULT_SEG;
    const char* etiqueta = nombre_destino ? nombre_destino : "destino";

    int intento = 1;
    while (max_intentos <= 0 || intento <= max_intentos) {
        int socket_cliente = crear_conexion(ip, puerto);
        if (socket_cliente >= 0) {
            if (logger) {
                log_info(logger, "Conectado a %s (%s:%s) en el intento %d",
                         etiqueta, ip, puerto, intento);
            }
            return socket_cliente;
        }

        if (logger) {
            log_warning(logger,
                        "No se pudo conectar a %s (%s:%s) - intento %d. Reintentando en %d s...",
                        etiqueta, ip, puerto, intento, delay_seg);
        }

        sleep(delay_seg);
        intento++;
    }

    if (logger) {
        log_error(logger, "No se pudo conectar a %s (%s:%s) tras %d intentos. Se abandona.",
                  etiqueta, ip, puerto, max_intentos);
    }
    return -1;
}


// =============================================================================
// RECEPCIÓN
// =============================================================================

int recibir_operacion(int socket_cliente)
{
    op_code cod_op;
    ssize_t r = recv(socket_cliente, &cod_op, sizeof(op_code), MSG_WAITALL);
    if (r > 0) return cod_op;
    return -1;
}

void* recibir_buffer(int* size, int socket_cliente)
{
    void* buffer;

    if (recv(socket_cliente, size, sizeof(int), MSG_WAITALL) <= 0) {
        if (logger) log_error(logger, "Error recibiendo tamaño de buffer");
        return NULL;
    }

    if (*size <= 0) {
        return NULL;
    }

    buffer = malloc(*size);
    if (recv(socket_cliente, buffer, *size, MSG_WAITALL) <= 0) {
        if (logger) log_error(logger, "Error recibiendo buffer");
        free(buffer);
        return NULL;
    }

    return buffer;
}

char* recibir_mensaje(int socket_cliente)
{
    int size;
    return (char*) recibir_buffer(&size, socket_cliente);
}

t_list* recibir_paquete(int socket_cliente)
{
    int size;
    int desplazamiento = 0;
    void* buffer;
    t_list* valores = list_create();
    int tamanio;

    buffer = recibir_buffer(&size, socket_cliente);
    if (buffer == NULL) return valores;

    while (desplazamiento < size) {
        memcpy(&tamanio, buffer + desplazamiento, sizeof(int));
        desplazamiento += sizeof(int);

        char* valor = malloc(tamanio);
        memcpy(valor, buffer + desplazamiento, tamanio);
        desplazamiento += tamanio;

        list_add(valores, valor);
    }

    free(buffer);
    return valores;
}


// =============================================================================
// ENVÍO
// =============================================================================

int enviar_operacion(int socket_cliente, op_code codigo_operacion)
{
    if (send(socket_cliente, &codigo_operacion, sizeof(op_code), 0) < 0) {
        if (logger) log_error(logger, "Error enviando operación");
        return -1;
    }
    return 0;
}

int enviar_buffer(int socket_cliente, void* buffer, int size)
{
    if (send(socket_cliente, &size, sizeof(int), 0) < 0) {
        if (logger) log_error(logger, "Error enviando tamaño de buffer");
        return -1;
    }
    if (send(socket_cliente, buffer, size, 0) < 0) {
        if (logger) log_error(logger, "Error enviando buffer");
        return -1;
    }
    return 0;
}

int enviar_mensaje(int socket_cliente, char* mensaje)
{
    int tamanio = strlen(mensaje) + 1;
    return enviar_buffer(socket_cliente, mensaje, tamanio);
}

t_paquete* crear_paquete(op_code codigo_operacion)
{
    t_paquete* paquete = malloc(sizeof(t_paquete));
    paquete->codigo_operacion = codigo_operacion;
    paquete->buffer = malloc(sizeof(t_buffer));
    paquete->buffer->size   = 0;
    paquete->buffer->offset = 0;
    paquete->buffer->stream = NULL;
    return paquete;
}

void agregar_a_paquete(t_paquete* paquete, void* valor, int tamanio)
{
    paquete->buffer->stream = realloc(paquete->buffer->stream,
                                      paquete->buffer->size + tamanio + sizeof(int));

    memcpy(paquete->buffer->stream + paquete->buffer->size, &tamanio, sizeof(int));
    memcpy(paquete->buffer->stream + paquete->buffer->size + sizeof(int), valor, tamanio);

    paquete->buffer->size += tamanio + sizeof(int);
}

void agregar_uint32_a_paquete(t_paquete* paquete, uint32_t valor)
{
    paquete->buffer->stream = realloc(paquete->buffer->stream,
                                      paquete->buffer->size + sizeof(uint32_t));
    memcpy(paquete->buffer->stream + paquete->buffer->size, &valor, sizeof(uint32_t));
    paquete->buffer->size += sizeof(uint32_t);
}

void agregar_contexto_a_paquete(t_paquete* paquete, t_contexto_ejecucion* contexto)
{
    paquete->buffer->stream = realloc(paquete->buffer->stream,
                                      paquete->buffer->size + sizeof(t_contexto_ejecucion));
    memcpy(paquete->buffer->stream + paquete->buffer->size, contexto, sizeof(t_contexto_ejecucion));
    paquete->buffer->size += sizeof(t_contexto_ejecucion);
}

void agregar_string_a_paquete(t_paquete* paquete, char* str)
{
    uint32_t len = (str ? strlen(str) : 0) + 1;
    paquete->buffer->stream = realloc(paquete->buffer->stream,
                                      paquete->buffer->size + sizeof(uint32_t) + len);
    memcpy(paquete->buffer->stream + paquete->buffer->size, &len, sizeof(uint32_t));
    memcpy(paquete->buffer->stream + paquete->buffer->size + sizeof(uint32_t),
           str ? str : "", len);
    paquete->buffer->size += sizeof(uint32_t) + len;
}

int enviar_paquete(t_paquete* paquete, int socket_cliente)
{
    int bytes_size = sizeof(op_code) + sizeof(int) + paquete->buffer->size;
    void* a_enviar = malloc(bytes_size);

    int offset = 0;
    memcpy(a_enviar + offset, &(paquete->codigo_operacion), sizeof(op_code));
    offset += sizeof(op_code);
    memcpy(a_enviar + offset, &(paquete->buffer->size), sizeof(int));
    offset += sizeof(int);
    if (paquete->buffer->size > 0) {
        memcpy(a_enviar + offset, paquete->buffer->stream, paquete->buffer->size);
    }

    int resultado = send(socket_cliente, a_enviar, bytes_size, 0);
    free(a_enviar);

    if (resultado < 0) {
        if (logger) log_error(logger, "Error enviando paquete");
        return -1;
    }
    return 0;
}

void eliminar_paquete(t_paquete* paquete)
{
    if (paquete == NULL) return;
    if (paquete->buffer != NULL) {
        if (paquete->buffer->stream != NULL) free(paquete->buffer->stream);
        free(paquete->buffer);
    }
    free(paquete);
}


// =============================================================================
// HELPERS DE BUFFER
// =============================================================================

t_buffer* buffer_create(void)
{
    t_buffer* buf = malloc(sizeof(t_buffer));
    buf->size = 0;
    buf->offset = 0;
    buf->stream = NULL;
    return buf;
}

t_buffer* buffer_wrap(void* stream, uint32_t size)
{
    t_buffer* buf = malloc(sizeof(t_buffer));
    buf->size = size;
    buf->offset = 0;
    buf->stream = stream;
    return buf;
}

void buffer_add(t_buffer* buf, void* data, uint32_t size)
{
    buf->stream = realloc(buf->stream, buf->size + size);
    memcpy(buf->stream + buf->size, data, size);
    buf->size += size;
}

void buffer_add_uint32(t_buffer* buf, uint32_t value)
{
    buffer_add(buf, &value, sizeof(uint32_t));
}

void buffer_add_string(t_buffer* buf, char* str)
{
    uint32_t len = (str ? strlen(str) : 0) + 1;
    buffer_add_uint32(buf, len);
    buffer_add(buf, str ? str : "", len);
}

uint32_t buffer_read_uint32(t_buffer* buf)
{
    uint32_t v = 0;
    memcpy(&v, buf->stream + buf->offset, sizeof(uint32_t));
    buf->offset += sizeof(uint32_t);
    return v;
}

char* buffer_read_string(t_buffer* buf)
{
    uint32_t len = buffer_read_uint32(buf);
    char* s = malloc(len);
    memcpy(s, buf->stream + buf->offset, len);
    buf->offset += len;
    return s;
}

t_contexto_ejecucion buffer_read_contexto(t_buffer* buf)
{
    t_contexto_ejecucion contexto;
    memcpy(&contexto, buf->stream + buf->offset, sizeof(t_contexto_ejecucion));
    buf->offset += sizeof(t_contexto_ejecucion);
    return contexto;
}

void* buffer_read(t_buffer* buf, uint32_t size)
{
    void* dst = malloc(size);
    memcpy(dst, buf->stream + buf->offset, size);
    buf->offset += size;
    return dst;
}

void buffer_destroy(t_buffer* buf)
{
    if (buf == NULL) return;
    if (buf->stream != NULL) free(buf->stream);
    free(buf);
}

void buffer_destroy_keep_stream(t_buffer* buf)
{
    free(buf);
}


// =============================================================================
// HANDSHAKE
// =============================================================================

char* modulo_to_string(t_modulo modulo)
{
    switch (modulo) {
        case MODULO_PLANIFICADOR: return "Planificador";
        case MODULO_CORE:         return "Core";
        case MODULO_PLACA:        return "Placa";
        case MODULO_STORAGE:      return "Storage";
        default:                  return "Desconocido";
    }
}

int enviar_handshake(int socket, t_modulo modulo, char* identificador)
{
    t_paquete* paq = crear_paquete(HANDSHAKE);
    agregar_uint32_a_paquete(paq, (uint32_t) modulo);
    agregar_string_a_paquete(paq, identificador ? identificador : "");
    int rc = enviar_paquete(paq, socket);
    eliminar_paquete(paq);
    if (rc < 0) return -1;

    op_code resp = recibir_operacion(socket);
    return (resp == HANDSHAKE_OK) ? 0 : -1;
}

int recibir_handshake(int socket, t_modulo* modulo_out, char** id_out)
{
    if (modulo_out) *modulo_out = MODULO_DESCONOCIDO;
    if (id_out)     *id_out = NULL;

    int op = recibir_operacion(socket);
    if (op != HANDSHAKE) {
        if (logger) log_warning(logger, "recibir_handshake: op_code inesperado %d", op);
        enviar_operacion(socket, HANDSHAKE_ERROR);
        return -1;
    }

    int size = 0;
    void* stream = recibir_buffer(&size, socket);
    if (stream == NULL) {
        enviar_operacion(socket, HANDSHAKE_ERROR);
        return -1;
    }

    t_buffer* buf = buffer_wrap(stream, (uint32_t) size);
    t_modulo modulo = (t_modulo) buffer_read_uint32(buf);
    char* id = buffer_read_string(buf);
    buffer_destroy(buf);

    if (modulo_out) *modulo_out = modulo;
    if (id_out) *id_out = id; else free(id);

    enviar_operacion(socket, HANDSHAKE_OK);
    return 0;
}
