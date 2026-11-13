#include "checkpoints.h"
#include "memoria.h"
#include "scheduler.h"
#include <commons/collections/queue.h>
#include <semaphore.h>

typedef struct {
    storage_op_code operacion;
    t_job*          job;
    char*           nombre;
    uint32_t        tamanio;
    t_list*         direcciones;
} t_pedido;

static int             socket_storage = -1;
static t_queue*        pedidos;
static pthread_mutex_t mutex_pedidos = PTHREAD_MUTEX_INITIALIZER;
static sem_t           pedidos_pendientes;

/* ===== PEDIDOS AL STORAGE ===== */

static t_paquete* crear_pedido(storage_op_code operacion, char* nombre)
{
    t_paquete* pedido = crear_paquete((op_code) operacion);
    agregar_string_a_paquete(pedido, nombre);
    return pedido;
}

static int enviar_pedido(t_paquete* pedido, t_buffer** datos)
{
    int respuesta = enviar_paquete(pedido, socket_storage) == 0 ? recibir_operacion(socket_storage) : -1;
    t_buffer* payload = respuesta != -1 ? recibir_payload(socket_storage) : NULL;
    eliminar_paquete(pedido);

    if (payload == NULL) {
        log_error(logger, "Se perdió la conexión con el Storage");
        return -1;
    }
    if (respuesta == OK && datos != NULL) *datos = payload;
    else buffer_destroy(payload);
    return respuesta;
}

static char* motivo_de_error(int respuesta, char* motivo_si_rechaza)
{
    if (respuesta == OK) return NULL;
    return respuesta == -1 ? "STORAGE_DESCONECTADO" : motivo_si_rechaza;
}

/* ===== SAVE_CHECKPOINT ===== */

static char* guardar(t_pedido* pedido)
{
    void* datos = memoria_leer(pedido->job->jid, pedido->direcciones, pedido->tamanio);
    if (datos == NULL) return "ERROR";

    t_paquete* paquete = crear_pedido(STORAGE_OP_GUARDAR_CHECKPOINT, pedido->nombre);
    agregar_a_paquete(paquete, datos, pedido->tamanio);
    free(datos);
    return motivo_de_error(enviar_pedido(paquete, NULL), "SIN_ESPACIO_EN_STORAGE");
}

/* ===== LOAD_CHECKPOINT ===== */

static char* cargar(t_pedido* pedido)
{
    t_buffer* contenido;
    int respuesta = enviar_pedido(crear_pedido(STORAGE_OP_CARGAR_CHECKPOINT, pedido->nombre), &contenido);
    if (respuesta != OK) return motivo_de_error(respuesta, "CHECKPOINT_INEXISTENTE");

    void* datos = calloc(1, pedido->tamanio);
    uint32_t tamanio_checkpoint = buffer_read_uint32(contenido);
    memcpy(datos, contenido->stream + contenido->offset,
           tamanio_checkpoint < pedido->tamanio ? tamanio_checkpoint : pedido->tamanio);
    buffer_destroy(contenido);

    bool exito = memoria_escribir(pedido->job->jid, pedido->direcciones, datos);
    free(datos);
    return exito ? NULL : "ERROR";
}

/* ===== DELETE_CHECKPOINT ===== */

static char* eliminar(t_pedido* pedido)
{
    int respuesta = enviar_pedido(crear_pedido(STORAGE_OP_ELIMINAR_CHECKPOINT, pedido->nombre), NULL);
    if (respuesta == ERROR) log_warning(logger, "## (%u) - El Checkpoint %s no existe", pedido->job->jid, pedido->nombre);
    return motivo_de_error(respuesta, NULL);
}

/* ===== COLA DEL STORAGE ===== */

static bool usa_memoria(storage_op_code operacion)
{
    return operacion != STORAGE_OP_ELIMINAR_CHECKPOINT;
}

static t_pedido* pedido_crear(storage_op_code operacion, t_job* job, t_buffer* payload)
{
    t_pedido* pedido = calloc(1, sizeof(t_pedido));
    pedido->operacion = operacion;
    pedido->job = job;
    pedido->nombre = buffer_read_string(payload);
    if (usa_memoria(operacion)) {
        pedido->tamanio = buffer_read_uint32(payload);
        pedido->direcciones = buffer_read_direcciones(payload);
    }
    return pedido;
}

static void pedido_destruir(t_pedido* pedido)
{
    free(pedido->nombre);
    if (pedido->direcciones != NULL) list_destroy_and_destroy_elements(pedido->direcciones, free);
    free(pedido);
}

static char* atender(t_pedido* pedido)
{
    switch (pedido->operacion) {
        case STORAGE_OP_GUARDAR_CHECKPOINT: return guardar(pedido);
        case STORAGE_OP_CARGAR_CHECKPOINT:  return cargar(pedido);
        default:                            return eliminar(pedido);
    }
}

static void* atender_pedidos(void* arg)
{
    while (true) {
        sem_wait(&pedidos_pendientes);
        pthread_mutex_lock(&mutex_pedidos);
        t_pedido* pedido = queue_pop(pedidos);
        pthread_mutex_unlock(&mutex_pedidos);

        t_job* job = pedido->job;
        char* motivo_error = atender(pedido);
        if (usa_memoria(pedido->operacion)) memoria_deslockear(job->jid);
        pedido_destruir(pedido);

        if (motivo_error == NULL) scheduler_desbloquear(job);
        else scheduler_finalizar_bloqueado(job, motivo_error);
    }
    return NULL;
}

void checkpoints_iniciar(int socket)
{
    socket_storage = socket;
    pedidos = queue_create();
    sem_init(&pedidos_pendientes, 0, 0);

    pthread_t hilo_storage;
    pthread_create(&hilo_storage, NULL, atender_pedidos, NULL);
    pthread_detach(hilo_storage);
}

void checkpoints_solicitar(storage_op_code operacion, t_job* job, t_buffer* payload)
{
    t_pedido* pedido = pedido_crear(operacion, job, payload);

    pthread_mutex_lock(&mutex_pedidos);
    queue_push(pedidos, pedido);
    pthread_mutex_unlock(&mutex_pedidos);
    sem_post(&pedidos_pendientes);
}
