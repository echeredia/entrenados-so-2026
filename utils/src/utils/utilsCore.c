#include "utilsCore.h"

// Contexto y mensajes del Core (ver utilsCore.h)


/* ===== CONTEXTO DE EJECUCIÓN ===== */

char* motivo_devolucion_to_string(t_motivo_devolucion motivo)
{
    switch (motivo) {
        case MOTIVO_FIN_DE_QUANTUM: return "FIN_DE_QUANTUM";
        case MOTIVO_ERROR:          return "ERROR";
        default:                    return "DESCONOCIDO";
    }
}

void contexto_inicializar(t_contexto* contexto)
{
    memset(contexto, 0, sizeof(t_contexto));
}

void agregar_contexto_a_paquete(t_paquete* paquete, t_contexto* contexto)
{
    agregar_uint32_a_paquete(paquete, contexto->pc);
    agregar_uint32_a_paquete(paquete, contexto->p0);
    agregar_uint32_a_paquete(paquete, contexto->p1);
    agregar_uint32_a_paquete(paquete, contexto->p2);
    agregar_uint32_a_paquete(paquete, contexto->p3);
    agregar_uint32_a_paquete(paquete, contexto->p4);
    agregar_uint32_a_paquete(paquete, contexto->p5);
    agregar_uint32_a_paquete(paquete, contexto->ax);
    agregar_uint32_a_paquete(paquete, contexto->bx);
    agregar_uint32_a_paquete(paquete, contexto->cx);
    agregar_uint32_a_paquete(paquete, contexto->dx);
    agregar_uint32_a_paquete(paquete, contexto->e1);
    agregar_uint32_a_paquete(paquete, contexto->e2);
    agregar_uint32_a_paquete(paquete, contexto->e3);
}

void buffer_read_contexto(t_buffer* buffer, t_contexto* contexto)
{
    // Mismo orden que agregar_contexto_a_paquete()
    contexto->pc = buffer_read_uint32(buffer);
    contexto->p0 = buffer_read_uint32(buffer);
    contexto->p1 = buffer_read_uint32(buffer);
    contexto->p2 = buffer_read_uint32(buffer);
    contexto->p3 = buffer_read_uint32(buffer);
    contexto->p4 = buffer_read_uint32(buffer);
    contexto->p5 = buffer_read_uint32(buffer);
    contexto->ax = buffer_read_uint32(buffer);
    contexto->bx = buffer_read_uint32(buffer);
    contexto->cx = buffer_read_uint32(buffer);
    contexto->dx = buffer_read_uint32(buffer);
    contexto->e1 = buffer_read_uint32(buffer);
    contexto->e2 = buffer_read_uint32(buffer);
    contexto->e3 = buffer_read_uint32(buffer);
}


/* ===== DIRECCIONES FÍSICAS ===== */

void agregar_direcciones_a_paquete(t_paquete* paquete, t_list* direcciones)
{
    agregar_uint32_a_paquete(paquete, (uint32_t) list_size(direcciones));
    for (int i = 0; i < list_size(direcciones); i++) {
        t_direccion_fisica* df = list_get(direcciones, i);
        agregar_uint32_a_paquete(paquete, df->direccion);
        agregar_uint32_a_paquete(paquete, df->tamanio);
    }
}

t_list* buffer_read_direcciones(t_buffer* buffer)
{
    // Mismo orden que agregar_direcciones_a_paquete()
    t_list* direcciones = list_create();
    uint32_t cantidad = buffer_read_uint32(buffer);
    for (uint32_t i = 0; i < cantidad; i++) {
        t_direccion_fisica* df = malloc(sizeof(t_direccion_fisica));
        df->direccion = buffer_read_uint32(buffer);
        df->tamanio   = buffer_read_uint32(buffer);
        list_add(direcciones, df);
    }
    return direcciones;
}


/* ===== RECEPCIÓN DE PAYLOADS ===== */

t_buffer* recibir_payload(int socket)
{
    int size = -1;
    void* stream = recibir_buffer(&size, socket);
    if (stream == NULL) {
        // size 0: paquete sin datos. Si no, se cortó la conexión.
        return (size == 0) ? buffer_create() : NULL;
    }
    return buffer_wrap(stream, (uint32_t) size);
}

// Payload de tamaño fijo: si no coincide, el mensaje no respeta el protocolo
static t_buffer* recibir_payload_de_tamanio(int socket, uint32_t tamanio_esperado, char* nombre_mensaje)
{
    t_buffer* buffer = recibir_payload(socket);
    if (buffer == NULL) return NULL;

    if (buffer->size != tamanio_esperado) {
        if (logger) {
            log_error(logger, "%s mal formado: se esperaban %u bytes y llegaron %u",
                      nombre_mensaje, tamanio_esperado, buffer->size);
        }
        buffer_destroy(buffer);
        return NULL;
    }
    return buffer;
}

static int enviar_y_eliminar(t_paquete* paquete, int socket)
{
    int resultado = enviar_paquete(paquete, socket);
    eliminar_paquete(paquete);
    return resultado;
}


/* ===== PLANIFICADOR → CORE ===== */

int enviar_dispatch(int socket, uint32_t jid, t_contexto* contexto)
{
    t_paquete* paquete = crear_paquete(DISPATCH);
    agregar_uint32_a_paquete(paquete, jid);
    agregar_contexto_a_paquete(paquete, contexto);
    return enviar_y_eliminar(paquete, socket);
}

int recibir_dispatch(int socket, uint32_t* jid, t_contexto* contexto)
{
    t_buffer* buffer = recibir_payload_de_tamanio(socket, sizeof(uint32_t) + TAMANIO_CONTEXTO, "DISPATCH");
    if (buffer == NULL) return -1;

    *jid = buffer_read_uint32(buffer);
    buffer_read_contexto(buffer, contexto);
    buffer_destroy(buffer);
    return 0;
}

int enviar_interrupcion(int socket, uint32_t jid, t_motivo_devolucion motivo)
{
    t_paquete* paquete = crear_paquete(INTERRUPCION);
    agregar_uint32_a_paquete(paquete, jid);
    agregar_uint32_a_paquete(paquete, (uint32_t) motivo);
    return enviar_y_eliminar(paquete, socket);
}

int recibir_interrupcion(int socket, uint32_t* jid, t_motivo_devolucion* motivo)
{
    t_buffer* buffer = recibir_payload_de_tamanio(socket, 2 * sizeof(uint32_t), "INTERRUPCION");
    if (buffer == NULL) return -1;

    *jid    = buffer_read_uint32(buffer);
    *motivo = (t_motivo_devolucion) buffer_read_uint32(buffer);
    buffer_destroy(buffer);
    return 0;
}


/* ===== CORE → PLANIFICADOR ===== */

int enviar_devolucion_contexto(int socket, uint32_t jid, t_contexto* contexto, t_motivo_devolucion motivo)
{
    t_paquete* paquete = crear_paquete(DEVOLUCION_CONTEXTO);
    agregar_uint32_a_paquete(paquete, jid);
    agregar_contexto_a_paquete(paquete, contexto);
    agregar_uint32_a_paquete(paquete, (uint32_t) motivo);
    return enviar_y_eliminar(paquete, socket);
}

int recibir_devolucion_contexto(int socket, uint32_t* jid, t_contexto* contexto, t_motivo_devolucion* motivo)
{
    t_buffer* buffer = recibir_payload_de_tamanio(socket, 2 * sizeof(uint32_t) + TAMANIO_CONTEXTO,
                                                  "DEVOLUCION_CONTEXTO");
    if (buffer == NULL) return -1;

    *jid = buffer_read_uint32(buffer);
    buffer_read_contexto(buffer, contexto);
    *motivo = (t_motivo_devolucion) buffer_read_uint32(buffer);
    buffer_destroy(buffer);
    return 0;
}


/* ===== CORE → PLACA ===== */
// Protocolo de la Placa (placa_op_code en utils.h)

int enviar_pedido_instruccion(int socket, uint32_t jid, uint32_t pc)
{
    t_paquete* paquete = crear_paquete((op_code) PLACA_OP_OBTENER_INSTRUCCION);
    agregar_uint32_a_paquete(paquete, jid);
    agregar_uint32_a_paquete(paquete, pc);
    return enviar_y_eliminar(paquete, socket);
}

// Lee la línea que viene en el OK de la Placa
char* recibir_instruccion(int socket)
{
    t_buffer* buffer = recibir_payload(socket);
    if (buffer == NULL) return NULL;

    if (buffer->size < sizeof(uint32_t)) {
        if (logger) log_error(logger, "Respuesta de la Placa mal formada: payload de %u bytes", buffer->size);
        buffer_destroy(buffer);
        return NULL;
    }

    char* instruccion = buffer_read_string(buffer);
    buffer_destroy(buffer);
    return instruccion;
}
