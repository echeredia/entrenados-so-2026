#include "scheduler.h"
#include <commons/collections/queue.h>

static t_list*  todos_los_jobs;
static t_queue* cola_new;
static t_queue* cola_ready;
static t_queue* cores_libres;

static pthread_mutex_t mutex_scheduler = PTHREAD_MUTEX_INITIALIZER;

static t_algoritmo_corto_plazo algoritmo_cp;
static int quantum_ms;
static int grado_multiprogramacion;
static uint32_t proximo_jid = 0;

typedef struct {
    t_job* job;
    int    socket_core;
} t_timer_arg;

static t_job* buscar_job(uint32_t jid)
{
    for (int i = 0; i < list_size(todos_los_jobs); i++) {
        t_job* job = list_get(todos_los_jobs, i);
        if (job->jid == jid) return job;
    }
    return NULL;
}

/** Cantidad de Jobs residentes (READY + EXEC) para el grado de multiprogramación. */
static int jobs_residentes(void)
{
    int cuenta = 0;
    for (int i = 0; i < list_size(todos_los_jobs); i++) {
        t_job* job = list_get(todos_los_jobs, i);
        if (job->estado == ESTADO_READY || job->estado == ESTADO_EXEC) cuenta++;
    }
    return cuenta;
}

static void* quantum_timer(void* arg_)
{
    t_timer_arg* arg = arg_;
    t_job* job = arg->job;
    int socket_core = arg->socket_core;
    free(arg);

    usleep(quantum_ms * 1000);

    pthread_mutex_lock(&mutex_scheduler);
    // Si para cuando se cumplió el quantum el Job ya no está EXEC en ese
    // mismo Core (terminó antes, o ya se reasignó), la interrupción no
    // corresponde más.
    if (job->estado == ESTADO_EXEC && job->socket_core_actual == socket_core) {
        enviar_operacion(socket_core, INTERRUPCION);
    }
    pthread_mutex_unlock(&mutex_scheduler);
    return NULL;
}

/** Pasa un Job de EXEC, mandándoselo al Core por el socket dado. Asume mutex tomado. */
static void despachar(t_job* job, int socket_core)
{
    job->socket_core_actual = socket_core;
    job_cambiar_estado(job, ESTADO_EXEC);

    t_paquete* paquete = crear_paquete(EJECUTAR_JOB);
    agregar_uint32_a_paquete(paquete, job->jid);
    agregar_contexto_a_paquete(paquete, &job->contexto);
    enviar_paquete(paquete, socket_core);
    eliminar_paquete(paquete);

    if (algoritmo_cp == ALGORITMO_RR) {
        t_timer_arg* arg = malloc(sizeof(t_timer_arg));
        arg->job = job;
        arg->socket_core = socket_core;

        pthread_t hilo_timer;
        pthread_create(&hilo_timer, NULL, quantum_timer, arg);
        pthread_detach(hilo_timer);
    }
}

/** Largo plazo: NEW -> READY mientras haya cupo. Asume mutex tomado. */
static void planificar_largo_plazo(void)
{
    while (!queue_is_empty(cola_new) && jobs_residentes() < grado_multiprogramacion) {
        t_job* job = queue_pop(cola_new);
        job_cambiar_estado(job, ESTADO_READY);
        queue_push(cola_ready, job);
    }
}

/** Corto plazo: empareja Cores libres con Jobs en READY (FIFO en la cola en ambos casos;
 *  la diferencia FIFO/RR es si se desaloja por quantum, no el orden de la cola). Asume mutex tomado. */
static void planificar_corto_plazo(void)
{
    while (!queue_is_empty(cores_libres) && !queue_is_empty(cola_ready)) {
        int socket_core = (int)(intptr_t) queue_pop(cores_libres);
        t_job* job = queue_pop(cola_ready);
        despachar(job, socket_core);
    }
}

static void replanificar(void)
{
    planificar_largo_plazo();
    planificar_corto_plazo();
}

void scheduler_init(t_algoritmo_corto_plazo algoritmo, int quantum, int grado)
{
    todos_los_jobs = list_create();
    cola_new = queue_create();
    cola_ready = queue_create();
    cores_libres = queue_create();

    algoritmo_cp = algoritmo;
    quantum_ms = quantum;
    grado_multiprogramacion = grado;
}

static t_job* crear_job_interno(char* path_pseudocodigo)
{
    pthread_mutex_lock(&mutex_scheduler);

    t_job* job = job_create(proximo_jid++, path_pseudocodigo);
    list_add(todos_los_jobs, job);
    queue_push(cola_new, job);
    replanificar();

    pthread_mutex_unlock(&mutex_scheduler);
    return job;
}

t_job* scheduler_crear_job_inicial(char* path_pseudocodigo)
{
    return crear_job_interno(path_pseudocodigo);
}

t_job* scheduler_crear_job(char* path_pseudocodigo)
{
    return crear_job_interno(path_pseudocodigo);
}

void scheduler_registrar_syscall(uint32_t jid_solicitante)
{
    pthread_mutex_lock(&mutex_scheduler);
    t_job* job = buscar_job(jid_solicitante);
    if (job != NULL) job->cant_syscalls++;
    pthread_mutex_unlock(&mutex_scheduler);
}

void scheduler_core_conectado(int socket_core)
{
    pthread_mutex_lock(&mutex_scheduler);
    queue_push(cores_libres, (void*)(intptr_t) socket_core);
    replanificar();
    pthread_mutex_unlock(&mutex_scheduler);
}

void scheduler_core_devolvio_job(uint32_t jid, t_motivo_devolucion motivo, t_contexto_ejecucion contexto)
{
    pthread_mutex_lock(&mutex_scheduler);

    t_job* job = buscar_job(jid);
    if (job == NULL) {
        log_warning(logger, "DEVOLVER_JOB de un JID desconocido: %u", jid);
        pthread_mutex_unlock(&mutex_scheduler);
        return;
    }

    int socket_core = job->socket_core_actual;
    job->contexto = contexto;
    job->socket_core_actual = -1;

    switch (motivo) {
        case MOTIVO_INTERRUPCION:
            log_info(logger, "## (%u) - Desalojado por fin de quantum", jid);
            job_cambiar_estado(job, ESTADO_READY);
            queue_push(cola_ready, job);
            break;

        case MOTIVO_SYSCALL_EXIT:
            log_info(logger, "## (%u) - Solicitó syscall: EXIT", jid);
            job->cant_syscalls++;
            job_cambiar_estado(job, ESTADO_EXIT);
            job_loguear_fin(job, "SYSCALL_EXIT");
            // TODO: cuando la Placa tenga la operación de "Finalización de
            // Job", avisarle acá para que libere los marcos/offload del jid.
            break;

        case MOTIVO_PAGE_FAULT:
            // El Job se bloquea hasta que la Placa cargue la página - todavía
            // no corresponde reencolarlo en READY (eso es checkpoint 3,
            // cuando exista la operación "Carga de página" contra la Placa).
            job->cant_page_faults++;
            log_warning(logger, "## (%u) - Page Fault (carga contra la Placa: TODO checkpoint 3)", jid);
            job_cambiar_estado(job, ESTADO_BLOCKED);
            break;
    }

    if (socket_core >= 0) {
        queue_push(cores_libres, (void*)(intptr_t) socket_core);
    }
    replanificar();

    pthread_mutex_unlock(&mutex_scheduler);
}

void scheduler_core_desconectado(int socket_core)
{
    pthread_mutex_lock(&mutex_scheduler);

    for (int i = 0; i < list_size(todos_los_jobs); i++) {
        t_job* job = list_get(todos_los_jobs, i);
        if (job->estado == ESTADO_EXEC && job->socket_core_actual == socket_core) {
            job->socket_core_actual = -1;
            job_cambiar_estado(job, ESTADO_READY);
            queue_push(cola_ready, job);
            break;
        }
    }
    replanificar();

    pthread_mutex_unlock(&mutex_scheduler);
}
