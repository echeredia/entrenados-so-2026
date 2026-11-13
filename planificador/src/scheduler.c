#include "scheduler.h"
#include "memoria.h"
#include <commons/collections/queue.h>

static t_list*  todos_los_jobs;
static t_queue* cola_new;
static t_list*  cola_ready;
static t_list*  cores_libres;

static pthread_mutex_t mutex_scheduler = PTHREAD_MUTEX_INITIALIZER;

static t_algoritmo_corto_plazo algoritmo_cp;
static int quantum_ms;
static int grado_multiprogramacion;
static double estimacion_inicial;
static double alfa;
static uint32_t proximo_jid = 0;

typedef struct {
    uint32_t jid;
    int      rafaga;
} t_quantum;

typedef struct {
    t_job*   job;
    uint32_t pagina;
} t_page_fault;

/* ===== BÚSQUEDAS ===== */

static t_job* buscar_job(uint32_t jid)
{
    for (int i = 0; i < list_size(todos_los_jobs); i++) {
        t_job* job = list_get(todos_los_jobs, i);
        if (job->jid == jid) return job;
    }
    return NULL;
}

static t_job* buscar_job_en_core(int socket_core)
{
    for (int i = 0; i < list_size(todos_los_jobs); i++) {
        t_job* job = list_get(todos_los_jobs, i);
        if (job->estado == ESTADO_EXEC && job->socket_core_actual == socket_core) return job;
    }
    return NULL;
}

static bool esta_en_memoria(void* job)
{
    return ((t_job*) job)->estado != ESTADO_NEW;
}

/* ===== FIN DE QUANTUM (RR) ===== */

static void* controlar_quantum(void* arg)
{
    t_quantum* quantum = arg;
    usleep(quantum_ms * 1000);

    pthread_mutex_lock(&mutex_scheduler);
    t_job* job = buscar_job(quantum->jid);
    if (job != NULL && job->estado == ESTADO_EXEC && job->cant_ready_a_exec == quantum->rafaga) {
        enviar_interrupcion(job->socket_core_actual, job->jid, MOTIVO_FIN_DE_QUANTUM);
    }
    pthread_mutex_unlock(&mutex_scheduler);

    free(quantum);
    return NULL;
}

/* ===== HRRN ===== */

static void estimar_proxima_rafaga(t_job* job)
{
    double rafaga_real = job_ms_en_estado_actual(job);
    job->estimacion_rafaga = alfa * job->estimacion_rafaga + (1 - alfa) * rafaga_real;
}

static double tasa_de_respuesta(t_job* job)
{
    double espera = job_ms_en_estado_actual(job);
    return (espera + job->estimacion_rafaga) / job->estimacion_rafaga;
}

static t_job* elegir_por_hrrn(void)
{
    t_job* elegido = NULL;
    double mayor_tasa = 0;

    for (int i = 0; i < list_size(cola_ready); i++) {
        t_job* job = list_get(cola_ready, i);
        double tasa = tasa_de_respuesta(job);
        log_info(logger, "## (%u) - Prioridad HRRN calculada: %.2f - Estimación próxima ráfaga: %.0f",
                 job->jid, tasa, job->estimacion_rafaga);

        if (elegido == NULL || tasa > mayor_tasa) {
            elegido = job;
            mayor_tasa = tasa;
        }
    }
    list_remove_element(cola_ready, elegido);
    return elegido;
}

/* ===== CORTO PLAZO ===== */

static void despachar(t_job* job, int socket_core)
{
    job->socket_core_actual = socket_core;
    job_cambiar_estado(job, ESTADO_EXEC);
    enviar_dispatch(socket_core, job->jid, &job->contexto);

    if (algoritmo_cp != ALGORITMO_RR) return;

    t_quantum* quantum = malloc(sizeof(t_quantum));
    quantum->jid = job->jid;
    quantum->rafaga = job->cant_ready_a_exec;

    pthread_t hilo_quantum;
    pthread_create(&hilo_quantum, NULL, controlar_quantum, quantum);
    pthread_detach(hilo_quantum);
}

static t_job* proximo_a_ejecutar(void)
{
    return algoritmo_cp == ALGORITMO_HRRN ? elegir_por_hrrn() : list_remove(cola_ready, 0);
}

static void planificar_corto_plazo(void)
{
    while (!list_is_empty(cores_libres) && !list_is_empty(cola_ready)) {
        int socket_core = (int)(intptr_t) list_remove(cores_libres, 0);
        despachar(proximo_a_ejecutar(), socket_core);
    }
}

static void pasar_a_ready(t_job* job)
{
    job_cambiar_estado(job, ESTADO_READY);
    list_add(cola_ready, job);
}

/* ===== LARGO PLAZO ===== */

static void finalizar(t_job* job, char* motivo)
{
    bool estaba_en_memoria = esta_en_memoria(job);
    job_cambiar_estado(job, ESTADO_EXIT);
    if (estaba_en_memoria) memoria_finalizar_job(job->jid);
    job_loguear_fin(job, motivo);

    list_remove_element(todos_los_jobs, job);
    job_destroy(job);
}

static void planificar_largo_plazo(void)
{
    while (!queue_is_empty(cola_new) &&
           list_count_satisfying(todos_los_jobs, esta_en_memoria) < grado_multiprogramacion) {
        t_job* job = queue_pop(cola_new);
        if (memoria_crear_job(job->jid, job->path_pseudocodigo)) pasar_a_ready(job);
        else finalizar(job, "ERROR");
    }
}

static void planificar(void)
{
    planificar_largo_plazo();
    planificar_corto_plazo();
}

/* ===== INICIALIZACIÓN Y CREACIÓN DE JOBS ===== */

void scheduler_init(t_algoritmo_corto_plazo algoritmo, int quantum, int grado, double estimacion, double alfa_hrrn)
{
    todos_los_jobs = list_create();
    cola_new = queue_create();
    cola_ready = list_create();
    cores_libres = list_create();

    algoritmo_cp = algoritmo;
    quantum_ms = quantum;
    grado_multiprogramacion = grado;
    estimacion_inicial = estimacion;
    alfa = alfa_hrrn;
}

void scheduler_crear_job(char* path_pseudocodigo)
{
    pthread_mutex_lock(&mutex_scheduler);
    t_job* job = job_create(proximo_jid++, path_pseudocodigo, estimacion_inicial);
    list_add(todos_los_jobs, job);
    queue_push(cola_new, job);
    planificar();
    pthread_mutex_unlock(&mutex_scheduler);
}

/* ===== CORES ===== */

void scheduler_core_conectado(int socket_core)
{
    pthread_mutex_lock(&mutex_scheduler);
    list_add(cores_libres, (void*)(intptr_t) socket_core);
    planificar();
    pthread_mutex_unlock(&mutex_scheduler);
}

void scheduler_core_desconectado(int socket_core)
{
    pthread_mutex_lock(&mutex_scheduler);
    list_remove_element(cores_libres, (void*)(intptr_t) socket_core);

    t_job* job = buscar_job_en_core(socket_core);
    if (job != NULL) {
        job->socket_core_actual = -1;
        memoria_deslockear(job->jid);
        pasar_a_ready(job);
    }
    planificar();
    pthread_mutex_unlock(&mutex_scheduler);
}

void scheduler_responder_core(int socket_core, t_paquete* respuesta)
{
    pthread_mutex_lock(&mutex_scheduler);
    enviar_paquete(respuesta, socket_core);
    pthread_mutex_unlock(&mutex_scheduler);
    eliminar_paquete(respuesta);
}

/* ===== ESTADÍSTICAS ===== */

void scheduler_registrar_syscall(uint32_t jid, char* syscall)
{
    log_info(logger, "## (%u) - Solicitó syscall: %s", jid, syscall);

    pthread_mutex_lock(&mutex_scheduler);
    t_job* job = buscar_job(jid);
    if (job != NULL) job->cant_syscalls++;
    pthread_mutex_unlock(&mutex_scheduler);
}

void scheduler_registrar_asignacion(uint32_t jid, uint32_t direccion, uint32_t tamanio)
{
    pthread_mutex_lock(&mutex_scheduler);
    t_job* job = buscar_job(jid);
    if (job != NULL) job_registrar_asignacion(job, direccion, tamanio);
    pthread_mutex_unlock(&mutex_scheduler);
}

void scheduler_registrar_liberacion(uint32_t jid, uint32_t direccion)
{
    pthread_mutex_lock(&mutex_scheduler);
    t_job* job = buscar_job(jid);
    if (job != NULL) job_registrar_liberacion(job, direccion);
    pthread_mutex_unlock(&mutex_scheduler);
}

/* ===== EL JOB DEJA EL CORE ===== */

static t_job* liberar_core(int socket_core, uint32_t jid, t_contexto* contexto)
{
    list_add(cores_libres, (void*)(intptr_t) socket_core);

    t_job* job = buscar_job(jid);
    if (job == NULL || job->estado != ESTADO_EXEC) {
        log_warning(logger, "Un Core devolvió el JID %u, que no estaba en EXEC", jid);
        return NULL;
    }
    if (contexto != NULL) job->contexto = *contexto;
    if (algoritmo_cp == ALGORITMO_HRRN) estimar_proxima_rafaga(job);
    job->socket_core_actual = -1;
    return job;
}

void scheduler_desalojar(int socket_core, uint32_t jid, t_contexto* contexto)
{
    pthread_mutex_lock(&mutex_scheduler);
    t_job* job = liberar_core(socket_core, jid, contexto);
    if (job != NULL) {
        log_info(logger, "## (%u) - Desalojado por fin de quantum", jid);
        pasar_a_ready(job);
    }
    planificar();
    pthread_mutex_unlock(&mutex_scheduler);
}

t_job* scheduler_bloquear(int socket_core, uint32_t jid, t_contexto* contexto)
{
    pthread_mutex_lock(&mutex_scheduler);
    t_job* job = liberar_core(socket_core, jid, contexto);
    if (job != NULL) job_cambiar_estado(job, ESTADO_BLOCKED);
    planificar();
    pthread_mutex_unlock(&mutex_scheduler);
    return job;
}

void scheduler_finalizar(int socket_core, uint32_t jid, t_contexto* contexto, char* motivo)
{
    pthread_mutex_lock(&mutex_scheduler);
    t_job* job = liberar_core(socket_core, jid, contexto);
    if (job != NULL) finalizar(job, motivo);
    planificar();
    pthread_mutex_unlock(&mutex_scheduler);
}

/* ===== PAGE FAULT ===== */

static void* resolver_page_fault(void* arg)
{
    t_page_fault* page_fault = arg;
    if (memoria_cargar_pagina(page_fault->job->jid, page_fault->pagina)) scheduler_desbloquear(page_fault->job);
    else scheduler_finalizar_bloqueado(page_fault->job, "ERROR");

    free(page_fault);
    return NULL;
}

void scheduler_page_fault(int socket_core, uint32_t jid, t_contexto* contexto, uint32_t pagina)
{
    pthread_mutex_lock(&mutex_scheduler);
    t_job* job = liberar_core(socket_core, jid, contexto);
    if (job != NULL) {
        job->cant_page_faults++;
        job_cambiar_estado(job, ESTADO_BLOCKED);

        t_page_fault* page_fault = malloc(sizeof(t_page_fault));
        page_fault->job = job;
        page_fault->pagina = pagina;

        pthread_t hilo_page_fault;
        pthread_create(&hilo_page_fault, NULL, resolver_page_fault, page_fault);
        pthread_detach(hilo_page_fault);
    }
    planificar();
    pthread_mutex_unlock(&mutex_scheduler);
}

/* ===== FIN DE UN BLOQUEO ===== */

void scheduler_desbloquear(t_job* job)
{
    pthread_mutex_lock(&mutex_scheduler);
    pasar_a_ready(job);
    planificar();
    pthread_mutex_unlock(&mutex_scheduler);
}

void scheduler_finalizar_bloqueado(t_job* job, char* motivo)
{
    pthread_mutex_lock(&mutex_scheduler);
    finalizar(job, motivo);
    planificar();
    pthread_mutex_unlock(&mutex_scheduler);
}
