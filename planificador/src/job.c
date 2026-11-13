#include "job.h"

/* ===== ESTADOS ===== */

char* estado_to_string(t_estado_job estado)
{
    switch (estado) {
        case ESTADO_NEW:     return "NEW";
        case ESTADO_READY:   return "READY";
        case ESTADO_EXEC:    return "EXEC";
        case ESTADO_BLOCKED: return "BLOCKED";
        case ESTADO_EXIT:    return "EXIT";
        default:             return "DESCONOCIDO";
    }
}

/* ===== CREACIÓN Y DESTRUCCIÓN ===== */

t_job* job_create(uint32_t jid, char* path_pseudocodigo, double estimacion_inicial)
{
    t_job* job = malloc(sizeof(t_job));
    job->jid = jid;
    job->path_pseudocodigo = strdup(path_pseudocodigo);
    job->estado = ESTADO_NEW;
    contexto_inicializar(&job->contexto);
    job->socket_core_actual = -1;
    job->estimacion_rafaga = estimacion_inicial;

    clock_gettime(CLOCK_MONOTONIC, &job->t_creado);
    job->t_entro_estado = job->t_creado;
    job->ms_acumulado_new = 0;
    job->ms_acumulado_ready = 0;
    job->memoria_actual = 0;
    job->memoria_maxima = 0;
    job->asignaciones = dictionary_create();
    job->cant_syscalls = 0;
    job->cant_page_faults = 0;
    job->cant_ready_a_exec = 0;

    log_info(logger, "## (%u) Se crea el Job - Estado: NEW", jid);

    return job;
}

void job_destroy(t_job* job)
{
    if (job == NULL) return;
    dictionary_destroy_and_destroy_elements(job->asignaciones, free);
    free(job->path_pseudocodigo);
    free(job);
}

/* ===== CAMBIO DE ESTADO ===== */

static double ms_desde(struct timespec* desde)
{
    struct timespec ahora;
    clock_gettime(CLOCK_MONOTONIC, &ahora);
    return (ahora.tv_sec - desde->tv_sec) * 1000.0 + (ahora.tv_nsec - desde->tv_nsec) / 1e6;
}

double job_ms_en_estado_actual(t_job* job)
{
    return ms_desde(&job->t_entro_estado);
}

void job_cambiar_estado(t_job* job, t_estado_job nuevo_estado)
{
    double ms_en_estado_anterior = job_ms_en_estado_actual(job);

    if (job->estado == ESTADO_NEW)   job->ms_acumulado_new   += ms_en_estado_anterior;
    if (job->estado == ESTADO_READY) job->ms_acumulado_ready += ms_en_estado_anterior;

    t_estado_job anterior = job->estado;
    job->estado = nuevo_estado;
    clock_gettime(CLOCK_MONOTONIC, &job->t_entro_estado);

    if (nuevo_estado == ESTADO_EXEC) job->cant_ready_a_exec++;

    log_info(logger, "## (%u) Pasa del estado %s al estado %s",
             job->jid, estado_to_string(anterior), estado_to_string(nuevo_estado));
}

/* ===== MEMORIA DINÁMICA ===== */

void job_registrar_asignacion(t_job* job, uint32_t direccion, uint32_t tamanio)
{
    char* clave = string_from_format("%u", direccion);
    uint32_t* tamanio_asignado = malloc(sizeof(uint32_t));
    *tamanio_asignado = tamanio;
    dictionary_put(job->asignaciones, clave, tamanio_asignado);
    free(clave);

    job->memoria_actual += tamanio;
    if (job->memoria_actual > job->memoria_maxima) job->memoria_maxima = job->memoria_actual;
}

void job_registrar_liberacion(t_job* job, uint32_t direccion)
{
    char* clave = string_from_format("%u", direccion);
    uint32_t* tamanio_asignado = dictionary_remove(job->asignaciones, clave);
    free(clave);

    if (tamanio_asignado == NULL) return;
    job->memoria_actual -= *tamanio_asignado;
    free(tamanio_asignado);
}

/* ===== FIN DEL JOB ===== */

void job_loguear_fin(t_job* job, char* motivo)
{
    double ms_total = ms_desde(&job->t_creado);

    log_info(logger,
        "## (%u) finalizó su ejecución con motivo de %s. Estadísticas: "
        "tiempo total=%.0fms, tiempo en NEW=%.0fms, tiempo en READY=%.0fms, "
        "memoria máxima=%u bytes, syscalls=%d, page faults=%d, READY->EXEC=%d",
        job->jid, motivo, ms_total, job->ms_acumulado_new, job->ms_acumulado_ready,
        job->memoria_maxima, job->cant_syscalls, job->cant_page_faults, job->cant_ready_a_exec);
}
