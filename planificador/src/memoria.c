#include "memoria.h"

static int socket_placa = -1;
static pthread_mutex_t mutex_placa = PTHREAD_MUTEX_INITIALIZER;

void memoria_iniciar(int socket)
{
    socket_placa = socket;
}

/* ===== PEDIDOS A LA PLACA ===== */

static t_paquete* crear_pedido(int operacion, uint32_t jid)
{
    t_paquete* pedido = crear_paquete((op_code) operacion);
    agregar_uint32_a_paquete(pedido, jid);
    return pedido;
}

static bool enviar_pedido(t_paquete* pedido, t_buffer** datos)
{
    pthread_mutex_lock(&mutex_placa);
    int respuesta = enviar_paquete(pedido, socket_placa) == 0 ? recibir_operacion(socket_placa) : -1;
    t_buffer* payload = respuesta != -1 ? recibir_payload(socket_placa) : NULL;
    pthread_mutex_unlock(&mutex_placa);

    if (payload == NULL) respuesta = -1;
    if (respuesta == OK && datos != NULL) *datos = payload;
    else buffer_destroy(payload);

    eliminar_paquete(pedido);
    return respuesta == OK;
}

/* ===== JOBS EN LA PLACA ===== */

bool memoria_crear_job(uint32_t jid, char* archivo)
{
    t_paquete* pedido = crear_pedido(PLACA_OP_CREAR_JOB, jid);
    agregar_string_a_paquete(pedido, archivo);
    return enviar_pedido(pedido, NULL);
}

void memoria_finalizar_job(uint32_t jid)
{
    enviar_pedido(crear_pedido(PLACA_OP_FINALIZAR_JOB, jid), NULL);
}

bool memoria_cargar_pagina(uint32_t jid, uint32_t pagina)
{
    t_paquete* pedido = crear_pedido(PLACA_OP_CARGAR_PAGINA, jid);
    agregar_uint32_a_paquete(pedido, pagina);
    return enviar_pedido(pedido, NULL);
}

void memoria_deslockear(uint32_t jid)
{
    log_info(logger, "## (%u) - Deslockeo de páginas", jid);
    enviar_pedido(crear_pedido(PLACA_OP_DESLOCKEAR, jid), NULL);
}

/* ===== MEMORIA DINÁMICA ===== */

bool memoria_asignar(uint32_t jid, uint32_t tamanio, uint32_t* direccion_logica)
{
    t_paquete* pedido = crear_pedido(PLACA_OP_ASIGNAR_ESPACIO, jid);
    agregar_uint32_a_paquete(pedido, tamanio);

    t_buffer* respuesta;
    if (!enviar_pedido(pedido, &respuesta)) return false;
    *direccion_logica = buffer_read_uint32(respuesta);
    buffer_destroy(respuesta);
    return true;
}

bool memoria_liberar(uint32_t jid, uint32_t direccion_logica)
{
    t_paquete* pedido = crear_pedido(PLACA_OP_LIBERAR_ESPACIO, jid);
    agregar_uint32_a_paquete(pedido, direccion_logica);
    return enviar_pedido(pedido, NULL);
}

/* ===== ACCESO A LA MEMORIA DEL JOB ===== */

void* memoria_leer(uint32_t jid, t_list* direcciones, uint32_t tamanio)
{
    void* datos = calloc(1, tamanio);
    uint32_t desplazamiento = 0;

    for (int i = 0; i < list_size(direcciones); i++) {
        t_direccion_fisica* direccion = list_get(direcciones, i);
        log_info(logger, "## (%u) - Lectura - Dirección Física: %u - Tamaño: %u",
                 jid, direccion->direccion, direccion->tamanio);

        t_paquete* pedido = crear_pedido(PLACA_OP_LEER_DATOS, jid);
        agregar_uint32_a_paquete(pedido, direccion->direccion);
        agregar_uint32_a_paquete(pedido, direccion->tamanio);

        t_buffer* respuesta;
        if (!enviar_pedido(pedido, &respuesta)) {
            free(datos);
            return NULL;
        }
        uint32_t recibidos = buffer_read_uint32(respuesta);
        memcpy(datos + desplazamiento, respuesta->stream + respuesta->offset,
               recibidos < direccion->tamanio ? recibidos : direccion->tamanio);
        buffer_destroy(respuesta);

        desplazamiento += direccion->tamanio;
    }
    return datos;
}

bool memoria_escribir(uint32_t jid, t_list* direcciones, void* datos)
{
    uint32_t desplazamiento = 0;

    for (int i = 0; i < list_size(direcciones); i++) {
        t_direccion_fisica* direccion = list_get(direcciones, i);
        log_info(logger, "## (%u) - Escritura - Dirección Física: %u - Tamaño: %u",
                 jid, direccion->direccion, direccion->tamanio);

        t_paquete* pedido = crear_pedido(PLACA_OP_ESCRIBIR_DATOS, jid);
        agregar_uint32_a_paquete(pedido, direccion->direccion);
        agregar_a_paquete(pedido, datos + desplazamiento, direccion->tamanio);
        if (!enviar_pedido(pedido, NULL)) return false;

        desplazamiento += direccion->tamanio;
    }
    return true;
}
