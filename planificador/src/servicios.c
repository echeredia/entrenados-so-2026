#include "servicios.h"
#include "memoria.h"
#include "scheduler.h"
#include <commons/memory.h>
#include <commons/collections/queue.h>
#include <readline/readline.h>
#include <semaphore.h>

typedef struct {
    t_job*   job;
    char*    archivo;
    uint32_t tamanio;
    t_list*  direcciones;
} t_pedido;

typedef struct {
    char*           nombre;
    bool          (*atender)(t_pedido* pedido);
    t_queue*        pedidos;
    pthread_mutex_t mutex_pedidos;
    sem_t           pedidos_pendientes;
} t_servicio;

static char*  path_datos;
static int    retardo_loader;
static t_log* logger_reportes;

/* ===== LOADER ===== */

static bool atender_loader(t_pedido* pedido)
{
    char* path = string_from_format("%s/%s", path_datos, pedido->archivo);
    FILE* archivo = fopen(path, "rb");
    free(path);
    if (archivo == NULL) {
        log_error(logger, "## (%u) - El Loader no pudo abrir el archivo %s", pedido->job->jid, pedido->archivo);
        return false;
    }

    void* datos = calloc(1, pedido->tamanio);
    size_t leidos = fread(datos, 1, pedido->tamanio, archivo);
    fclose(archivo);
    log_debug(logger, "## (%u) - Loader: %zu bytes leídos de %s", pedido->job->jid, leidos, pedido->archivo);

    usleep(retardo_loader * 1000);
    bool exito = memoria_escribir(pedido->job->jid, pedido->direcciones, datos);
    free(datos);
    return exito;
}

/* ===== LABELER ===== */

static bool atender_labeler(t_pedido* pedido)
{
    log_info(logger, "## (%u) - Ingrese %u caracteres:", pedido->job->jid, pedido->tamanio);

    char* texto = string_new();
    char* linea;
    while (strlen(texto) < pedido->tamanio && (linea = readline("> ")) != NULL) {
        string_append(&texto, linea);
        free(linea);
    }

    char* datos = malloc(pedido->tamanio);
    strncpy(datos, texto, pedido->tamanio);
    free(texto);

    bool exito = memoria_escribir(pedido->job->jid, pedido->direcciones, datos);
    free(datos);
    return exito;
}

/* ===== LOGGER ===== */

static bool atender_logger(t_pedido* pedido)
{
    void* datos = memoria_leer(pedido->job->jid, pedido->direcciones, pedido->tamanio);
    if (datos == NULL) return false;

    char* contenido = mem_hexstring_plain(datos, pedido->tamanio);
    log_info(logger_reportes, "## (%u) - %s", pedido->job->jid, contenido);
    free(contenido);
    free(datos);
    return true;
}

/* ===== COLAS DE LOS SERVICIOS ===== */

static t_servicio servicios[] = {
    [SERVICIO_LOADER]  = { .nombre = "Loader",  .atender = atender_loader },
    [SERVICIO_LABELER] = { .nombre = "Labeler", .atender = atender_labeler },
    [SERVICIO_LOGGER]  = { .nombre = "Logger",  .atender = atender_logger },
};

#define CANTIDAD_SERVICIOS (sizeof(servicios) / sizeof(servicios[0]))

static t_pedido* pedido_crear(t_tipo_servicio servicio, t_job* job, t_buffer* payload)
{
    t_pedido* pedido = malloc(sizeof(t_pedido));
    pedido->job = job;
    pedido->archivo = servicio == SERVICIO_LOADER ? buffer_read_string(payload) : NULL;
    pedido->tamanio = buffer_read_uint32(payload);
    pedido->direcciones = list_create();

    uint32_t cantidad = buffer_read_uint32(payload);
    for (uint32_t i = 0; i < cantidad; i++) {
        t_direccion_fisica* direccion = malloc(sizeof(t_direccion_fisica));
        direccion->direccion = buffer_read_uint32(payload);
        direccion->tamanio = buffer_read_uint32(payload);
        list_add(pedido->direcciones, direccion);
    }
    return pedido;
}

static void pedido_destruir(t_pedido* pedido)
{
    free(pedido->archivo);
    list_destroy_and_destroy_elements(pedido->direcciones, free);
    free(pedido);
}

static void* atender_pedidos(void* arg)
{
    t_servicio* servicio = arg;

    while (true) {
        sem_wait(&servicio->pedidos_pendientes);
        pthread_mutex_lock(&servicio->mutex_pedidos);
        t_pedido* pedido = queue_pop(servicio->pedidos);
        pthread_mutex_unlock(&servicio->mutex_pedidos);

        t_job* job = pedido->job;
        log_info(logger, "## (%u) inicia %s", job->jid, servicio->nombre);
        bool exito = servicio->atender(pedido);
        pedido_destruir(pedido);
        memoria_deslockear(job->jid);

        if (exito) {
            log_info(logger, "## (%u) finalizó %s y pasa a READY", job->jid, servicio->nombre);
            scheduler_desbloquear(job);
        } else {
            scheduler_finalizar_bloqueado(job, "ERROR");
        }
    }
    return NULL;
}

bool servicios_iniciar(char* path_datos_config, int retardo_loader_config, char* path_reportes)
{
    path_datos = path_datos_config;
    retardo_loader = retardo_loader_config;
    logger_reportes = log_create(path_reportes, "REPORTES", false, LOG_LEVEL_INFO);
    if (logger_reportes == NULL) return false;

    for (size_t i = 0; i < CANTIDAD_SERVICIOS; i++) {
        servicios[i].pedidos = queue_create();
        pthread_mutex_init(&servicios[i].mutex_pedidos, NULL);
        sem_init(&servicios[i].pedidos_pendientes, 0, 0);

        pthread_t hilo_servicio;
        pthread_create(&hilo_servicio, NULL, atender_pedidos, &servicios[i]);
        pthread_detach(hilo_servicio);
    }
    return true;
}

void servicios_solicitar(t_tipo_servicio servicio, t_job* job, t_buffer* payload)
{
    t_pedido* pedido = pedido_crear(servicio, job, payload);

    pthread_mutex_lock(&servicios[servicio].mutex_pedidos);
    queue_push(servicios[servicio].pedidos, pedido);
    pthread_mutex_unlock(&servicios[servicio].mutex_pedidos);
    sem_post(&servicios[servicio].pedidos_pendientes);
}
